package dev.kiln;

import android.content.Context;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraManager;

final class KilnCameraOptics {
    private static final float UNKNOWN = 1f;

    static float intrinsicZoomRatio(String id) {
        Context context = KilnContent.context();
        CameraManager cameras = context == null ? null : context.getSystemService(CameraManager.class);
        if (cameras == null || id == null || id.isEmpty()) return UNKNOWN;
        try {
            var target = cameras.getCameraCharacteristics(id);
            var targetFacing = target.get(CameraCharacteristics.LENS_FACING);
            int targetAngle = viewAngleDegrees(target);
            if (targetFacing == null || targetAngle <= 0) return UNKNOWN;
            // CameraX uses the first same-facing entry in CameraManager's order. A hidden
            // physical lens can be the target even though it is not in this reference list.
            for (String candidate : cameras.getCameraIdList()) {
                var info = candidate.equals(id) ? target : cameras.getCameraCharacteristics(candidate);
                var facing = info.get(CameraCharacteristics.LENS_FACING);
                if (facing == null) return UNKNOWN;
                if (facing.equals(targetFacing)) {
                    int referenceAngle = viewAngleDegrees(info);
                    return referenceAngle > 0 ? Math.round(100f * ((float) referenceAngle / targetAngle)) / 100f : UNKNOWN;
                }
            }
        } catch (CameraAccessException | RuntimeException ignored) {
            // Camera characteristics can become unavailable, e.g. when a USB camera is unplugged.
        }
        return UNKNOWN;
    }

    private static int viewAngleDegrees(CameraCharacteristics info) {
        var focal = info.get(CameraCharacteristics.LENS_INFO_AVAILABLE_FOCAL_LENGTHS);
        var physical = info.get(CameraCharacteristics.SENSOR_INFO_PHYSICAL_SIZE);
        var active = info.get(CameraCharacteristics.SENSOR_INFO_ACTIVE_ARRAY_SIZE);
        var pixels = info.get(CameraCharacteristics.SENSOR_INFO_PIXEL_ARRAY_SIZE);
        var orientation = info.get(CameraCharacteristics.SENSOR_ORIENTATION);
        if (focal == null || focal.length == 0 || physical == null || active == null || pixels == null || orientation == null)
            return 0;
        boolean portrait = orientation == 90 || orientation == 270;
        float physicalSide = portrait ? physical.getHeight() : physical.getWidth();
        int activeSide = portrait ? active.height() : active.width();
        int pixelSide = portrait ? pixels.getHeight() : pixels.getWidth();
        if (!Float.isFinite(focal[0]) || focal[0] <= 0 || !Float.isFinite(physicalSide) || physicalSide <= 0 ||
            activeSide <= 0 || pixelSide <= 0) return 0;
        float activeLength = physicalSide * activeSide / pixelSide;
        // The reference implementation truncates the two angles before rounding the ratio.
        return (int) Math.toDegrees(2 * Math.atan(activeLength / (2 * focal[0])));
    }

    private KilnCameraOptics() {}
}
