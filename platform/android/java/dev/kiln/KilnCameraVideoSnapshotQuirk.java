package dev.kiln;

import java.util.Locale;
import java.util.Set;

/** CameraX ImageCaptureFailedForVideoSnapshotQuirk. */
final class KilnCameraVideoSnapshotQuirk {
    private static final Set<String> MODELS = Set.of(
        "itel l6006", "itel w6004", "moto g(20)", "moto e13", "moto e20", "rmx3231", "rmx3263", "rmx3511",
        "sm-a032f", "sm-a035m", "sm-f936u1", "sm-f946u1", "tecno mobile bf6", "xq-dq72");

    private KilnCameraVideoSnapshotQuirk() { }

    static boolean matches(String model, String brand, String manufacturer, String hardware, String socManufacturer) {
        final String platform = hardware.toLowerCase(Locale.ROOT);
        return MODELS.contains(model.toLowerCase(Locale.ROOT)) || "Spreadtrum".equalsIgnoreCase(socManufacturer) ||
            platform.startsWith("ums") || (platform.startsWith("sp") && vendor("Itel", brand, manufacturer)) ||
            ("FIG-LX1".equalsIgnoreCase(model) && vendor("Huawei", brand, manufacturer));
    }

    private static boolean vendor(String name, String brand, String manufacturer) {
        return name.equalsIgnoreCase(brand) || name.equalsIgnoreCase(manufacturer);
    }
}
