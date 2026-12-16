package dev.kiln;

import android.hardware.camera2.CameraMetadata;

/** CameraX's ordered stream-role combinations for ordinary 8-bit capture. */
final class KilnCameraPreviewRole {
    private KilnCameraPreviewRole() {}

    static long select(long[] advertised, boolean preferPreview, long previewAreaLimit,
                       int width, int height, int analysisWidth, int analysisHeight) {
        if (advertised == null || width <= 0 || height <= 0) return 0;
        final long area = (long) width * height;
        final long preview = CameraMetadata.SCALER_AVAILABLE_STREAM_USE_CASES_PREVIEW;
        final long mixed = CameraMetadata.SCALER_AVAILABLE_STREAM_USE_CASES_PREVIEW_VIDEO_STILL;
        if (analysisWidth != 0 || analysisHeight != 0) {
            // GuaranteedConfigurationsUtil: PRIVATE PREVIEW + YUV PREVIEW has PREVIEW on both.
            return analysisWidth > 0 && analysisHeight > 0 && area <= previewAreaLimit &&
                (long) analysisWidth * analysisHeight <= previewAreaLimit && contains(advertised, preview) ? preview : 0;
        }
        if (preferPreview && area <= previewAreaLimit && contains(advertised, preview)) return preview;
        if (area <= 1920L * 1440L && contains(advertised, mixed)) return mixed;
        return 0; // DEFAULT
    }

    static long analysisOnly(long[] advertised, int width, int height) {
        final long mixed = CameraMetadata.SCALER_AVAILABLE_STREAM_USE_CASES_PREVIEW_VIDEO_STILL;
        return width > 0 && height > 0 && (long) width * height <= 1920L * 1440L && contains(advertised, mixed) ? mixed : 0;
    }

    static long still(long[] advertised, long previewAreaLimit, boolean hasPreview, boolean embedded,
                      int width, int height, int analysisWidth, int analysisHeight) {
        final long capture = CameraMetadata.SCALER_AVAILABLE_STREAM_USE_CASES_STILL_CAPTURE;
        final long preview = CameraMetadata.SCALER_AVAILABLE_STREAM_USE_CASES_PREVIEW;
        if (advertised == null || !contains(advertised, capture)) return 0;
        if (analysisWidth != 0 || analysisHeight != 0) {
            // YUV is eligible only as PREVIEW alongside PRIVATE Preview and JPEG MAXIMUM.
            if (!hasPreview || analysisWidth <= 0 || analysisHeight <= 0 || (long) analysisWidth * analysisHeight > previewAreaLimit)
                return 0;
        }
        if (!hasPreview) return capture;
        return embedded && width > 0 && height > 0 && (long) width * height <= previewAreaLimit &&
            contains(advertised, preview) ? preview : 0;
    }

    static long record(long[] advertised, long previewAreaLimit, boolean hasPreview, boolean embedded, int width, int height) {
        final long video = CameraMetadata.SCALER_AVAILABLE_STREAM_USE_CASES_VIDEO_RECORD;
        final long preview = CameraMetadata.SCALER_AVAILABLE_STREAM_USE_CASES_PREVIEW;
        if (advertised == null || !contains(advertised, video)) return 0;
        if (!hasPreview) return video;
        return embedded && width > 0 && height > 0 && (long) width * height <= previewAreaLimit &&
            contains(advertised, preview) ? preview : 0;
    }

    private static boolean contains(long[] advertised, long role) {
        if (advertised == null) return false;
        for (long value : advertised) if (value == role) return true;
        return false;
    }
}
