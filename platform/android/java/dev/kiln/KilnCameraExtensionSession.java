package dev.kiln;

import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.ImageFormat;
import android.graphics.SurfaceTexture;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraExtensionCharacteristics;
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
import android.util.Size;
import android.view.Surface;

import java.util.ArrayList;
import java.util.HashSet;
import java.util.Set;
import java.util.concurrent.Executor;
import java.util.concurrent.Executors;

/** A selected Camera2 extension. All Java state is confined to the activity's main looper. */
final class KilnCameraExtensionSession {
    private static final Executor JPEG_ENCODER = Executors.newSingleThreadExecutor(work -> {
        Thread t = new Thread(work, "KilnCameraJpeg");
        t.setDaemon(true);
        return t;
    });
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Executor executor = command -> main.post(command);
    private final long handle;
    private final int mode;
    private CameraDevice camera;
    private CameraExtensionCharacteristics characteristics;
    private Set<?> requestKeys = Set.of();
    private boolean reportsControlFrames, reportsFlashState;
    private Outputs current;
    private final HashSet<Outputs> allocated = new HashSet<>();
    private boolean closed, supportsStrength, observesMode;
    private int strength = -1, observedStrength = -1, observedMode = -1;

    private static native void nativeOpened(long handle, boolean realtimeTimestamps);
    private static native void nativeReleased(long handle);
    private static native void nativeError(long handle, int error, String message, boolean deviceFailure);
    private static native void nativePicture(long handle, long token, byte[] jpeg, String error, int flashState);
    // -1 is capture start; 0–100 is processing progress for the same capture token.
    private static native void nativeCaptureEvent(long handle, long token, int progress);
    private static native void nativePostview(long handle, long token, int width, int height, int rotation, byte[][] planes, int[] strides);
    private static native void nativeExtensionResult(long handle, int strength, int mode);
    private static native void nativeFrame(long handle, long revision, int af, int ae, int awb, int ev, int nightIndicator, String physicalCameraId);
    private static native void nativeRequestError(long handle, long revision, String message);

    private static final int REPORT_START = 1, REPORT_PROGRESS = 2, REPORT_POSTVIEW = 4;
    private static final int BUFFER_JPEG = 0, BUFFER_JPEG_R = 1, BUFFER_YUV420 = 2;
    private static final class Picture {
        final long token;
        final int quality, orientation, events;
        long startedAt = -1, resultAt = -1;
        int flashState = -1;
        boolean resultComplete;
        KilnCameraExtensionImage image, postview;
        boolean postviewSent, encoding;
        final KilnCameraExtensionRequest controls;
        Picture(long token, int quality, int orientation, int events, KilnCameraExtensionRequest controls) {
            this.controls = controls;
            this.token = token;
            this.quality = quality;
            this.orientation = orientation;
            this.events = events;
        }
    }

    private static final class Outputs {
        final Surface preview;
        final SurfaceTexture fallbackTexture;
        final ImageReader pictures, postviews;
        CameraExtensionSession session;
        KilnCameraExtensionRequest controls;
        int pendingTrigger = -1;
        long repeatingId;
        Picture picture;
        boolean released;
        // A shot ended without all of its images: one of them may still come.
        boolean abandoned;
        Outputs(Surface preview, SurfaceTexture fallbackTexture, ImageReader pictures, ImageReader postviews, KilnCameraExtensionRequest controls) {
            this.preview = preview;
            this.fallbackTexture = fallbackTexture;
            this.pictures = pictures;
            this.postviews = postviews;
            this.controls = controls;
        }
        // Only one shot is out at a time, so an image is its own, whatever its timestamp: an extension
        // that takes the photo again inside itself delivers it under a later one than it announced
        // (NoMetadataImageReader). After an abandoned shot, what is older than this one is that one's.
        boolean owns(Picture shot, long timestamp) {
            return !abandoned || timestamp == shot.resultAt || (shot.startedAt >= 0 && timestamp >= shot.startedAt);
        }
        void release() {
            if (released) return;
            released = true;
            if (pictures != null) pictures.close();
            if (postviews != null) postviews.close();
            if (preview != null) preview.release();
            if (fallbackTexture != null) fallbackTexture.release();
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
        Context context = KilnApp.context();
        CameraManager manager = context == null ? null : context.getSystemService(CameraManager.class);
        if (manager == null) { fail(6, "Camera service is unavailable."); return; }
        // Optional control metadata must not prevent opening the selected session. Its own
        // configuration callback is authoritative about whether the outputs are accepted.
        try {
            characteristics = manager.getCameraExtensionCharacteristics(id);
            requestKeys = KilnCameraExtensionRequest.keys(characteristics, mode);
            reportsControlFrames = KilnCameraExtensionRequest.controls(requestKeys) != 0;
            if (Build.VERSION.SDK_INT >= 33)
                reportsFlashState = characteristics.getAvailableCaptureResultKeys(mode).contains(CaptureResult.FLASH_STATE);
            if (Build.VERSION.SDK_INT >= 34) {
                supportsStrength = requestKeys.contains(CaptureRequest.EXTENSION_STRENGTH);
                observesMode = characteristics.getAvailableCaptureResultKeys(mode).contains(CaptureResult.EXTENSION_CURRENT_TYPE);
            }
        } catch (CameraAccessException | RuntimeException ignored) {}
        // SurfaceTexture uses the sensor timestamp domain. Keep the recorder's audio clock in
        // that same domain when the processed preview is sent to its encoder.
        boolean realtime = false;
        try {
            Integer source = manager.getCameraCharacteristics(id).get(CameraCharacteristics.SENSOR_INFO_TIMESTAMP_SOURCE);
            realtime = source != null && source == CameraCharacteristics.SENSOR_INFO_TIMESTAMP_SOURCE_REALTIME;
        } catch (CameraAccessException | RuntimeException ignored) {}
        final boolean realtimeTimestamps = realtime;
        try {
            manager.openCamera(id, executor, new CameraDevice.StateCallback() {
                @Override public void onOpened(CameraDevice device) {
                    if (closed) { device.close(); return; }
                    camera = device;
                    nativeOpened(handle, realtimeTimestamps);
                }
                @Override public void onDisconnected(CameraDevice device) {
                    device.close();
                    fail(2, "The extension camera disconnected.");
                }
                @Override public void onError(CameraDevice device, int error) {
                    device.close();
                    fail(error == ERROR_CAMERA_IN_USE ? 2 : error == ERROR_MAX_CAMERAS_IN_USE ? 1
                         : error == ERROR_CAMERA_DISABLED ? 5 : 6, "The extension camera failed (" + error + ").",
                         error == ERROR_CAMERA_DEVICE || error == ERROR_CAMERA_SERVICE);
                }
                @Override public void onClosed(CameraDevice device) {
                    if (!closed) fail(6, "The extension camera closed.");
                    for (Outputs out : allocated) out.release();
                    allocated.clear();
                    nativeReleased(handle);
                }
            });
        } catch (SecurityException e) {
            fail(5, "Camera permission is not granted.");
        } catch (CameraAccessException e) {
            int reason = e.getReason();
            fail(reason == CameraAccessException.CAMERA_IN_USE || reason == CameraAccessException.CAMERA_DISCONNECTED ? 2
                : reason == CameraAccessException.MAX_CAMERAS_IN_USE ? 1
                : reason == CameraAccessException.CAMERA_DISABLED ? 5 : 6, "Cannot open the extension camera: " + e.getMessage(),
                reason == CameraAccessException.CAMERA_ERROR);
        } catch (RuntimeException e) {
            fail(6, "Cannot open the extension camera: " + e.getMessage());
        }
    }

    private void fail(int error, String message) { fail(error, message, false); }

    private void fail(int error, String message, boolean deviceFailure) {
        if (closed) return;
        closeNow();
        nativeError(handle, error, message, deviceFailure);
    }

    boolean configure(Surface preview, int fallbackWidth, int fallbackHeight, int width, int height, int bufferFormat,
                      boolean postviewEnabled, int postviewWidth, int postviewHeight, int postviewFormat,
                      long revision, float zoom, int[] values) {
        var controls = new KilnCameraExtensionRequest(revision, zoom, values);
        boolean queued = main.post(() -> configureNow(preview, fallbackWidth, fallbackHeight, width, height, bufferFormat,
                postviewEnabled, postviewWidth, postviewHeight, postviewFormat, controls));
        if (!queued && preview != null) preview.release();
        return queued;
    }

    private ImageReader createPostview(Size stillSize, int stillFormat, int selectedWidth, int selectedHeight, int selectedFormat) {
        if (Build.VERSION.SDK_INT < 34 || characteristics == null) return null;
        // Postview must match the still format on API 34. CameraX prefers YUV thereafter.
        int[] formats = KilnCameraExtensions.postviewFormats(stillFormat);
        if (selectedWidth > 0 && selectedHeight > 0) {
            final int format = KilnCameraExtensions.imageFormat(selectedFormat);
            final Size requested = new Size(selectedWidth, selectedHeight);
            for (int f : formats) if (f == format && characteristics.getPostviewSupportedSizes(mode, stillSize, format).contains(requested))
                return ImageReader.newInstance(selectedWidth, selectedHeight, format, 2);
            throw new IllegalArgumentException("The selected extension postview size is unavailable");
        }
        for (int format : formats) {
            try {
                Size best = null;
                long bestArea = 0;
                for (Size size : characteristics.getPostviewSupportedSizes(mode, stillSize, format)) {
                    long area = (long) size.getWidth() * size.getHeight();
                    if (size.getWidth() > 0 && size.getHeight() > 0 && area > bestArea) {
                        best = size;
                        bestArea = area;
                    }
                }
                if (best != null) return ImageReader.newInstance(best.getWidth(), best.getHeight(), format, 2);
            } catch (RuntimeException ignored) {} // Optional; try another declared format or omit it.
        }
        return null;
    }

    private void configureNow(Surface preview, int fallbackWidth, int fallbackHeight, int width, int height,
                              int bufferFormat, boolean postviewEnabled, int postviewWidth, int postviewHeight,
                              int postviewFormat, KilnCameraExtensionRequest controls) {
        if (closed || camera == null) { if (preview != null) preview.release(); return; }
        retire();
        Outputs next = null;
        SurfaceTexture fallback = null;
        ImageReader reader = null, postviews = null;
        try {
            if (width <= 0 || height <= 0) throw new IllegalArgumentException("The extension needs a still output.");
            if (preview == null) {
                if (fallbackWidth <= 0 || fallbackHeight <= 0)
                    throw new IllegalArgumentException("The extension needs a preview output.");
                fallback = new SurfaceTexture(false); // detached, like CameraX's extra Preview
                fallback.setDefaultBufferSize(fallbackWidth, fallbackHeight);
                preview = new Surface(fallback);
            }
            final int stillFormat;
            switch (bufferFormat) {
                case BUFFER_JPEG: stillFormat = ImageFormat.JPEG; break;
                case BUFFER_JPEG_R:
                    if (Build.VERSION.SDK_INT < 35) throw new IllegalArgumentException("JPEG/R extensions require Android 15.");
                    stillFormat = ImageFormat.JPEG_R;
                    break;
                case BUFFER_YUV420: stillFormat = ImageFormat.YUV_420_888; break;
                default: throw new IllegalArgumentException("Unknown extension still format.");
            }
            reader = ImageReader.newInstance(width, height, stillFormat, 2);
            postviews = postviewEnabled ? createPostview(new Size(width, height), stillFormat, postviewWidth, postviewHeight, postviewFormat) : null;
            final Outputs out = new Outputs(preview, fallback, reader, postviews, controls);
            next = out;
            allocated.add(out);
            current = out;
            ArrayList<OutputConfiguration> configs = new ArrayList<>(2);
            configs.add(new OutputConfiguration(preview));
            configs.add(new OutputConfiguration(reader.getSurface()));
            reader.setOnImageAvailableListener(images -> receive(out, images), main);
            if (postviews != null) postviews.setOnImageAvailableListener(images -> receivePostview(out, images), main);
            var config = new ExtensionSessionConfiguration(mode, configs, executor,
                new CameraExtensionSession.StateCallback() {
                    @Override public void onConfigured(CameraExtensionSession session) {
                        out.session = session;
                        if (current != out || closed) { closeSession(out); return; }
                        try {
                            startPreview(out);
                            if (out.pendingTrigger >= 0) {
                                int trigger = out.pendingTrigger;
                                out.pendingTrigger = -1;
                                triggerNow(out, out.controls, trigger);
                            }
                        } catch (CameraAccessException | RuntimeException e) {
                            fail(4, "Cannot start the extension preview: " + e.getMessage());
                            return;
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
                });
            if (Build.VERSION.SDK_INT >= 34 && postviews != null)
                config.setPostviewOutputConfiguration(new OutputConfiguration(postviews.getSurface()));
            camera.createExtensionSession(config);
        } catch (CameraAccessException | RuntimeException e) {
            if (next != null) release(next);
            else {
                if (postviews != null) postviews.close();
                if (reader != null) reader.close();
                if (preview != null) preview.release();
                if (fallback != null) fallback.release();
            }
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
            if (translated >= 0 && translated != observedMode) changedMode = observedMode = translated;
        }
        if (changedStrength >= 0 || changedMode >= 0) nativeExtensionResult(handle, changedStrength, changedMode);
    }

    private void observeFrame(Outputs out, KilnCameraExtensionRequest controls, TotalCaptureResult result, boolean repeating) {
        if (current != out || closed || out.controls.revision != controls.revision) return;
        observeResult(out, result);
        final int nightIndicator = repeating ? KilnCameraMetadata.nightModeIndicator(result) : KilnCameraMetadata.NO_NIGHT_INDICATOR;
        final String physicalId = repeating ? result.get(CaptureResult.LOGICAL_MULTI_CAMERA_ACTIVE_PHYSICAL_ID) : null;
        if (!reportsControlFrames && nightIndicator == KilnCameraMetadata.NO_NIGHT_INDICATOR && physicalId == null) return;
        final Integer af = result.get(CaptureResult.CONTROL_AF_STATE), ae = result.get(CaptureResult.CONTROL_AE_STATE);
        final Integer awb = result.get(CaptureResult.CONTROL_AWB_STATE), ev = result.get(CaptureResult.CONTROL_AE_EXPOSURE_COMPENSATION);
        nativeFrame(handle, controls.revision, af == null ? -1 : af, ae == null ? -1 : ae, awb == null ? -1 : awb,
            ev == null ? Integer.MIN_VALUE : ev, nightIndicator, physicalId);
    }

    private void startPreview(Outputs out) throws CameraAccessException {
        final var controls = out.controls;
        final long repeatingId = out.repeatingId + 1;
        CaptureRequest.Builder request = camera.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW);
        request.addTarget(out.preview);
        controls.apply(request, requestKeys, -1);
        applyStrength(request);
        out.session.setRepeatingRequest(request.build(), executor, new CameraExtensionSession.ExtensionCaptureCallback() {
            @Override public void onCaptureResultAvailable(CameraExtensionSession s, CaptureRequest r, TotalCaptureResult result) {
                if (out.repeatingId == repeatingId) observeFrame(out, controls, result, true);
            }
        });
        out.repeatingId = repeatingId;
    }

    boolean updateRequest(long revision, float zoom, int[] values) {
        return main.post(() -> {
            final Outputs out = current;
            if (closed || out == null) {
                nativeRequestError(handle, revision, "The extension session is not active.");
                return;
            }
            if (!reportsControlFrames) {
                nativeRequestError(handle, revision, "The extension did not expose control request keys.");
                return;
            }
            out.controls = new KilnCameraExtensionRequest(revision, zoom, values);
            if (out.session == null) return; // onConfigured uses the most recent settings.
            try { startPreview(out); }
            catch (CameraAccessException | RuntimeException e) {
                nativeRequestError(handle, revision, "The extension rejected the control request: " + e.getMessage());
            }
        });
    }

    boolean trigger(long revision, float zoom, int[] values, int trigger) {
        return main.post(() -> {
            final Outputs out = current;
            if (closed || out == null) {
                nativeRequestError(handle, revision, "The extension has no preview trigger surface.");
                return;
            }
            if (out.session == null) { out.pendingTrigger = trigger; return; }
            triggerNow(out, new KilnCameraExtensionRequest(revision, zoom, values), trigger);
        });
    }

    private void triggerNow(Outputs out, KilnCameraExtensionRequest controls, int trigger) {
        try {
            CaptureRequest.Builder request = camera.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW);
            request.addTarget(out.preview);
            controls.apply(request, requestKeys, trigger);
            applyStrength(request);
            out.session.capture(request.build(), executor, new CameraExtensionSession.ExtensionCaptureCallback() {
                @Override public void onCaptureResultAvailable(CameraExtensionSession s, CaptureRequest r, TotalCaptureResult result) {
                    observeFrame(out, controls, result, false);
                }
                @Override public void onCaptureFailed(CameraExtensionSession s, CaptureRequest r) {
                    if (current == out && out.controls.revision == controls.revision)
                        nativeRequestError(handle, controls.revision, "The extension trigger failed.");
                }
                @Override public void onCaptureFailed(CameraExtensionSession s, CaptureRequest r, int reason) {
                    onCaptureFailed(s, r);
                }
            });
        } catch (CameraAccessException | RuntimeException e) {
            nativeRequestError(handle, controls.revision, "The extension rejected the trigger: " + e.getMessage());
        }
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
        if (picture != null && (jpeg == null || (!picture.postviewSent && out.postviews != null))) out.abandoned = true;
        if (picture != null) nativePicture(handle, picture.token, jpeg, error, jpeg == null ? -1 : picture.flashState);
    }

    private void deliver(Outputs out) {
        Picture shot = out.picture;
        if (shot == null) return;
        final KilnCameraExtensionImage postview = shot.postview;
        if (!shot.postviewSent && postview != null && out.owns(shot, postview.timestamp)) {
            shot.postviewSent = true;
            shot.postview = null;
            nativePostview(handle, shot.token, postview.width, postview.height, shot.orientation, postview.planes, postview.strides);
        }
        final KilnCameraExtensionImage image = shot.image;
        if (image == null || shot.encoding || !out.owns(shot, image.timestamp)) return;
        // A supporting extension can deliver the image before the total capture result.
        // If the sequence ends without that result, still return the image as Unknown.
        if (reportsFlashState && !shot.resultComplete) return;
        shot.image = null;
        if (!image.isYuv()) {
            finish(out, image.planes[0], null);
            return;
        }
        shot.encoding = true;
        try {
            JPEG_ENCODER.execute(() -> {
                byte[] converted = null;
                try { converted = image.encodeJpeg(shot.quality, shot.orientation); }
                catch (RuntimeException | OutOfMemoryError ignored) {}
                final byte[] jpeg = converted;
                main.post(() -> {
                    if (!closed && current == out && out.picture == shot)
                        finish(out, jpeg, jpeg == null ? "Cannot encode the extension YUV image as JPEG." : null);
                });
            });
        } catch (RuntimeException e) {
            finish(out, null, "Cannot queue the extension JPEG encoding.");
        }
    }

    private void receivePostview(Outputs out, ImageReader images) {
        if (out.released) return;
        try (Image image = images.acquireNextImage()) {
            Picture shot = out.picture;
            if (image == null || current != out || shot == null || shot.postviewSent || (shot.events & REPORT_POSTVIEW) == 0) return;
            final long stamp = image.getTimestamp();
            if (shot.startedAt >= 0 && shot.resultAt >= 0 && !out.owns(shot, stamp)) return;
            shot.postview = KilnCameraExtensionImage.copy(image);
            deliver(out);
        } catch (RuntimeException ignored) {} // A bad preview must not fail the still capture.
    }

    private void receive(Outputs out, ImageReader images) {
        if (out.released) return;
        try (Image image = images.acquireNextImage()) {
            Picture shot = out.picture;
            if (image == null || current != out || shot == null || shot.encoding) return;
            long stamp = image.getTimestamp();
            if (shot.startedAt >= 0 && shot.resultAt >= 0 && !out.owns(shot, stamp)) return;
            if (image.getFormat() != images.getImageFormat()) {
                finish(out, null, "The extension returned a different still format.");
                return;
            }
            shot.image = KilnCameraExtensionImage.copy(image);
            if (shot.image == null) finish(out, null, "Cannot read the extension image planes.");
            else deliver(out);
        } catch (RuntimeException e) {
            if (current == out) finish(out, null, "Cannot read the extension photo.");
        }
    }

    boolean capture(long token, int quality, int orientation, int events, long revision, float zoom, int[] values) {
        var controls = new KilnCameraExtensionRequest(revision, zoom, values);
        return main.post(() -> {
            Outputs out = current;
            if (closed || out == null || out.released || out.pictures == null || out.picture != null) {
                nativePicture(handle, token, null, "The extension has no JPEG output.", -1);
                return;
            }
            out.picture = new Picture(token, quality, orientation, events, controls);
            if (out.session != null) submit(out, out.picture);
        });
    }

    private void submit(Outputs out, Picture picture) {
        try {
            CaptureRequest.Builder request = camera.createCaptureRequest(CameraDevice.TEMPLATE_STILL_CAPTURE);
            request.addTarget(out.pictures.getSurface());
            if (out.postviews != null) request.addTarget(out.postviews.getSurface());
            picture.controls.apply(request, requestKeys, -1);
            if (out.pictures.getImageFormat() != ImageFormat.YUV_420_888) {
                // Camera2 extensions always expose these output keys for JPEG/JPEG-R.
                request.set(CaptureRequest.JPEG_QUALITY, (byte) Math.min(100, Math.max(1, picture.quality)));
                request.set(CaptureRequest.JPEG_ORIENTATION, picture.orientation);
            }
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
                    if (current == out && out.controls.revision == picture.controls.revision) {
                        if (out.fallbackTexture != null) observeFrame(out, picture.controls, result, false);
                        else observeResult(out, result);
                    }
                    if (current == out && out.picture == picture) {
                        Long stamp = result.get(CaptureResult.SENSOR_TIMESTAMP);
                        if (stamp != null) picture.resultAt = stamp;
                        picture.flashState = KilnCameraMetadata.flashState(result);
                        picture.resultComplete = true;
                        deliver(out);
                    }
                }
                @Override public void onCaptureSequenceCompleted(CameraExtensionSession s, int seq) {
                    if (current == out && out.picture == picture) {
                        picture.resultComplete = true;
                        deliver(out);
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
