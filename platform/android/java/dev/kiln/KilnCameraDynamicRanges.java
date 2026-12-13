package dev.kiln;

import android.annotation.TargetApi;
import android.content.Context;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.params.DynamicRangeProfiles;
import android.os.Build;

/** Stock Camera2 output capabilities, independently of what a video encoder can accept. */
final class KilnCameraDynamicRanges {
    private KilnCameraDynamicRanges() {}

    // recommended ten-bit ID, then triples of profile ID, companion mask and extra latency
    static long[] query(String cameraId) {
        final Context context = KilnContent.context();
        final CameraManager manager = context == null ? null : context.getSystemService(CameraManager.class);
        if (manager == null) return new long[0];
        try {
            final CameraCharacteristics camera = manager.getCameraCharacteristics(cameraId);
            if (Build.VERSION.SDK_INT >= 33) return Api33.query(camera);
            return new long[]{0, 1, 0, 0};  // STANDARD (SDR) is implicit before API 33.
        } catch (CameraAccessException | RuntimeException unavailable) {
            return new long[0];
        }
    }

    @TargetApi(33)
    private static final class Api33 {
        static long[] query(CameraCharacteristics camera) {
            final DynamicRangeProfiles profiles = camera.get(CameraCharacteristics.REQUEST_AVAILABLE_DYNAMIC_RANGE_PROFILES);
            if (profiles == null) return new long[]{0, DynamicRangeProfiles.STANDARD, 0, 0};
            final var supported = profiles.getSupportedProfiles();
            final long[] result = new long[1 + 3 * supported.size()];
            final int[] capabilities = camera.get(CameraCharacteristics.REQUEST_AVAILABLE_CAPABILITIES);
            if (capabilities != null) for (int capability : capabilities) {
                if (capability == CameraCharacteristics.REQUEST_AVAILABLE_CAPABILITIES_DYNAMIC_RANGE_TEN_BIT) {
                    final Long recommended = camera.get(CameraCharacteristics.REQUEST_RECOMMENDED_TEN_BIT_DYNAMIC_RANGE_PROFILE);
                    if (recommended != null && supported.contains(recommended)) result[0] = recommended;
                    break;
                }
            }
            int i = 1;
            for (long id : supported) {
                long companions = 0;
                for (long allowed : profiles.getProfileCaptureRequestConstraints(id)) companions |= allowed;
                result[i++] = id;
                result[i++] = companions;
                result[i++] = profiles.isExtraLatencyPresent(id) ? 1 : 0;
            }
            return result;
        }
    }
}
