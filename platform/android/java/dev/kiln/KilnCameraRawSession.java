package dev.kiln;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.graphics.ImageFormat;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CaptureFailure;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.CaptureResult;
import android.hardware.camera2.DngCreator;
import android.hardware.camera2.TotalCaptureResult;
import android.hardware.camera2.params.OutputConfiguration;
import android.hardware.camera2.params.SessionConfiguration;
import android.media.ExifInterface;
import android.media.Image;
import android.media.ImageReader;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.Size;
import android.view.Surface;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.Set;
import java.util.concurrent.Executor;

/** Regular Camera2 still session. Java owns both RAW Image and TotalCaptureResult for DngCreator. */
final class KilnCameraRawSession {
    private final long handle;
    private final String id;
    private final HandlerThread thread = new HandlerThread("kiln-camera-raw");
    private final Handler work;
    private final Executor executor;
    private volatile boolean stopping;
    private boolean opening;
    private CameraDevice camera;
    private CameraCharacteristics characteristics;
    private Set<CaptureRequest.Key<?>> keys = Set.of();
    private Outputs outputs;
    private KilnCameraExtensionRequest controls;

    private static final class Outputs {
        final Surface preview;
        ImageReader raw, jpeg, metering;
        CameraCaptureSession session;
        boolean configuredPending;
        Surface repeating() { return preview != null ? preview : metering != null ? metering.getSurface() : null; }
        void releaseMetering() {
            if (metering == null) return;
            metering.close();
            metering = null;
        }
        Shot shot;
        Outputs(Surface preview) { this.preview = preview; }
        void close() {
            if (session != null) session.close();
            else if (!configuredPending) releaseMetering();
            if (raw != null) raw.close();
            if (jpeg != null) jpeg.close();
            if (preview != null) preview.release();
        }
    }

    private static final class Shot {
        final long token;
        final int quality, orientation;
        final KilnCameraExtensionRequest request;
        int sequence = -1;
        long start;
        TotalCaptureResult result;
        Image raw, jpeg;
        Runnable timeout;
        Shot(long token, int quality, int orientation, KilnCameraExtensionRequest request) {
            this.token = token; this.quality = quality; this.orientation = orientation; this.request = request;
        }
        void closeImages() {
            if (raw != null) raw.close();
            if (jpeg != null) jpeg.close();
        }
    }

    private KilnCameraRawSession(long handle, String id) {
        this.handle = handle;
        this.id = id;
        thread.start();
        work = new Handler(thread.getLooper());
        executor = work::post;
    }

    static KilnCameraRawSession open(long handle, String id) {
        var owner = new KilnCameraRawSession(handle, id);
        if (owner.work.post(owner::openNow)) return owner;
        owner.thread.quitSafely();
        return null;
    }

    private void openNow() {
        if (stopping) return;
        Context context = KilnContent.context();
        var manager = KilnCameraRawFormats.manager();
        if (context == null || manager == null) { fail(6, "Camera service is unavailable."); return; }
        if (context.checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
            fail(5, "Camera permission is not granted.");
            return;
        }
        try {
            characteristics = manager.getCameraCharacteristics(id);
            keys = new HashSet<>(characteristics.getAvailableCaptureRequestKeys());
            opening = true;
            manager.openCamera(id, executor, new CameraDevice.StateCallback() {
                @Override public void onOpened(CameraDevice device) {
                    opening = false;
                    if (stopping) { device.close(); return; }
                    camera = device;
                    nativeOpened(handle);
                }
                @Override public void onDisconnected(CameraDevice device) {
                    opening = false;
                    device.close();
                    fail(2, "The RAW camera disconnected.");
                }
                @Override public void onError(CameraDevice device, int reason) {
                    opening = false;
                    device.close();
                    fail(reason == ERROR_CAMERA_IN_USE ? 2 : reason == ERROR_MAX_CAMERAS_IN_USE ? 1
                        : reason == ERROR_CAMERA_DISABLED ? 5 : 6, "The RAW camera failed (" + reason + ").");
                }
                @Override public void onClosed(CameraDevice device) {
                    if (stopping) thread.quitSafely();
                }
            });
        } catch (SecurityException e) {
            opening = false;
            fail(5, "Camera permission is not granted.");   // revoked since the check
        } catch (CameraAccessException | RuntimeException e) {
            opening = false;
            fail(6, "Cannot open the RAW camera: " + e.getMessage());
        }
    }

    boolean configure(Surface preview, int rawWidth, int rawHeight, int jpegWidth, int jpegHeight,
                      int meteringWidth, int meteringHeight, long revision, float zoom, int[] values) {
        if (!stopping && work.post(() -> configureNow(preview, new Size(rawWidth, rawHeight), new Size(jpegWidth, jpegHeight),
                new Size(meteringWidth, meteringHeight), new KilnCameraExtensionRequest(revision, zoom, values)))) return true;
        if (preview != null) preview.release();
        return false;
    }

    private void configureNow(Surface preview, Size raw, Size jpeg, Size metering, KilnCameraExtensionRequest request) {
        retire();
        var out = new Outputs(preview);
        if (stopping || camera == null) { out.close(); return; }
        try {
            var map = characteristics.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            if (!KilnCameraRawFormats.sizes(characteristics, Build.DEVICE).contains(raw))
                throw new IllegalArgumentException("The camera does not declare the requested RAW size.");
            if (jpeg.getWidth() > 0) {
                var sizes = map == null ? null : map.getOutputSizes(ImageFormat.JPEG);
                if (!KilnCameraRawFormats.simultaneousJpegAllowed(Build.DEVICE, Build.MODEL) || sizes == null || !Arrays.asList(sizes).contains(jpeg))
                    throw new IllegalArgumentException("The camera does not declare the requested RAW plus JPEG output.");
            }
            controls = request;
            out.raw = ImageReader.newInstance(raw.getWidth(), raw.getHeight(), ImageFormat.RAW_SENSOR, 3);
            out.raw.setOnImageAvailableListener(reader -> receive(out, reader, true), work);
            var targets = new ArrayList<OutputConfiguration>();
            targets.add(new OutputConfiguration(out.raw.getSurface()));
            if (out.preview == null && metering.getWidth() > 0) {
                out.metering = ImageReader.newInstance(metering.getWidth(), metering.getHeight(), ImageFormat.PRIVATE,
                    2, android.hardware.HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE);
                out.metering.setOnImageAvailableListener(reader -> {
                    try (Image image = reader.acquireLatestImage()) { /* Drain the PRIVATE queue. */ }
                    catch (IllegalStateException retired) { /* Reader already closed. */ }
                }, work);
            }
            if (out.repeating() != null) targets.add(new OutputConfiguration(out.repeating()));
            if (jpeg.getWidth() > 0) {
                out.jpeg = ImageReader.newInstance(jpeg.getWidth(), jpeg.getHeight(), ImageFormat.JPEG, 3);
                out.jpeg.setOnImageAvailableListener(reader -> receive(out, reader, false), work);
                targets.add(new OutputConfiguration(out.jpeg.getSurface()));
            }
            outputs = out;
            var config = new SessionConfiguration(SessionConfiguration.SESSION_REGULAR, targets, executor,
                new CameraCaptureSession.StateCallback() {
                    @Override public void onConfigured(CameraCaptureSession session) {
                        out.session = session;
                        out.configuredPending = false;
                        if (!active(out)) { session.close(); return; }
                        repeat(out, controls, -1);
                        if (out.shot != null) submit(out, out.shot);
                    }
                    @Override public void onConfigureFailed(CameraCaptureSession session) {
                        out.session = session;
                        out.configuredPending = false;
                        session.close();
                        if (active(out)) fail(4, "The RAW camera rejected the stream combination.");
                    }
                    @Override public void onClosed(CameraCaptureSession session) { out.releaseMetering(); }
                });
            if (request.stabilization() >= 0) {
                var parameters = camera.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW);
                request.setStabilization(parameters);
                config.setSessionParameters(parameters.build());
            }
            camera.createCaptureSession(config);
            out.configuredPending = true;
        } catch (CameraAccessException | RuntimeException e) {
            if (outputs != out) out.close();
            fail(4, "Cannot configure RAW streams: " + e.getMessage());
        }
    }

    boolean active(Outputs out) { return !stopping && outputs == out; }

    boolean update(long revision, float zoom, int[] values, int trigger) {
        return !stopping && work.post(() -> {
            var snapshot = new KilnCameraExtensionRequest(revision, zoom, values);
            if (stopping || outputs == null || outputs.repeating() == null) {
                if (trigger < 0 && snapshot.revision != 0)
                    nativeRequestError(handle, revision, "The RAW camera has no repeating output.");
                // Still capture has its own request; a detached preview does not need controls.
                return;
            }
            if (trigger < 0) controls = snapshot;
            repeat(outputs, snapshot, trigger);
        });
    }

    private void repeat(Outputs out, KilnCameraExtensionRequest snapshot, int trigger) {
        if (!active(out) || out.session == null || out.repeating() == null) return;
        final boolean trackedRepeat = trigger < 0 && snapshot.revision != 0;
        try {
            var request = camera.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW);
            request.addTarget(out.repeating());
            snapshot.applyOrdinary(request, keys, trigger);
            var callback = new CameraCaptureSession.CaptureCallback() {
                @Override public void onCaptureCompleted(CameraCaptureSession session, CaptureRequest request, TotalCaptureResult result) {
                    if (active(out)) reportFrame(snapshot.revision, result, trackedRepeat ? snapshot.torchStrength() : 0,
                        trackedRepeat ? snapshot.aeMode() : -1, trigger < 0);
                }
                @Override public void onCaptureFailed(CameraCaptureSession session, CaptureRequest request, CaptureFailure failure) {
                    if (active(out) && trackedRepeat && controls == snapshot)
                        nativeRequestError(handle, snapshot.revision, "The RAW repeating request failed.");
                }
            };
            if (trigger < 0) out.session.setSingleRepeatingRequest(request.build(), executor, callback);
            else out.session.captureSingleRequest(request.build(), executor, callback);
        } catch (CameraAccessException | RuntimeException e) {
            if (trackedRepeat && (snapshot.torchStrength() > 0 || snapshot.aeMode() == 6))
                nativeRequestError(handle, snapshot.revision, "Cannot update the RAW repeating request: " + e.getMessage());
            else fail(4, "Cannot update the RAW preview: " + e.getMessage());
        }
    }

    private static <T> int valueOf(T result, int fallback) { return result instanceof Integer ? (Integer) result : fallback; }

    private void reportFrame(long revision, TotalCaptureResult result, int strength, int requestAe, boolean repeating) {
        nativeFrame(handle, revision, valueOf(result.get(CaptureResult.CONTROL_AF_STATE), -1),
            valueOf(result.get(CaptureResult.CONTROL_AE_STATE), -1), valueOf(result.get(CaptureResult.CONTROL_AWB_STATE), -1),
            valueOf(result.get(CaptureResult.CONTROL_AE_EXPOSURE_COMPENSATION), Integer.MIN_VALUE), strength, requestAe,
            valueOf(result.get(CaptureResult.CONTROL_AE_MODE), -1), requestAe == 6 ? KilnCameraExtensionRequest.boostState(result) : -1,
            valueOf(result.get(CaptureResult.CONTROL_VIDEO_STABILIZATION_MODE), -1),
            repeating ? KilnCameraMetadata.nightModeIndicator(result) : KilnCameraMetadata.NO_NIGHT_INDICATOR,
            repeating ? result.get(CaptureResult.LOGICAL_MULTI_CAMERA_ACTIVE_PHYSICAL_ID) : null);
    }

    boolean capture(long token, int quality, int orientation, long revision, float zoom, int[] values) {
        return !stopping && work.post(() -> {
            var out = outputs;
            if (out == null || !active(out) || out.shot != null) {
                nativeDone(handle, token, null, null, "No RAW capture session is available.", -1);
                return;
            }
            var shot = new Shot(token, quality, orientation, new KilnCameraExtensionRequest(revision, zoom, values));
            out.shot = shot;
            shot.timeout = () -> { if (active(out) && out.shot == shot) finish(out, null, null, "The RAW shot timed out."); };
            work.postDelayed(shot.timeout, 5000);
            if (out.session != null) submit(out, shot);
        });
    }

    private void submit(Outputs out, Shot shot) {
        try {
            var builder = camera.createCaptureRequest(CameraDevice.TEMPLATE_STILL_CAPTURE);
            builder.addTarget(out.raw.getSurface());
            shot.request.applyOrdinary(builder, keys, -1);
            if (keys.contains(CaptureRequest.STATISTICS_LENS_SHADING_MAP_MODE)) {
                int[] modes = characteristics.get(CameraCharacteristics.STATISTICS_INFO_AVAILABLE_LENS_SHADING_MAP_MODES);
                if (modes != null && Arrays.stream(modes).anyMatch(mode -> mode == CaptureRequest.STATISTICS_LENS_SHADING_MAP_MODE_ON))
                    builder.set(CaptureRequest.STATISTICS_LENS_SHADING_MAP_MODE, CaptureRequest.STATISTICS_LENS_SHADING_MAP_MODE_ON);
            }
            if (out.jpeg != null) {
                builder.addTarget(out.jpeg.getSurface());
                builder.set(CaptureRequest.JPEG_ORIENTATION, shot.orientation);
                builder.set(CaptureRequest.JPEG_QUALITY, (byte) shot.quality);
            }
            shot.sequence = out.session.captureSingleRequest(builder.build(), executor, new CameraCaptureSession.CaptureCallback() {
                boolean current() { return active(out) && out.shot == shot; }
                @Override public void onCaptureStarted(CameraCaptureSession session, CaptureRequest request, long timestamp, long frameNumber) {
                    if (current()) { shot.start = timestamp; nativeStarted(handle, shot.token); }
                }
                @Override public void onCaptureCompleted(CameraCaptureSession session, CaptureRequest request, TotalCaptureResult result) {
                    if (!current()) return;
                    shot.result = result;
                    reportFrame(shot.request.revision, result, 0, -1, false);
                    maybeFinish(out);
                }
                @Override public void onCaptureFailed(CameraCaptureSession session, CaptureRequest request, CaptureFailure failure) {
                    if (current()) finish(out, null, null, "The RAW capture failed (" + failure.getReason() + ").");
                }
                @Override public void onCaptureSequenceAborted(CameraCaptureSession session, int sequence) {
                    if (current() && sequence == shot.sequence) finish(out, null, null, "The RAW capture was aborted.");
                }
                @Override public void onCaptureBufferLost(CameraCaptureSession session, CaptureRequest request, Surface target, long frame) {
                    if (current()) finish(out, null, null, "The RAW capture lost an output buffer.");
                }
            });
        } catch (CameraAccessException | RuntimeException e) { finish(out, null, null, "Cannot submit RAW capture: " + e.getMessage()); }
    }

    private void receive(Outputs out, ImageReader reader, boolean raw) {
        if (!active(out)) return;
        Image image;
        try { image = reader.acquireNextImage(); }
        catch (IllegalStateException e) { return; }
        if (image == null) return;
        Shot shot = out.shot;
        if (shot == null) { image.close(); return; }
        Image previous = raw ? shot.raw : shot.jpeg;
        long known = shot.result == null ? 0 : exposure(shot);
        if (known > 0 ? image.getTimestamp() != known : previous != null && image.getTimestamp() <= previous.getTimestamp()) {
            image.close();
            return;
        }
        if (previous != null) previous.close();
        if (raw) shot.raw = image;
        else shot.jpeg = image;
        maybeFinish(out);
    }

    private static long exposure(Shot shot) {
        Long timestamp = shot.result.get(CaptureResult.SENSOR_TIMESTAMP);
        return timestamp == null ? shot.start : timestamp;
    }

    private static int exifOrientation(int degrees) {
        switch (degrees) {
            case 0: return ExifInterface.ORIENTATION_NORMAL;
            case 90: return ExifInterface.ORIENTATION_ROTATE_90;
            case 180: return ExifInterface.ORIENTATION_ROTATE_180;
            case 270: return ExifInterface.ORIENTATION_ROTATE_270;
            default: return ExifInterface.ORIENTATION_UNDEFINED;
        }
    }

    private void maybeFinish(Outputs out) {
        Shot shot = out.shot;
        if (shot.result == null) return;
        final long at = exposure(shot);
        if (at <= 0) { finish(out, null, null, "The RAW result has no exposure timestamp."); return; }
        if (shot.raw == null || shot.raw.getTimestamp() != at ||
            (out.jpeg != null && (shot.jpeg == null || shot.jpeg.getTimestamp() != at))) return;
        try (var dng = new DngCreator(characteristics, shot.result); var bytes = new ByteArrayOutputStream()) {
            dng.setOrientation(exifOrientation(shot.orientation));
            dng.writeImage(bytes, shot.raw);
            byte[] jpeg = null;
            if (shot.jpeg != null) {
                var plane = shot.jpeg.getPlanes()[0].getBuffer();
                jpeg = new byte[plane.remaining()];
                plane.get(jpeg);
            }
            finish(out, bytes.toByteArray(), jpeg, null);
        } catch (IOException | RuntimeException e) { finish(out, null, null, "Android could not write the DNG: " + e.getMessage()); }
    }

    private void finish(Outputs out, byte[] dng, byte[] jpeg, String error) {
        Shot shot = out.shot;
        if (shot == null) return;
        out.shot = null;
        work.removeCallbacks(shot.timeout);
        shot.closeImages();
        if (!stopping) nativeDone(handle, shot.token, dng, jpeg, error,
            error == null ? KilnCameraMetadata.flashState(shot.result) : -1);
    }

    private void retire() {
        Outputs old = outputs;
        outputs = null;
        if (old == null) return;
        finish(old, null, null, "The RAW session was replaced.");
        old.close();
    }

    private void fail(int code, String why) {
        if (!stopping) nativeError(handle, code, why);
        retire();
    }

    void close() {
        stopping = true;
        work.post(() -> {
            retire();
            if (camera != null) camera.close();
            else if (!opening) thread.quitSafely();
            camera = null;
        });
    }

    private static native void nativeOpened(long handle);
    private static native void nativeError(long handle, int code, String why);
    private static native void nativeFrame(long handle, long revision, int af, int ae, int awb, int exposure, int strength, int requestAe, int resultAe, int boost, int stabilization, int nightIndicator, String physicalCameraId);
    private static native void nativeRequestError(long handle, long revision, String message);
    private static native void nativeStarted(long handle, long token);
    private static native void nativeDone(long handle, long token, byte[] dng, byte[] jpeg, String error, int flashState);
}
