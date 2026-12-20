package dev.kiln;

import android.annotation.TargetApi;
import android.hardware.camera2.CaptureResult;
import android.media.MediaActionSound;
import android.os.Build;

final class KilnCameraMetadata {
    // Distinct from UNKNOWN (0): an omitted result must not reset the previous recommendation.
    static final int NO_NIGHT_INDICATOR = -1;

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
