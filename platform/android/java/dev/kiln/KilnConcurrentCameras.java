package dev.kiln;

import android.content.Context;
import android.content.pm.PackageManager;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraManager;
import android.os.Build;

/** Camera2's declared groups of devices that can be configured concurrently. */
final class KilnConcurrentCameras {
    private KilnConcurrentCameras() {}

    static boolean hasConcurrentFeature() {
        Context context = KilnContent.context();
        return context != null && context.getPackageManager().hasSystemFeature(PackageManager.FEATURE_CAMERA_CONCURRENT);
    }

    static String[][] query() {
        Context context = KilnContent.context();
        if (context == null) return null;
        // ConcurrentCameraUnsupportedQuirk: the OPPO Find N3 Flip declares groups it can't run.
        if ("PHT110".equalsIgnoreCase(Build.MODEL) && ("OPPO".equalsIgnoreCase(Build.BRAND) || "OPPO".equalsIgnoreCase(Build.MANUFACTURER)))
            return new String[0][];
        CameraManager manager = context.getSystemService(CameraManager.class);
        if (manager == null) return null;
        try {
            var groups = manager.getConcurrentCameraIds();
            var result = new String[groups.size()][];
            int i = 0;
            for (var group : groups) result[i++] = group.toArray(new String[0]);
            return result;
        } catch (CameraAccessException | RuntimeException e) { return null; }
    }
}
