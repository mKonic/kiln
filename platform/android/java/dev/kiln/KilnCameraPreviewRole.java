package dev.kiln;

import android.hardware.camera2.CameraMetadata;

/** CameraX's ordered single PRIVATE preview combinations (normal, 8-bit capture). */
final class KilnCameraPreviewRole {
    private KilnCameraPreviewRole() {}

    static long select(long[] advertised, boolean preferPreview, long previewAreaLimit, int width, int height) {
        if (advertised == null || width <= 0 || height <= 0) return 0;
        final long area = (long) width * height;
        final long preview = CameraMetadata.SCALER_AVAILABLE_STREAM_USE_CASES_PREVIEW;
        final long mixed = CameraMetadata.SCALER_AVAILABLE_STREAM_USE_CASES_PREVIEW_VIDEO_STILL;
        if (preferPreview && area <= previewAreaLimit && contains(advertised, preview)) return preview;
        if (area <= 1920L * 1440L && contains(advertised, mixed)) return mixed;
        return 0; // DEFAULT
    }

    private static boolean contains(long[] advertised, long role) {
        for (long value : advertised) if (value == role) return true;
        return false;
    }
}
