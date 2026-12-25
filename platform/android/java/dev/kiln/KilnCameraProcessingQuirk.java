package dev.kiln;

import android.os.Build;
import android.util.Size;

/** CameraX camera2 and video quirks requiring a buffer copy, not just a different intent. */
final class KilnCameraProcessingQuirk {
    private KilnCameraProcessingQuirk() { }

    /** HdrRepeatingRequestFailureQuirk: an HDR encoder beside a repeating stream of another shape
     *  fails on Samsung's cameras. `others` are the preview's and the analysis's sizes. */
    static boolean hdrNeedsCopy(long profile, Size video, Size... others) {
        if (!samsungHdr10(profile)) return false;
        for (Size other : others) if (other != null && !sameShape(other, video)) return true;
        return false;
    }

    static boolean samsungHdr10(long profile) {
        // Camera2 HLG10, HDR10, HDR10+ and the four 10-bit Dolby Vision profiles.
        return profile >= 0x2 && profile <= 0x80 && vendor("Samsung", Build.BRAND, Build.MANUFACTURER);
    }

    private static boolean sameShape(Size a, Size b) { return matches(a, b) || matches(b, a); }

    // AspectRatioUtil.hasMatchingAspectRatio: from VGA up, a side rounded to 16 pixels still matches.
    private static boolean matches(Size size, Size ratio) {
        final long w = size.getWidth(), h = size.getHeight(), rw = ratio.getWidth(), rh = ratio.getHeight();
        if (w <= 0 || h <= 0 || rw <= 0 || rh <= 0) return false;
        if (w * rh == h * rw) return true;
        if (w * h < 640 * 480) return false;
        final boolean wide = w % 16 == 0, high = h % 16 == 0;
        if (wide && high) return near(Math.max(0, h - 16), w, rw, rh) || near(Math.max(0, w - 16), h, rh, rw);
        return wide && near(h, w, rw, rh) || high && near(w, h, rh, rw);
    }
    private static boolean near(long other, long rounded, long rw, long rh) {
        final double exact = other * rw / (double) rh;
        return exact > Math.max(0, rounded - 16) && exact < rounded + 16;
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
                "gta8wifi".equalsIgnoreCase(device) || "a53x".equalsIgnoreCase(device) ||
                model.regionMatches(true, 0, "SM-A536", 0, 7) || either("SC-53C", model, device) || either("SCG15", model, device))) ||
            // Not a preview intent quirk like the shared models: these two only fail with the video bound.
            (vendor("Realme", brand, manufacturer) && ("RMX3231".equalsIgnoreCase(model) || "RMX3263".equalsIgnoreCase(model))) ||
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

    private static boolean either(String name, String model, String device) {
        return name.equalsIgnoreCase(model) || name.equalsIgnoreCase(device);
    }

    private static boolean vendor(String name, String brand, String manufacturer) {
        return name.equalsIgnoreCase(brand) || name.equalsIgnoreCase(manufacturer);
    }
}
