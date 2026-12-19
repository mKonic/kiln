package dev.kiln;

/** The pinned CameraX CaptureIntentPreviewQuirk requests, not the surface-processing fallbacks. */
final class KilnCameraRecordingIntentQuirk {
    private KilnCameraRecordingIntentQuirk() { }

    static boolean matches(String model, String device, String brand, String manufacturer, boolean front) {
        if (vendor("Samsung", brand, manufacturer)) {
            if ("m55xq".equalsIgnoreCase(device)) return true;
            for (String affected : new String[]{"sm-j320f", "sm-j510fn", "sm-j700f", "sm-j111f"})
                if (affected.equalsIgnoreCase(model)) return true;
        }
        return sharedProcessingModels(model, device, brand, manufacturer) ||
            ("a37f".equalsIgnoreCase(model) && vendor("Oppo", brand, manufacturer)) ||
            (front && "Pixel 8".equalsIgnoreCase(model));
    }

    static boolean sharedProcessingModels(String model, String device, String brand, String manufacturer) {
        if (vendor("Huawei", brand, manufacturer)) return true;
        if ((vendor("Tecno", brand, manufacturer) || vendor("Tecno-mobile", brand, manufacturer)) &&
            ("tecno mobile bf6".equalsIgnoreCase(model) || "tecno bf6".equalsIgnoreCase(model) || "tecno-bf6".equalsIgnoreCase(device)))
            return true;
        return ("studio x10".equalsIgnoreCase(model) && vendor("Blu", brand, manufacturer)) ||
            ("itel w6004".equalsIgnoreCase(model) && vendor("Itel", brand, manufacturer)) ||
            ("vivo 1805".equalsIgnoreCase(model) && vendor("Vivo", brand, manufacturer)) ||
            ("twist 2 pro".equalsIgnoreCase(model) && vendor("Positivo", brand, manufacturer));
    }

    private static boolean vendor(String name, String brand, String manufacturer) {
        return name.equalsIgnoreCase(brand) || name.equalsIgnoreCase(manufacturer);
    }
}
