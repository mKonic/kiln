package dev.kiln;

import android.content.Context;
import android.graphics.ImageFormat;
import android.graphics.Rect;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraManager;
import android.os.Build;
import android.util.Size;

import java.util.Arrays;
import java.util.LinkedHashSet;
import java.util.Set;

/** RAW_SENSOR formats usable by the platform DngCreator. */
final class KilnCameraRawFormats {
    private KilnCameraRawFormats() {}

    static CameraManager manager() {
        Context context = KilnContent.context();
        return context == null ? null : context.getSystemService(CameraManager.class);
    }

    static boolean simultaneousJpegAllowed(String device, String model) {
        // CameraX SimultaneousRawJpegNotSupportedQuirk: maximum-resolution dual output fails.
        return !"op56dbl1".equalsIgnoreCase(device) && !"cph2525".equalsIgnoreCase(model);
    }

    private static boolean matches(Size size, int width, int height) {
        return size.getWidth() == width && size.getHeight() == height || size.getWidth() == height && size.getHeight() == width;
    }

    static Set<Size> sizes(CameraCharacteristics info, String device) {
        final int[] caps = info.get(CameraCharacteristics.REQUEST_AVAILABLE_CAPABILITIES);
        final var map = info.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
        if (caps == null || map == null || !map.isOutputSupportedFor(ImageFormat.RAW_SENSOR) ||
                Arrays.stream(caps).noneMatch(c -> c == CameraCharacteristics.REQUEST_AVAILABLE_CAPABILITIES_RAW)) return Set.of();
        var result = new LinkedHashSet<Size>();
        for (Size[] group : new Size[][] { map.getOutputSizes(ImageFormat.RAW_SENSOR), map.getHighResolutionOutputSizes(ImageFormat.RAW_SENSOR) }) {
            if (group != null) result.addAll(Arrays.asList(group));
        }
        // CameraX DngCreatorSizeMismatchQuirk: these HALs also declare cropped RAW buffers.
        if ("olive".equalsIgnoreCase(device) || "olivelite".equalsIgnoreCase(device)) {
            Size pixels = info.get(CameraCharacteristics.SENSOR_INFO_PIXEL_ARRAY_SIZE);
            Rect active = info.get(CameraCharacteristics.SENSOR_INFO_PRE_CORRECTION_ACTIVE_ARRAY_SIZE);
            if (pixels != null || active != null) result.removeIf(s ->
                !(pixels != null && matches(s, pixels.getWidth(), pixels.getHeight())) &&
                !(active != null && matches(s, active.width(), active.height())));
        }
        return result;
    }

    // First word: dual format allowed; then (width, height) pairs.
    static int[] query(String id) {
        CameraManager manager = manager();
        if (manager == null) return null;
        try {
            CameraCharacteristics info = manager.getCameraCharacteristics(id);
            Set<Size> sizes = sizes(info, Build.DEVICE);
            int[] result = new int[1 + sizes.size() * 2];
            var map = info.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            result[0] = !sizes.isEmpty() && map != null && map.isOutputSupportedFor(ImageFormat.JPEG) &&
                simultaneousJpegAllowed(Build.DEVICE, Build.MODEL) ? 1 : 0;
            int index = 1;
            for (Size size : sizes) {
                result[index++] = size.getWidth();
                result[index++] = size.getHeight();
            }
            return result;
        } catch (CameraAccessException | RuntimeException e) { return null; }
    }
}
