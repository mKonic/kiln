package dev.kiln;

import android.os.Build;

/** CameraX camera2 and video quirks requiring a buffer copy, not just a different intent. */
final class KilnCameraProcessingQuirk {
    private KilnCameraProcessingQuirk() { }

    static boolean enabledFor(long profile) {
        return enabled() || (profile > 1 && samsungHdr(Build.BRAND, Build.DEVICE));
    }

    // HdrRepeatingRequestFailureQuirk applies even to video-only sessions, not to SDR.
    static boolean samsungHdr(String brand, String device) {
        if (!"samsung".equalsIgnoreCase(brand)) return false;
        switch (device.toLowerCase(java.util.Locale.ROOT)) {
            case "pa1q": case "pa2q": case "pa3q":
            case "m1q": case "m2q": case "m3q":
            case "q7q": case "q7mq": case "h8q": return true;
            default: return false;
        }
    }

    static boolean enabled() {
        return matches(Build.MODEL, Build.DEVICE, Build.BRAND, Build.MANUFACTURER, Build.PRODUCT,
            Build.HARDWARE, Build.SOC_MANUFACTURER, Build.VERSION.SDK_INT);
    }

    static boolean matches(String model, String device, String brand, String manufacturer, String product,
                           String hardware, String soc, int sdk) {
        // PreviewDelayWhenVideoCaptureIsBound, ImageCaptureFailedWhenVideoCaptureIsBound.
        if (KilnCameraRecordingIntentQuirk.sharedProcessingModels(model, device, brand, manufacturer) ||
            (sdk == 29 && "pixel 4 xl".equalsIgnoreCase(model)) ||
            (vendor("Motorola", brand, manufacturer) && "moto e13".equalsIgnoreCase(model)) ||
            (vendor("Samsung", brand, manufacturer) && ("gta8".equalsIgnoreCase(device) ||
                "gta8wifi".equalsIgnoreCase(device) || model.startsWith("SM-A536"))) ||
            (sdk >= 31 && "Spreadtrum".equalsIgnoreCase(soc)) || hardware.regionMatches(true, 0, "ums", 0, 3) ||
            (vendor("Itel", brand, manufacturer) && hardware.regionMatches(true, 0, "sp", 0, 2))) return true;

        // Video DeviceQuirks uses BRAND specifically. The Huawei quality workarounds
        // are covered above. Vivo Y91i and Samsung A06 do not opt into processing.
        return ("motorola".equalsIgnoreCase(brand) && ("moto e5 play".equalsIgnoreCase(model) ||
                "motorola edge 20 fusion".equalsIgnoreCase(model))) ||
            ("samsung".equalsIgnoreCase(brand) && ("sm-t580".equalsIgnoreCase(model) ||
                product.regionMatches(true, 0, "zeroflte", 0, 8))) ||
            "sm-n9208".equalsIgnoreCase(model) ||
            ("oppo".equalsIgnoreCase(brand) && "pht110".equalsIgnoreCase(model));
    }

    private static boolean vendor(String name, String brand, String manufacturer) {
        return name.equalsIgnoreCase(brand) || name.equalsIgnoreCase(manufacturer);
    }
}
