package dev.kiln;

import android.graphics.ImageFormat;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CaptureFailure;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.CaptureResult;
import android.hardware.camera2.TotalCaptureResult;
import android.media.ImageReader;
import android.os.Handler;
import android.view.Surface;

import java.util.Set;

/** JPEG delivery and its exact exposure timestamp, all on the session's looper. */
final class KilnCameraSessionJpeg {
    interface Callbacks {
        void started(long token);
        void finished(long token, byte[] data, String error, int flashState);
    }

    private static final class Shot {
        final long token;
        final int quality, orientation;
        final KilnCameraExtensionRequest controls;
        long started, result, imageTimestamp;
        int sequence = -1, flashState = -1;
        byte[] image;
        Runnable timeout;
        Shot(long token, int quality, int orientation, KilnCameraExtensionRequest controls) {
            this.token = token; this.quality = quality; this.orientation = orientation; this.controls = controls;
        }
    }

    private final ImageReader reader;
    private final Handler main;
    private final Callbacks callbacks;
    private Shot shot;
    private boolean closed;

    KilnCameraSessionJpeg(int width, int height, Handler main, Callbacks callbacks) {
        this.main = main;
        this.callbacks = callbacks;
        reader = ImageReader.newInstance(width, height, ImageFormat.JPEG, 2);
        reader.setOnImageAvailableListener(this::receive, main);
    }

    Surface surface() { return reader.getSurface(); }

    boolean prepare(long token, int quality, int orientation, KilnCameraExtensionRequest controls) {
        if (closed || shot != null) return false;
        var next = new Shot(token, quality, orientation, controls);
        shot = next;
        next.timeout = () -> { if (shot == next) finish(null, "The JPEG capture timed out."); };
        main.postDelayed(next.timeout, 5000);
        return true;
    }

    void submit(CameraDevice camera, CameraCaptureSession session, Surface preview, Set<CaptureRequest.Key<?>> keys,
                int template, boolean snapshotIntentWorkaround) {
        final Shot pending = shot;
        if (pending == null || pending.sequence >= 0) return;
        try {
            var builder = camera.createCaptureRequest(template);
            if (template == CameraDevice.TEMPLATE_VIDEO_SNAPSHOT && snapshotIntentWorkaround)
                builder.set(CaptureRequest.CONTROL_CAPTURE_INTENT, CaptureRequest.CONTROL_CAPTURE_INTENT_STILL_CAPTURE);
            builder.addTarget(surface());
            if (preview != null) builder.addTarget(preview);
            pending.controls.applyOrdinary(builder, keys, -1);
            var fps = pending.controls.targetFrameRate();
            if (fps != null) builder.set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, fps);
            builder.set(CaptureRequest.JPEG_QUALITY, (byte) pending.quality);
            builder.set(CaptureRequest.JPEG_ORIENTATION, pending.orientation);
            pending.sequence = session.capture(builder.build(), new CameraCaptureSession.CaptureCallback() {
                @Override public void onCaptureStarted(CameraCaptureSession session, CaptureRequest request, long timestamp, long frameNumber) {
                    if (shot != pending) return;
                    pending.started = timestamp;
                    callbacks.started(pending.token);
                }
                @Override public void onCaptureCompleted(CameraCaptureSession session, CaptureRequest request, TotalCaptureResult result) {
                    if (shot != pending) return;
                    final Long timestamp = result.get(CaptureResult.SENSOR_TIMESTAMP);
                    pending.result = timestamp == null ? pending.started : timestamp;
                    pending.flashState = KilnCameraMetadata.flashState(result);
                    if (pending.result <= 0) { finish(null, "No JPEG exposure timestamp."); return; }
                    if (pending.imageTimestamp != pending.result) pending.image = null;
                    maybeFinish();
                }
                @Override public void onCaptureFailed(CameraCaptureSession session, CaptureRequest request, CaptureFailure failure) {
                    if (shot == pending) finish(null, "The JPEG capture failed.");
                }
                @Override public void onCaptureBufferLost(CameraCaptureSession session, CaptureRequest request, Surface target, long frame) {
                    if (shot == pending && target.equals(surface())) finish(null, "The JPEG output buffer was lost.");
                }
                @Override public void onCaptureSequenceAborted(CameraCaptureSession session, int sequence) {
                    if (shot == pending && sequence == pending.sequence) finish(null, "The JPEG capture was aborted.");
                }
            }, main);
        } catch (CameraAccessException | RuntimeException failure) {
            if (shot == pending) finish(null, "Could not submit the JPEG capture.");
        }
    }

    private void receive(ImageReader source) {
        try (var image = source.acquireNextImage()) {
            if (closed || image == null || shot == null) return;
            final long time = image.getTimestamp();
            if (time <= 0 || time <= shot.imageTimestamp || (shot.result != 0 && time != shot.result)) return;
            final var data = image.getPlanes()[0].getBuffer();
            final byte[] bytes = new byte[data.remaining()];
            data.get(bytes);
            shot.imageTimestamp = time;
            shot.image = bytes;
        } catch (IllegalStateException ignored) { return; }
        maybeFinish();
    }

    private void maybeFinish() {
        if (shot != null && shot.result > 0 && shot.result == shot.imageTimestamp && shot.image != null)
            finish(shot.image, null);
    }

    private void finish(byte[] data, String error) {
        final var previous = shot;
        shot = null;
        if (previous == null) return;
        main.removeCallbacks(previous.timeout);
        callbacks.finished(previous.token, data, error, data == null ? -1 : previous.flashState);
    }

    void cancel() { finish(null, "The JPEG capture session was replaced."); }
    void close() {
        if (closed) return;
        closed = true;
        cancel();
        reader.close();
    }
}
