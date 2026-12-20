package dev.kiln;

import android.annotation.TargetApi;
import android.graphics.ImageFormat;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureResult;
import android.media.MediaActionSound;
import android.os.Build;

final class KilnCameraMetadata {
    // Distinct from UNKNOWN (0): an omitted result must not reset the previous recommendation.
    static final int NO_NIGHT_INDICATOR = -1;

    static int[] resolutionSizes(String id, int format) {
        var context = KilnContent.context();
        var manager = context == null ? null : context.getSystemService(CameraManager.class);
        if (manager == null) return new int[0];
        final int imageFormat;
        switch (format) {
            case 0: imageFormat = ImageFormat.PRIVATE; break;
            case 1: imageFormat = ImageFormat.JPEG; break;
            case 2: imageFormat = ImageFormat.YUV_420_888; break;
            case 3: if (Build.VERSION.SDK_INT < 34) return new int[0]; imageFormat = ImageFormat.JPEG_R; break;
            case 4: imageFormat = ImageFormat.RAW_SENSOR; break;
            default: return new int[0];
        }
        try {
            var map = manager.getCameraCharacteristics(id).get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            if (map == null) return new int[0];
            var normal = map.getOutputSizes(imageFormat);
            var high = map.getHighResolutionOutputSizes(imageFormat);
            if (normal == null && high == null) return new int[0];
            int count = normal == null ? 0 : normal.length;
            int[] pairs = new int[1 + 2 * (count + (high == null ? 0 : high.length))];
            pairs[0] = count;
            int i = 1;
            if (normal != null) for (var size : normal) {
                pairs[i++] = size.getWidth(); pairs[i++] = size.getHeight();
            }
            if (high != null) for (var size : high) {
                pairs[i++] = size.getWidth(); pairs[i++] = size.getHeight();
            }
            return pairs;
        } catch (CameraAccessException | RuntimeException unavailable) { return new int[0]; }
    }

    static int flashState(CaptureResult result) {
        Integer value = result == null ? null : result.get(CaptureResult.FLASH_STATE);
        return value == null ? -1 : value;
    }

    static int nightModeIndicator(CaptureResult result) {
        return Build.VERSION.SDK_INT >= 36 ? Api36.nightModeIndicator(result) : NO_NIGHT_INDICATOR;
    }

    @TargetApi(36)
    private static final class Api36 {
        static int nightModeIndicator(CaptureResult result) {
            Integer value = result.get(CaptureResult.EXTENSION_NIGHT_MODE_INDICATOR);
            if (value == null) return NO_NIGHT_INDICATOR;
            if (value == CaptureResult.EXTENSION_NIGHT_MODE_INDICATOR_OFF ||
                value == CaptureResult.EXTENSION_NIGHT_MODE_INDICATOR_ON) return value;
            return CaptureResult.EXTENSION_NIGHT_MODE_INDICATOR_UNKNOWN;
        }
    }

    @SuppressWarnings("deprecation")
    static boolean mustPlayShutterSound() {
        if (Build.VERSION.SDK_INT >= 33) return Api33.mustPlayShutterSound();
        if (android.hardware.Camera.getNumberOfCameras() < 1) return false;
        try {
            var info = new android.hardware.Camera.CameraInfo();
            // Camera1 reports the same regional policy for all camera IDs.
            android.hardware.Camera.getCameraInfo(0, info);
            return !info.canDisableShutterSound;
        } catch (RuntimeException ignored) {
            return false;
        }
    }

    @TargetApi(33)
    private static final class Api33 {
        static boolean mustPlayShutterSound() { return MediaActionSound.mustPlayShutterSound(); }
    }

    private KilnCameraMetadata() {}
}
