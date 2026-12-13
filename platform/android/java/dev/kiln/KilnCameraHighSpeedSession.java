package dev.kiln;

import android.annotation.SuppressLint;
import android.content.Context;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraConstrainedHighSpeedCaptureSession;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.CaptureResult;
import android.hardware.camera2.TotalCaptureResult;
import android.hardware.camera2.params.OutputConfiguration;
import android.hardware.camera2.params.SessionConfiguration;
import android.os.Handler;
import android.os.Looper;
import android.util.Range;
import android.util.Size;
import android.view.Surface;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.concurrent.Executor;

/** Owns one Camera2 device and only constrained high-speed capture sessions. */
final class KilnCameraHighSpeedSession {
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Executor executor = main::post;
    private final long handle;
    private final String id;
    private final Size size;
    private final Range<Integer> rate;
    private final boolean withPreview;
    private Range<Integer> previewRate;
    private Set<CaptureRequest.Key<?>> keys = Set.of();
    private CameraDevice camera;
    private Surface preview, encoder;
    private Outputs current;
    private final Set<Outputs> allocated = new HashSet<>();
    private KilnCameraExtensionRequest controls;
    private boolean closed;

    private static native void nativeOpened(long handle);
    private static native void nativeError(long handle, int error, String message);
    private static native void nativeFrame(long handle, int af, int ae, int awb);

    private static final class Outputs {
        final Surface preview, encoder;
        CameraConstrainedHighSpeedCaptureSession session;
        long repeatingId;
        Outputs(Surface preview, Surface encoder) { this.preview = preview; this.encoder = encoder; }
    }

    private KilnCameraHighSpeedSession(long handle, String id, int width, int height, int min, int max, boolean withPreview) {
        this.handle = handle;
        this.id = id;
        size = new Size(width, height);
        rate = new Range<>(min, max);
        this.withPreview = withPreview;
    }

    static KilnCameraHighSpeedSession open(long handle, String id, int width, int height, int min, int max, boolean withPreview) {
        KilnCameraHighSpeedSession owner = new KilnCameraHighSpeedSession(handle, id, width, height, min, max, withPreview);
        return owner.main.post(owner::openNow) ? owner : null;
    }

    @SuppressLint("MissingPermission")
    private void openNow() {
        if (closed) return;
        Context context = KilnContent.context();
        CameraManager manager = context == null ? null : context.getSystemService(CameraManager.class);
        if (manager == null) { fail(6, "Camera service is unavailable."); return; }
        try {
            CameraCharacteristics info = manager.getCameraCharacteristics(id);
            int[] capabilities = info.get(CameraCharacteristics.REQUEST_AVAILABLE_CAPABILITIES);
            var map = info.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            if (capabilities == null || Arrays.stream(capabilities).noneMatch(c ->
                    c == CameraCharacteristics.REQUEST_AVAILABLE_CAPABILITIES_CONSTRAINED_HIGH_SPEED_VIDEO) || map == null) {
                fail(4, "The camera does not declare constrained high-speed capture.");
                return;
            }
            var ranges = Arrays.asList(map.getHighSpeedVideoFpsRangesFor(size));
            if (!ranges.contains(rate) || (withPreview && !rate.getLower().equals(rate.getUpper()))) {
                fail(4, "The constrained camera does not declare the requested size and rate.");
                return;
            }
            // With an encoder absent, the preview may use the declared variable range.
            var idle = new Range<>(30, rate.getUpper());
            previewRate = ranges.contains(idle) ? idle : rate;
            keys = new HashSet<>(info.getAvailableCaptureRequestKeys());
            manager.openCamera(id, executor, new CameraDevice.StateCallback() {
                @Override public void onOpened(CameraDevice value) {
                    if (closed) { value.close(); return; }
                    camera = value;
                    nativeOpened(handle);
                }
                @Override public void onDisconnected(CameraDevice value) {
                    value.close();
                    fail(2, "The high-speed camera disconnected.");
                }
                @Override public void onError(CameraDevice value, int reason) {
                    value.close();
                    fail(reason == ERROR_CAMERA_IN_USE ? 2 : reason == ERROR_MAX_CAMERAS_IN_USE ? 1
                         : reason == ERROR_CAMERA_DISABLED ? 5 : 6, "The high-speed camera failed (" + reason + ").");
                }
                @Override public void onClosed(CameraDevice value) {
                    if (!closed) fail(6, "The high-speed camera closed.");
                    for (Outputs out : new ArrayList<>(allocated)) release(out);
                }
            });
        } catch (CameraAccessException | RuntimeException e) { fail(4, "Cannot open the high-speed camera: " + e.getMessage()); }
    }

    /** All JNI control calls run on the camera's dispatcher, Android's main looper. */
    boolean setPreview(Surface next, float zoom, int[] values) {
        if (!active() || (!withPreview && next != null)) { if (next != null) next.release(); return false; }
        Surface old = preview;
        preview = next;
        controls = new KilnCameraExtensionRequest(0, zoom, values);
        boolean accepted = configure();
        releaseIfUnused(old);
        return accepted;
    }

    boolean setEncoder(Surface next) {
        if (!active()) { if (next != null) next.release(); return next == null; }
        if (next != null && encoder != null) { next.release(); return false; }
        Surface old = encoder;
        encoder = next;
        boolean accepted = configure();
        releaseIfUnused(old);
        return accepted;
    }

    private boolean active() { return !closed && camera != null && Looper.myLooper() == main.getLooper(); }

    private boolean configure() {
        retire();
        if (preview == null && encoder == null) return true;
        final Outputs out = new Outputs(preview, encoder);
        try {
            List<OutputConfiguration> surfaces = new ArrayList<>(2);
            if (out.preview != null) surfaces.add(new OutputConfiguration(out.preview));
            if (out.encoder != null) surfaces.add(new OutputConfiguration(out.encoder));
            current = out;
            allocated.add(out);
            camera.createCaptureSession(new SessionConfiguration(SessionConfiguration.SESSION_HIGH_SPEED, surfaces, executor,
                new CameraCaptureSession.StateCallback() {
                    @Override public void onConfigured(CameraCaptureSession session) {
                        if (!(session instanceof CameraConstrainedHighSpeedCaptureSession)) {
                            session.close();
                            if (current == out) fail(4, "The camera did not create a constrained session.");
                            return;
                        }
                        out.session = (CameraConstrainedHighSpeedCaptureSession) session;
                        if (closed || current != out) { session.close(); return; }
                        try { submit(out, -1); }
                        catch (CameraAccessException | RuntimeException e) { fail(4, "Cannot submit a high-speed request burst: " + e.getMessage()); }
                    }
                    @Override public void onConfigureFailed(CameraCaptureSession session) {
                        session.close();
                        if (current == out) fail(4, "The camera rejected the constrained high-speed surfaces.");
                    }
                    @Override public void onClosed(CameraCaptureSession session) {
                        release(out);
                        if (current == out && !closed) fail(4, "The constrained session closed.");
                    }
                }));
            return true;
        } catch (CameraAccessException | RuntimeException e) {
            release(out);
            current = null;
            fail(4, "Cannot configure the constrained session: " + e.getMessage());
            return false;
        }
    }

    private void submit(Outputs out, int trigger) throws CameraAccessException {
        CaptureRequest.Builder request = camera.createCaptureRequest(out.encoder == null ? CameraDevice.TEMPLATE_PREVIEW : CameraDevice.TEMPLATE_RECORD);
        if (out.preview != null) request.addTarget(out.preview);
        if (out.encoder != null) request.addTarget(out.encoder);
        if (controls != null) controls.apply(request, keys, trigger);
        request.set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, out.encoder == null ? previewRate : rate);
        var burst = out.session.createHighSpeedRequestList(request.build());
        long revision = trigger < 0 ? ++out.repeatingId : out.repeatingId;
        var listener = new CameraCaptureSession.CaptureCallback() {
            @Override public void onCaptureCompleted(CameraCaptureSession session, CaptureRequest r, TotalCaptureResult result) {
                if (closed || current != out || out.repeatingId != revision) return;
                final Integer af = result.get(CaptureResult.CONTROL_AF_STATE), ae = result.get(CaptureResult.CONTROL_AE_STATE);
                final Integer awb = result.get(CaptureResult.CONTROL_AWB_STATE);
                nativeFrame(handle, af == null ? -1 : af, ae == null ? -1 : ae, awb == null ? -1 : awb);
            }
        };
        if (trigger < 0) out.session.setRepeatingBurst(burst, listener, main);
        else out.session.captureBurst(burst, listener, main);
    }

    void update(float zoom, int[] values, int trigger) {
        if (!active()) return;
        controls = new KilnCameraExtensionRequest(0, zoom, values);
        if (current == null || current.session == null) return;
        try { submit(current, trigger); }
        catch (CameraAccessException | RuntimeException e) { fail(4, "The high-speed camera rejected the request: " + e.getMessage()); }
    }

    private void retire() {
        Outputs old = current;
        current = null;
        if (old == null || old.session == null) return; // onConfigured closes a retired session without starting its burst.
        try { old.session.stopRepeating(); } catch (CameraAccessException | RuntimeException ignored) {}
        old.session.close();
    }

    private void release(Outputs out) {
        if (!allocated.remove(out)) return;
        releaseIfUnused(out.preview);
        releaseIfUnused(out.encoder);
    }

    private void releaseIfUnused(Surface surface) {
        if (surface == null || surface == preview || surface == encoder) return;
        for (Outputs out : allocated) if (surface == out.preview || surface == out.encoder) return;
        surface.release();
    }

    void close() {
        if (Looper.myLooper() == main.getLooper()) closeNow();
        else main.post(this::closeNow);
    }

    private void closeNow() {
        if (closed) return;
        closed = true;
        retire();
        Surface p = preview, e = encoder;
        preview = null;
        encoder = null;
        releaseIfUnused(p);
        releaseIfUnused(e);
        if (camera != null) camera.close();
        camera = null;
    }

    private void fail(int reason, String message) {
        if (closed) return;
        closeNow();
        nativeError(handle, reason, message);
    }
}
