package dev.kiln;

import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.params.DynamicRangeProfiles;
import android.os.Build;

/** CameraX's model-specific HLG recording constraint; a positive HAL query does not supersede it. */
final class KilnCameraHlgStabilizationQuirk {
    private KilnCameraHlgStabilizationQuirk() {}

    static boolean rejects(int stabilization, long profile, int width, int height) {
        return rejects(Build.MANUFACTURER, Build.BRAND, Build.DEVICE, stabilization, profile, width, height);
    }

    static boolean rejects(String manufacturer, String brand, String device, int stabilization,
                           long profile, int width, int height) {
        if (stabilization != CaptureRequest.CONTROL_VIDEO_STABILIZATION_MODE_ON || profile != DynamicRangeProfiles.HLG10 ||
                width <= 0 || height <= 0 || (long) width * height < 3840L * 2160L) return false;
        if (!"Samsung".equalsIgnoreCase(manufacturer) && !"Samsung".equalsIgnoreCase(brand)) return false;
        return "m1q".equalsIgnoreCase(device) || "m2q".equalsIgnoreCase(device) || "m3q".equalsIgnoreCase(device);
    }
}
