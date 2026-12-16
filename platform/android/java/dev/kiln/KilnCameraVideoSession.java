package dev.kiln;

import android.annotation.SuppressLint;
import android.annotation.TargetApi;
import android.content.Context;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraConstrainedHighSpeedCaptureSession;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureFailure;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.CaptureResult;
import android.hardware.camera2.TotalCaptureResult;
import android.hardware.camera2.params.DynamicRangeProfiles;
import android.hardware.camera2.params.OutputConfiguration;
import android.hardware.camera2.params.SessionConfiguration;
import android.os.Build;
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

/** Owns stock Camera2 sessions with either a constrained burst or a negotiated HDR output. */
final class KilnCameraVideoSession {
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Executor executor = main::post;
    private final long handle;
    private final String id;
    private final Size size;
    private final Range<Integer> rate;
    private final boolean withPreview;
    private final long hdrProfile; // zero means constrained high speed
    private Range<Integer> hdrRate;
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
    private static native void nativeFrame(long handle, long revision, int af, int ae, int awb, int strength, int requestAe, int resultAe, int boost, int stabilization);
    private static native void nativeRequestError(long handle, long revision, String message);

    private static final class Outputs {
        final Surface preview, encoder;
        CameraCaptureSession session;
        long repeatingId;
        Outputs(Surface preview, Surface encoder) { this.preview = preview; this.encoder = encoder; }
    }

    private KilnCameraVideoSession(long handle, String id, int width, int height, int min, int max, boolean withPreview, long hdrProfile) {
        this.handle = handle;
        this.id = id;
        size = new Size(width, height);
        rate = new Range<>(min, max);
        this.withPreview = withPreview;
        this.hdrProfile = hdrProfile;
    }

    static KilnCameraVideoSession open(long handle, String id, int width, int height, int min, int max, boolean withPreview, long hdrProfile) {
        KilnCameraVideoSession owner = new KilnCameraVideoSession(handle, id, width, height, min, max, withPreview, hdrProfile);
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
            var map = info.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            if (hdrProfile == 0) {
                int[] capabilities = info.get(CameraCharacteristics.REQUEST_AVAILABLE_CAPABILITIES);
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
                var idle = new Range<>(30, rate.getUpper());
                previewRate = ranges.contains(idle) ? idle : rate;
            } else {
                if (Build.VERSION.SDK_INT < 33 || !Api33.supports(info, hdrProfile, withPreview) || map == null) {
                    fail(4, "The camera does not declare the requested HDR output combination.");
                    return;
                }
                final var sizes = map.getOutputSizes(android.graphics.ImageFormat.PRIVATE);
                if (sizes == null || !Arrays.asList(sizes).contains(size)) {
                    fail(4, "The camera does not declare the requested HDR recording size.");
                    return;
                }
                final var ranges = info.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES);
                if (ranges != null) for (var candidate : ranges) {
                    if (candidate.contains(rate.getUpper()) && (hdrRate == null ||
                            candidate.getUpper() - candidate.getLower() < hdrRate.getUpper() - hdrRate.getLower())) hdrRate = candidate;
                }
            }
            keys = new HashSet<>(info.getAvailableCaptureRequestKeys());
            manager.openCamera(id, executor, new CameraDevice.StateCallback() {
                @Override public void onOpened(CameraDevice value) {
                    if (closed) { value.close(); return; }
                    camera = value;
                    nativeOpened(handle);
                }
                @Override public void onDisconnected(CameraDevice value) {
                    value.close();
                    fail(2, "The video camera disconnected.");
                }
                @Override public void onError(CameraDevice value, int reason) {
                    value.close();
                    fail(reason == ERROR_CAMERA_IN_USE ? 2 : reason == ERROR_MAX_CAMERAS_IN_USE ? 1
                         : reason == ERROR_CAMERA_DISABLED ? 5 : 6, "The video camera failed (" + reason + ").");
                }
                @Override public void onClosed(CameraDevice value) {
                    if (!closed) fail(6, "The video camera closed.");
                    for (Outputs out : new ArrayList<>(allocated)) release(out);
                }
            });
        } catch (CameraAccessException | RuntimeException e) { fail(4, "Cannot open the video camera: " + e.getMessage()); }
    }

    /** All JNI control calls run on the camera's dispatcher, Android's main looper. */
    boolean setPreview(Surface next, long revision, float zoom, int[] values) {
        if (!active() || (!withPreview && next != null)) { if (next != null) next.release(); return false; }
        var snapshot = new KilnCameraExtensionRequest(revision, zoom, values);
        if (encoder != null && rejectsStabilizedHdr(snapshot)) {
            if (next != null) next.release();
            return false;
        }
        Surface old = preview;
        preview = next;
        controls = snapshot;
        boolean accepted = configure();
        releaseIfUnused(old);
        return accepted;
    }

    boolean setEncoder(Surface next) {
        if (!active()) { if (next != null) next.release(); return next == null; }
        if (next != null && (encoder != null || rejectsStabilizedHdr(controls))) { next.release(); return false; }
        Surface old = encoder;
        encoder = next;
        boolean accepted = configure();
        releaseIfUnused(old);
        return accepted;
    }

    private boolean active() { return !closed && camera != null && Looper.myLooper() == main.getLooper(); }

    private boolean rejectsStabilizedHdr(KilnCameraExtensionRequest snapshot) {
        return snapshot != null && KilnCameraHlgStabilizationQuirk.rejects(snapshot.stabilization(), hdrProfile,
                size.getWidth(), size.getHeight());
    }

    private boolean configure() {
        retire();
        if (preview == null && encoder == null) {
            if (controls != null && controls.revision != 0)
                nativeRequestError(handle, controls.revision, "The video camera has no repeating output.");
            return true;
        }
        final Outputs out = new Outputs(preview, encoder);
        try {
            List<OutputConfiguration> surfaces = new ArrayList<>(2);
            if (out.preview != null) surfaces.add(new OutputConfiguration(out.preview));
            if (out.encoder != null) {
                var target = new OutputConfiguration(out.encoder);
                if (hdrProfile != 0) {
                    if (Build.VERSION.SDK_INT < 33) throw new IllegalStateException("HDR requires API 33");
                    Api33.setProfile(target, hdrProfile);
                }
                surfaces.add(target);
            }
            current = out;
            allocated.add(out);
            var config = new SessionConfiguration(hdrProfile == 0 ? SessionConfiguration.SESSION_HIGH_SPEED
                    : SessionConfiguration.SESSION_REGULAR, surfaces, executor,
                new CameraCaptureSession.StateCallback() {
                    @Override public void onConfigured(CameraCaptureSession session) {
                        if ((session instanceof CameraConstrainedHighSpeedCaptureSession) != (hdrProfile == 0)) {
                            session.close();
                            if (current == out) fail(4, "The camera did not create the requested session type.");
                            return;
                        }
                        out.session = session;
                        if (closed || current != out) { session.close(); return; }
                        submit(out, controls, -1);
                    }
                    @Override public void onConfigureFailed(CameraCaptureSession session) {
                        session.close();
                        if (current == out) fail(4, "The camera rejected the requested video surfaces.");
                    }
                    @Override public void onClosed(CameraCaptureSession session) {
                        release(out);
                        if (current == out && !closed) fail(4, "The video capture session closed.");
                    }
                });
            if (hdrProfile != 0 && controls != null && controls.stabilization() >= 0) {
                var parameters = camera.createCaptureRequest(out.encoder == null ? CameraDevice.TEMPLATE_PREVIEW : CameraDevice.TEMPLATE_RECORD);
                controls.setStabilization(parameters);
                config.setSessionParameters(parameters.build());
            }
            camera.createCaptureSession(config);
            return true;
        } catch (CameraAccessException | RuntimeException e) {
            release(out);
            current = null;
            fail(4, "Cannot configure the video session: " + e.getMessage());
            return false;
        }
    }

    private void submit(Outputs out, KilnCameraExtensionRequest snapshot, int trigger) {
        final long revision = snapshot == null ? 0 : snapshot.revision;
        final boolean trackedRepeat = trigger < 0 && revision != 0;
        final int strength = trackedRepeat ? snapshot.torchStrength() : 0;
        final int requestAe = trackedRepeat ? snapshot.aeMode() : -1;
        final long sequence = trigger < 0 ? ++out.repeatingId : out.repeatingId;
        try {
            var request = camera.createCaptureRequest(out.encoder == null ? CameraDevice.TEMPLATE_PREVIEW : CameraDevice.TEMPLATE_RECORD);
            if (out.preview != null) request.addTarget(out.preview);
            if (out.encoder != null) request.addTarget(out.encoder);
            if (snapshot != null) {
                if (hdrProfile != 0) snapshot.applyOrdinary(request, keys, trigger);
                else snapshot.apply(request, keys, trigger);
            }
            final var requestRate = hdrProfile == 0 ? (out.encoder == null ? previewRate : rate) : out.encoder == null ? null : hdrRate;
            if (requestRate != null) {
                if (requestAe == 6 && requestRate.getUpper() > 30)
                    throw new IllegalArgumentException("Low-light boost requires a frame-rate range at or below 30 fps.");
                request.set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, requestRate);
            }
            var listener = new CameraCaptureSession.CaptureCallback() {
                @Override public void onCaptureCompleted(CameraCaptureSession session, CaptureRequest r, TotalCaptureResult result) {
                    if (closed || current != out || out.repeatingId != sequence) return;
                    final Integer af = result.get(CaptureResult.CONTROL_AF_STATE), ae = result.get(CaptureResult.CONTROL_AE_STATE);
                    final Integer awb = result.get(CaptureResult.CONTROL_AWB_STATE);
                    final Integer resultAe = result.get(CaptureResult.CONTROL_AE_MODE);
                    final Integer stabilization = result.get(CaptureResult.CONTROL_VIDEO_STABILIZATION_MODE);
                    nativeFrame(handle, revision, af == null ? -1 : af, ae == null ? -1 : ae, awb == null ? -1 : awb, strength,
                        requestAe, resultAe == null ? -1 : resultAe, requestAe == 6 ? KilnCameraExtensionRequest.boostState(result) : -1,
                        stabilization == null ? -1 : stabilization);
                }
                @Override public void onCaptureFailed(CameraCaptureSession session, CaptureRequest r, CaptureFailure failure) {
                    if (trackedRepeat && !closed && current == out && out.repeatingId == sequence)
                        nativeRequestError(handle, revision, "The video repeating request failed.");
                }
            };
            final var capture = request.build();
            if (hdrProfile == 0) {
                final var burst = ((CameraConstrainedHighSpeedCaptureSession) out.session).createHighSpeedRequestList(capture);
                if (trigger < 0) out.session.setRepeatingBurst(burst, listener, main);
                else out.session.captureBurst(burst, listener, main);
            } else if (trigger < 0) out.session.setRepeatingRequest(capture, listener, main);
            else out.session.capture(capture, listener, main);
        } catch (CameraAccessException | RuntimeException e) {
            if (trackedRepeat && (strength > 0 || requestAe == 6))
                nativeRequestError(handle, revision, "The video camera rejected the repeating request: " + e.getMessage());
            else fail(4, "The video camera rejected the request: " + e.getMessage());
        }
    }

    void update(long revision, float zoom, int[] values, int trigger) {
        if (!active()) return;
        var snapshot = new KilnCameraExtensionRequest(revision, zoom, values);
        if (encoder != null && rejectsStabilizedHdr(snapshot)) {
            if (trigger < 0 && snapshot.revision != 0)
                nativeRequestError(handle, snapshot.revision, "The requested HLG recording and stabilization combination is unsupported.");
            return;
        }
        if (trigger < 0) controls = snapshot;
        if (current == null) {
            if (trigger < 0 && snapshot.revision != 0)
                nativeRequestError(handle, revision, "The video camera has no repeating output.");
            return;
        }
        if (current.session != null) submit(current, snapshot, trigger);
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

    @TargetApi(33)
    private static final class Api33 {
        static boolean supports(CameraCharacteristics info, long hdr, boolean withPreview) {
            final var profiles = info.get(CameraCharacteristics.REQUEST_AVAILABLE_DYNAMIC_RANGE_PROFILES);
            if (profiles == null || !profiles.getSupportedProfiles().contains(hdr)) return false;
            if (!withPreview) return true;
            final var standard = profiles.getProfileCaptureRequestConstraints(DynamicRangeProfiles.STANDARD);
            final var companions = profiles.getProfileCaptureRequestConstraints(hdr);
            return (standard.isEmpty() || standard.contains(hdr)) &&
                   (companions.isEmpty() || companions.contains(DynamicRangeProfiles.STANDARD));
        }

        static void setProfile(OutputConfiguration target, long profile) {
            target.setDynamicRangeProfile(profile);
            // Match the default Camera2 MediaCodec target clock, not the sensor clock.
            target.setTimestampBase(OutputConfiguration.TIMESTAMP_BASE_MONOTONIC);
        }
    }

    private void fail(int reason, String message) {
        if (closed) return;
        closeNow();
        nativeError(handle, reason, message);
    }
}
