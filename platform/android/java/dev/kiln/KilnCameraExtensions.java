package dev.kiln;

import android.content.Context;
import android.graphics.ImageFormat;
import android.graphics.SurfaceTexture;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraExtensionCharacteristics;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.CaptureResult;
import android.os.Build;
import android.util.Size;
import java.util.Collections;
import java.util.List;

/** Camera2 capability query for the pinned CameraX extension path (API 33+). */
final class KilnCameraExtensions {
    private KilnCameraExtensions() {}

    static int toCamera2(int mode) {
        switch (mode) {
            case 1: return CameraExtensionCharacteristics.EXTENSION_BOKEH;
            case 2: return CameraExtensionCharacteristics.EXTENSION_HDR;
            case 3: return CameraExtensionCharacteristics.EXTENSION_NIGHT;
            case 4: return CameraExtensionCharacteristics.EXTENSION_FACE_RETOUCH;
            case 5: return CameraExtensionCharacteristics.EXTENSION_AUTOMATIC;
            default: return mode;
        }
    }

    static int toCameraX(int mode) {
        switch (mode) {
            case CameraExtensionCharacteristics.EXTENSION_BOKEH: return 1;
            case CameraExtensionCharacteristics.EXTENSION_HDR: return 2;
            case CameraExtensionCharacteristics.EXTENSION_NIGHT: return 3;
            case CameraExtensionCharacteristics.EXTENSION_FACE_RETOUCH: return 4;
            case CameraExtensionCharacteristics.EXTENSION_AUTOMATIC: return 5;
            case 5: return -1; // Camera2 eyes-free videography is not an ImageCapture extension.
            default: return mode;
        }
    }

    static boolean isQuirkDisabled(String brand, String model, String id, int mode) {
        if (mode == 0 || !"Samsung".equalsIgnoreCase(brand)) return false;
        if ("SM-A528B".equalsIgnoreCase(model)) return "0".equals(id) && (mode == 1 || mode == 2 || mode == 4);
        if ("SM-S901U".equalsIgnoreCase(model) || "SM-S908U1".equalsIgnoreCase(model)) return "3".equals(id);
        return "SM-F946U1".equalsIgnoreCase(model) && mode == 5 && ("1".equals(id) || "3".equals(id));
    }

    private static List<Size> sizes(CameraExtensionCharacteristics c, int mode, int format) {
        try { return c.getExtensionSupportedSizes(mode, format); }
        catch (IllegalArgumentException ignored) { return Collections.emptyList(); }
    }

    private static int[] flatten(List<Size> sizes) {
        int[] out = new int[sizes.size() * 2];
        int i = 0;
        for (Size size : sizes) { out[i++] = size.getWidth(); out[i++] = size.getHeight(); }
        return out;
    }

    static long[] estimatedLatency(String id, int mode, int width, int height) {
        if (Build.VERSION.SDK_INT < 33 || mode <= 0 || isQuirkDisabled(Build.BRAND, Build.MODEL, id, mode)) return null;
        final Context context = KilnContent.context();
        final CameraManager manager = context == null ? null : context.getSystemService(CameraManager.class);
        if (manager == null) return null;
        try {
            final var characteristics = manager.getCameraExtensionCharacteristics(id);
            final var range = characteristics.getEstimatedCaptureLatencyRangeMillis(toCamera2(mode),
                new Size(width, height), ImageFormat.JPEG);
            return range == null ? null : new long[] { range.getLower(), range.getUpper() };
        } catch (CameraAccessException | RuntimeException e) { return null; }
    }

    static int bufferFormat(int imageFormat) {
        if (imageFormat == ImageFormat.JPEG) return 0;
        if (imageFormat == ImageFormat.JPEG_R) return 1;
        if (imageFormat == ImageFormat.YUV_420_888) return 2;
        throw new IllegalArgumentException("Unknown extension capture format");
    }

    static int imageFormat(int bufferFormat) {
        if (bufferFormat == 0) return ImageFormat.JPEG;
        if (bufferFormat == 1) return ImageFormat.JPEG_R;
        if (bufferFormat == 2) return ImageFormat.YUV_420_888;
        throw new IllegalArgumentException("Unknown extension capture buffer format");
    }

    static int[] postviewFormats(int stillFormat) {
        return Build.VERSION.SDK_INT >= 35 ? new int[]{ImageFormat.YUV_420_888, ImageFormat.JPEG, ImageFormat.JPEG_R}
            : new int[]{stillFormat};
    }

    static int[] queryPostview(String id, int mode, int width, int height, int stillBufferFormat) {
        if (Build.VERSION.SDK_INT < 34 || mode <= 0 || width <= 0 || height <= 0 ||
                isQuirkDisabled(Build.BRAND, Build.MODEL, id, mode)) return null;
        final Context context = KilnContent.context();
        final CameraManager manager = context == null ? null : context.getSystemService(CameraManager.class);
        if (manager == null) return null;
        try {
            final var c = manager.getCameraExtensionCharacteristics(id);
            final int extension = toCamera2(mode);
            if (!c.isPostviewAvailable(extension)) return null;
            final Size stillSize = new Size(width, height);
            for (int format : postviewFormats(imageFormat(stillBufferFormat))) {
                try {
                    var candidates = c.getPostviewSupportedSizes(extension, stillSize, format);
                    var valid = new java.util.ArrayList<Size>(candidates.size());
                    for (Size candidate : candidates) if (candidate.getWidth() > 0 && candidate.getHeight() > 0 &&
                            candidate.getWidth() <= width && candidate.getHeight() <= height) valid.add(candidate);
                    if (valid.isEmpty()) continue;
                    var sizes = flatten(valid);
                    var out = new int[1 + sizes.length];
                    out[0] = bufferFormat(format);
                    System.arraycopy(sizes, 0, out, 1, sizes.length);
                    return out;
                } catch (RuntimeException notSupported) { /* Try another postview format. */ }
            }
        } catch (CameraAccessException | RuntimeException e) { return null; }
        return null;
    }

    // Rows: PRIVATE preview, JPEG, YUV, JPEG/R, optional feature bits.
    static int[][] query(String id, int mode) {
        if (Build.VERSION.SDK_INT < 33 || mode <= 0 || isQuirkDisabled(Build.BRAND, Build.MODEL, id, mode)) return null;
        final Context context = KilnContent.context();
        final CameraManager manager = context == null ? null : context.getSystemService(CameraManager.class);
        if (manager == null) return null;
        final int extension = toCamera2(mode);
        try {
            final CameraExtensionCharacteristics c = manager.getCameraExtensionCharacteristics(id);
            if (Build.VERSION.SDK_INT >= 37) {
                // Android 37 can explicitly recognize modes not in the standard list.
                if (!c.isExtensionSupported(extension)) return null;
            } else if (!c.getSupportedExtensions().contains(extension)) return null;
            var keys = KilnCameraExtensionRequest.keys(c, extension);
            int bits = 0;
            if (Build.VERSION.SDK_INT >= 34) {
                if (keys.contains(CaptureRequest.EXTENSION_STRENGTH)) bits |= 1;
                try {
                    if (c.getAvailableCaptureResultKeys(extension).contains(CaptureResult.EXTENSION_CURRENT_TYPE)) bits |= 2;
                } catch (RuntimeException ignored) {}
                if (!("Xiaomi".equalsIgnoreCase(Build.BRAND) && "dada".equalsIgnoreCase(Build.DEVICE))) {
                    try { if (c.isPostviewAvailable(extension)) bits |= 4; } catch (RuntimeException ignored) {}
                    try { if (c.isCaptureProcessProgressAvailable(extension)) bits |= 8; } catch (RuntimeException ignored) {}
                }
            }
            return new int[][] {
                flatten(c.getExtensionSupportedSizes(extension, SurfaceTexture.class)),
                flatten(sizes(c, extension, ImageFormat.JPEG)),
                flatten(sizes(c, extension, ImageFormat.YUV_420_888)),
                Build.VERSION.SDK_INT >= 35 ? flatten(sizes(c, extension, ImageFormat.JPEG_R)) : new int[0],
                new int[] { bits, KilnCameraExtensionRequest.controls(keys) }
            };
        } catch (CameraAccessException | IllegalArgumentException | SecurityException e) {
            return null;
        }
    }
}
