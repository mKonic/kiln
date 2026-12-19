package dev.kiln;

import android.annotation.TargetApi;
import android.hardware.camera2.params.DynamicRangeProfiles;
import android.os.Build;
import java.util.Set;

/** CameraX's DolbyVisionStreamProfileCorrector: Xiaomi 17 Pro Max oversaturates ten-bit Dolby Vision streams. */
@TargetApi(33)
final class KilnCameraDolbyVisionQuirk {
    private static final long TEN_BIT = DynamicRangeProfiles.DOLBY_VISION_10B_HDR_OEM | DynamicRangeProfiles.DOLBY_VISION_10B_HDR_OEM_PO
        | DynamicRangeProfiles.DOLBY_VISION_10B_HDR_REF | DynamicRangeProfiles.DOLBY_VISION_10B_HDR_REF_PO;

    private KilnCameraDolbyVisionQuirk() {}

    /** The profile to configure the camera's output with. The encoder keeps recording Dolby Vision, which takes HLG. */
    static long streamProfile(long profile, DynamicRangeProfiles profiles) {
        return profiles == null ? profile : streamProfile(Build.MANUFACTURER, Build.BRAND, Build.MODEL, profile, profiles.getSupportedProfiles());
    }

    static long streamProfile(String manufacturer, String brand, String model, long profile, Set<Long> supported) {
        if ((profile & TEN_BIT) == 0 || !"2509FPN0BC".equalsIgnoreCase(model)) return profile;
        if (!"Xiaomi".equalsIgnoreCase(manufacturer) && !"Xiaomi".equalsIgnoreCase(brand)) return profile;
        return supported.contains(DynamicRangeProfiles.HLG10) ? DynamicRangeProfiles.HLG10 : profile;
    }
}
