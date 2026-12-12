package dev.kiln;

import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.ImageFormat;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraExtensionSession;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.CaptureResult;
import android.hardware.camera2.TotalCaptureResult;
import android.hardware.camera2.params.ExtensionSessionConfiguration;
import android.hardware.camera2.params.OutputConfiguration;
import android.media.Image;
import android.media.ImageReader;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.view.Surface;

import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.concurrent.Executor;

/** A selected Camera2 extension. All Java state is confined to the activity's main looper. */
final class KilnCameraExtensionSession {
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Executor executor = command -> main.post(command);
    private final long handle;
    private final int mode;
    private CameraDevice camera;
    private Outputs current;
    private final HashSet<Outputs> allocated = new HashSet<>();
    private boolean closed, supportsStrength, observesMode;
    private int strength = -1, observedStrength = -1, observedMode = -1;

    private static native void nativeOpened(long handle);
    private static native void nativeError(long handle, int error, String message);
    private static native void nativePicture(long handle, long token, byte[] jpeg, String error);
    // -1 is capture start; 0–100 is processing progress for the same capture token.
    private static native void nativeCaptureEvent(long handle, long token, int progress);
    private static native void nativeExtensionResult(long handle, int strength, int mode);

    private static final int REPORT_START = 1, REPORT_PROGRESS = 2;
    private static final class Picture {
        final long token;
        final int quality, orientation, events;
        long startedAt = -1, resultAt = -1, bufferAt = -1;
        byte[] jpeg;
        Picture(long token, int quality, int orientation, int events) {
            this.token = token;
            this.quality = quality;
            this.orientation = orientation;
            this.events = events;
        }
        boolean matches(long timestamp) {
            return timestamp >= 0 && (timestamp == startedAt || timestamp == resultAt);
        }
    }

    private static final class Outputs {
        final Surface preview;
        final ImageReader pictures;
        CameraExtensionSession session;
        Picture picture;
        boolean released;
        Outputs(Surface preview, ImageReader pictures) { this.preview = preview; this.pictures = pictures; }
        void release() {
            if (released) return;
            released = true;
            if (pictures != null) pictures.close();
            if (preview != null) preview.release();
        }
    }

    private KilnCameraExtensionSession(long handle, int mode) {
        this.handle = handle;
        this.mode = mode;
    }

    static KilnCameraExtensionSession open(String cameraId, int mode, long handle) {
        final KilnCameraExtensionSession bridge = new KilnCameraExtensionSession(handle, KilnCameraExtensions.toCamera2(mode));
        return bridge.main.post(() -> bridge.openCamera(cameraId)) ? bridge : null;
    }

    @SuppressLint("MissingPermission") // Native camera callers must obtain CAMERA permission.
    private void openCamera(String id) {
        if (closed) return;
        Context context = KilnContent.context();
        CameraManager manager = context == null ? null : context.getSystemService(CameraManager.class);
        if (manager == null) { fail(6, "Camera service is unavailable."); return; }
        // Optional control metadata must not prevent opening the selected session. Its own
        // configuration callback is authoritative about whether the outputs are accepted.
        if (Build.VERSION.SDK_INT >= 34) {
            try {
                final var info = manager.getCameraExtensionCharacteristics(id);
                supportsStrength = info.getAvailableCaptureRequestKeys(mode).contains(CaptureRequest.EXTENSION_STRENGTH);
                observesMode = info.getAvailableCaptureResultKeys(mode).contains(CaptureResult.EXTENSION_CURRENT_TYPE);
            } catch (CameraAccessException | RuntimeException ignored) {}
        }
        try {
            manager.openCamera(id, executor, new CameraDevice.StateCallback() {
                @Override public void onOpened(CameraDevice device) {
                    if (closed) { device.close(); return; }
                    camera = device;
                    nativeOpened(handle);
                }
                @Override public void onDisconnected(CameraDevice device) {
                    device.close();
                    fail(2, "The extension camera disconnected.");
                }
                @Override public void onError(CameraDevice device, int error) {
                    device.close();
                    fail(error == ERROR_CAMERA_IN_USE ? 2 : error == ERROR_MAX_CAMERAS_IN_USE ? 1
                         : error == ERROR_CAMERA_DISABLED ? 5 : 6, "The extension camera failed (" + error + ").");
                }
                @Override public void onClosed(CameraDevice device) {
                    if (!closed) fail(6, "The extension camera closed.");
                    for (Outputs out : allocated) out.release();
                    allocated.clear();
                }
            });
        } catch (CameraAccessException | RuntimeException e) {
            fail(6, "Cannot open the extension camera: " + e.getMessage());
        }
    }

    private void fail(int error, String message) {
        if (closed) return;
        closeNow();
        nativeError(handle, error, message);
    }

    boolean configure(Surface preview, int width, int height) {
        boolean queued = main.post(() -> configureNow(preview, width, height));
        if (!queued && preview != null) preview.release();
        return queued;
    }

    private void configureNow(Surface preview, int width, int height) {
        if (closed || camera == null) { if (preview != null) preview.release(); return; }
        retire();
        if (preview == null && width <= 0) return;
        Outputs next = null;
        try {
            ImageReader reader = width > 0 && height > 0 ? ImageReader.newInstance(width, height, ImageFormat.JPEG, 2) : null;
            final Outputs out = new Outputs(preview, reader);
            next = out;
            allocated.add(out);
            current = out;
            ArrayList<OutputConfiguration> configs = new ArrayList<>(2);
            if (preview != null) configs.add(new OutputConfiguration(preview));
            if (reader != null) {
                configs.add(new OutputConfiguration(reader.getSurface()));
                reader.setOnImageAvailableListener(images -> receive(out, images), main);
            }
            camera.createExtensionSession(new ExtensionSessionConfiguration(mode, configs, executor,
                new CameraExtensionSession.StateCallback() {
                    @Override public void onConfigured(CameraExtensionSession session) {
                        out.session = session;
                        if (current != out || closed) { closeSession(out); return; }
                        if (out.preview != null) {
                            try {
                                startPreview(out);
                            } catch (CameraAccessException | RuntimeException e) {
                                fail(4, "Cannot start the extension preview: " + e.getMessage());
                                return;
                            }
                        }
                        if (out.picture != null) submit(out, out.picture);
                    }
                    @Override public void onConfigureFailed(CameraExtensionSession session) {
                        out.session = session;
                        if (current == out) fail(4, "The extension rejected the requested surfaces.");
                        else closeSession(out);
                    }
                    @Override public void onClosed(CameraExtensionSession session) {
                        release(out);
                        if (current == out && !closed) fail(4, "The extension session closed.");
                    }
                }));
        } catch (CameraAccessException | RuntimeException e) {
            if (next != null) release(next);
            else if (preview != null) preview.release();
            fail(4, "Cannot configure the extension: " + e.getMessage());
        }
    }

    // Called synchronously by the camera's dispatcher, which runs on this looper on Android.
    long[] realtimeCaptureLatency() {
        if (Build.VERSION.SDK_INT < 34 || Looper.myLooper() != main.getLooper() || closed ||
            current == null || current.session == null || current.pictures == null) return null;
        try {
            final var latency = current.session.getRealtimeStillCaptureLatency();
            return latency == null ? null : new long[] { latency.getCaptureLatency(), latency.getProcessingLatency() };
        } catch (CameraAccessException | RuntimeException e) { return null; }
    }

    boolean setStrength(int next) {
        if (next < 0 || next > 100) return false;
        return main.post(() -> {
            if (closed || !supportsStrength || strength == next) return;
            int previous = strength;
            strength = next;
            if (current != null && current.session != null && current.preview != null) {
                try { startPreview(current); }
                catch (CameraAccessException | RuntimeException e) { strength = previous; }
            }
        });
    }

    private void applyStrength(CaptureRequest.Builder request) {
        if (Build.VERSION.SDK_INT >= 34 && supportsStrength && strength >= 0)
            request.set(CaptureRequest.EXTENSION_STRENGTH, strength);
    }

    private void observeResult(Outputs out, TotalCaptureResult result) {
        if (Build.VERSION.SDK_INT < 34 || closed || current != out) return;
        Integer applied = supportsStrength ? result.get(CaptureResult.EXTENSION_STRENGTH) : null;
        Integer currentMode = observesMode ? result.get(CaptureResult.EXTENSION_CURRENT_TYPE) : null;
        int changedStrength = -1, changedMode = -1;
        if (applied != null && applied >= 0 && applied <= 100 && applied != observedStrength)
            changedStrength = observedStrength = applied;
        if (currentMode != null && currentMode >= 0) {
            int translated = KilnCameraExtensions.toCameraX(currentMode);
            if (translated != observedMode) changedMode = observedMode = translated;
        }
        if (changedStrength >= 0 || changedMode >= 0) nativeExtensionResult(handle, changedStrength, changedMode);
    }

    private void startPreview(Outputs out) throws CameraAccessException {
        CaptureRequest.Builder request = camera.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW);
        request.addTarget(out.preview);
        applyStrength(request);
        out.session.setRepeatingRequest(request.build(), executor, new CameraExtensionSession.ExtensionCaptureCallback() {
            @Override public void onCaptureResultAvailable(CameraExtensionSession s, CaptureRequest r, TotalCaptureResult result) {
                observeResult(out, result);
            }
        });
    }

    private void release(Outputs out) {
        allocated.remove(out);
        out.release();
    }

    private void closeSession(Outputs out) {
        try { out.session.close(); }
        catch (CameraAccessException | RuntimeException e) { release(out); }
    }

    private void retire() {
        Outputs old = current;
        current = null;
        if (old == null) return;
        finish(old, null, "The extension surfaces changed.");
        if (old.session != null) closeSession(old);
        // A session still opening closes itself in its callback; it owns the surfaces until then.
    }

    private void finish(Outputs out, byte[] jpeg, String error) {
        Picture picture = out.picture;
        out.picture = null;
        if (picture != null) nativePicture(handle, picture.token, jpeg, error);
    }

    private void deliver(Outputs out) {
        Picture shot = out.picture;
        if (shot != null && shot.jpeg != null && shot.matches(shot.bufferAt)) finish(out, shot.jpeg, null);
    }

    private void receive(Outputs out, ImageReader images) {
        if (out.released) return;
        try (Image image = images.acquireNextImage()) {
            if (image == null || current != out || out.picture == null) return;
            Picture shot = out.picture;
            long stamp = image.getTimestamp();
            // Multi-frame capture may stamp the processed image with its result timestamp
            // rather than the first exposure. Keep the buffer until that result can match it.
            if (shot.startedAt >= 0 && shot.resultAt >= 0 && !shot.matches(stamp)) return;
            ByteBuffer data = image.getPlanes()[0].getBuffer();
            shot.jpeg = new byte[data.remaining()];
            data.get(shot.jpeg);
            shot.bufferAt = stamp;
            deliver(out);
        } catch (RuntimeException e) {
            if (current == out) finish(out, null, "Cannot read the extension JPEG.");
        }
    }

    boolean capture(long token, int quality, int orientation, int events) {
        return main.post(() -> {
            Outputs out = current;
            if (closed || out == null || out.released || out.pictures == null || out.picture != null) {
                nativePicture(handle, token, null, "The extension has no JPEG output.");
                return;
            }
            out.picture = new Picture(token, quality, orientation, events);
            if (out.session != null) submit(out, out.picture);
        });
    }

    private void submit(Outputs out, Picture picture) {
        try {
            CaptureRequest.Builder request = camera.createCaptureRequest(CameraDevice.TEMPLATE_STILL_CAPTURE);
            request.addTarget(out.pictures.getSurface());
            // Camera2 extensions always expose these JPEG output keys.
            request.set(CaptureRequest.JPEG_QUALITY, (byte) Math.min(100, Math.max(1, picture.quality)));
            request.set(CaptureRequest.JPEG_ORIENTATION, picture.orientation);
            applyStrength(request);
            out.session.capture(request.build(), executor, new CameraExtensionSession.ExtensionCaptureCallback() {
                @Override public void onCaptureStarted(CameraExtensionSession s, CaptureRequest r, long timestamp) {
                    if (current != out || out.picture != picture || picture.startedAt >= 0) return;
                    picture.startedAt = timestamp;
                    if ((picture.events & REPORT_START) != 0) nativeCaptureEvent(handle, picture.token, -1);
                    deliver(out);
                }
                @Override public void onCaptureProcessProgressed(CameraExtensionSession s, CaptureRequest r, int progress) {
                    if (current == out && out.picture == picture && (picture.events & REPORT_PROGRESS) != 0 && progress >= 0 && progress <= 100)
                        nativeCaptureEvent(handle, picture.token, progress);
                }
                @Override public void onCaptureFailed(CameraExtensionSession s, CaptureRequest r) {
                    if (out.picture == picture) finish(out, null, "The extension still capture failed.");
                }
                @Override public void onCaptureFailed(CameraExtensionSession s, CaptureRequest r, int reason) {
                    onCaptureFailed(s, r);
                }
                @Override public void onCaptureResultAvailable(CameraExtensionSession s, CaptureRequest r, TotalCaptureResult result) {
                    observeResult(out, result);
                    if (current == out && out.picture == picture) {
                        Long stamp = result.get(CaptureResult.SENSOR_TIMESTAMP);
                        if (stamp != null) { picture.resultAt = stamp; deliver(out); }
                    }
                }
                @Override public void onCaptureSequenceAborted(CameraExtensionSession s, int seq) {
                    if (out.picture == picture) finish(out, null, "The extension still capture was cancelled.");
                }
            });
        } catch (CameraAccessException | RuntimeException e) {
            finish(out, null, "Cannot take the extension photo: " + e.getMessage());
        }
    }

    void close() { main.post(this::closeNow); }

    private void closeNow() {
        if (closed) return;
        closed = true;
        retire();
        if (camera != null) camera.close();
        camera = null;
    }
}
