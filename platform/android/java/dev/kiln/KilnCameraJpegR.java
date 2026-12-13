package dev.kiln;

import android.content.Context;
import android.graphics.ImageFormat;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraManager;
import android.media.Image;
import android.media.ImageReader;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.Size;
import android.view.Surface;

import java.nio.ByteBuffer;
import java.util.LinkedHashSet;

/** A JPEG/R consumer for the ordinary NDK Camera2 session. The NDK ImageReader lacks JPEG/R. */
final class KilnCameraJpegR {
    private final long camera;
    private final HandlerThread thread = new HandlerThread("kiln-camera-jpegr");
    private ImageReader reader;

    static int[] sizes(String id, boolean backportedFix) {
        if (Build.VERSION.SDK_INT < 34 || !KilnJpegRCompatibility.isSupported(Build.BRAND, Build.FINGERPRINT, backportedFix)) {
            return null;
        }
        Context context = KilnContent.context();
        CameraManager manager = context == null ? null : context.getSystemService(CameraManager.class);
        if (manager == null) return null;
        try {
            var streams = manager.getCameraCharacteristics(id).get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            if (streams == null || !streams.isOutputSupportedFor(ImageFormat.JPEG_R)) return null;
            var sizes = new LinkedHashSet<Size>();
            for (Size[] group : new Size[][] { streams.getOutputSizes(ImageFormat.JPEG_R),
                                              streams.getHighResolutionOutputSizes(ImageFormat.JPEG_R) }) {
                if (group != null) for (Size size : group) sizes.add(size);
            }
            int[] result = new int[sizes.size() * 2];
            int i = 0;
            for (Size size : sizes) {
                result[i++] = size.getWidth();
                result[i++] = size.getHeight();
            }
            return result;
        } catch (CameraAccessException | RuntimeException e) { return null; }
    }

    private KilnCameraJpegR(long camera) { this.camera = camera; }

    static KilnCameraJpegR open(long camera, int width, int height) {
        if (Build.VERSION.SDK_INT < 34) return null;
        var peer = new KilnCameraJpegR(camera);
        try {
            peer.reader = ImageReader.newInstance(width, height, ImageFormat.JPEG_R, 2);
            peer.thread.start();
            peer.reader.setOnImageAvailableListener(peer::onImage, new Handler(peer.thread.getLooper()));
            return peer;
        } catch (RuntimeException e) {
            peer.close();
            return null;
        }
    }

    Surface surface() { return reader.getSurface(); }

    synchronized void close() {
        if (reader != null) {
            try { reader.close(); }
            finally { reader = null; thread.quitSafely(); }
        }
    }

    private synchronized void onImage(ImageReader source) {
        if (reader != source) return;
        long token = nativeStillToken(camera);
        try (Image image = source.acquireNextImage()) {
            if (image == null || token == 0) return;
            long timestamp = image.getTimestamp();
            ByteBuffer data = null;
            if (image.getFormat() == ImageFormat.JPEG_R) {
                Image.Plane[] planes = image.getPlanes();
                if (planes.length == 1) data = planes[0].getBuffer();
            }
            // Camera2 wrote the whole JPEG/R container, including its gain map. Do not decode or
            // re-encode it before saving. The direct plane is valid only during this JNI call.
            nativeImage(camera, token, timestamp, data, data == null ? 0 : data.position(), data == null ? 0 : data.remaining());
        } catch (IllegalStateException | UnsupportedOperationException ignored) {
            // The camera's capture failure/timeout owns request failure, not an untagged reader event.
        }
    }

    private static native long nativeStillToken(long camera);
    private static native void nativeImage(long camera, long token, long timestamp, ByteBuffer data, int offset, int length);
}
