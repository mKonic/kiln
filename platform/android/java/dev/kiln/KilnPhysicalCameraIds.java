package dev.kiln;

import android.content.Context;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraManager;
import android.os.Build;

import java.util.ArrayList;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/** CameraX excludes physical outputs on these model/ID pairs because their HAL omits results. */
final class KilnPhysicalCameraIds {
    private KilnPhysicalCameraIds() {}

    private static final Set<String> IDS_25 = Set.of("2", "5"), IDS_256 = Set.of("2", "5", "6"), IDS_2567 = Set.of("2", "5", "6", "7");
    private static final Map<String, Set<String>> SAMSUNG = Map.ofEntries(
        Map.entry("SM-S938", IDS_2567), Map.entry("SM-S931", IDS_256), Map.entry("SM-S936", IDS_256),
        Map.entry("SM-F968", IDS_2567), Map.entry("SM-F966", IDS_256), Map.entry("SM-F956", IDS_256),
        Map.entry("SM-F946", IDS_256), Map.entry("SM-F766", IDS_25), Map.entry("SM-F741", IDS_25),
        Map.entry("SM-F731", IDS_25), Map.entry("SM-S928", IDS_2567), Map.entry("SM-S926", IDS_256),
        Map.entry("SM-S921", IDS_256));
    private static final Map<String, Set<String>> OPPO = Map.of("CPH2437", Set.of("2"), "PHT110", Set.of("2", "3"));
    private static final Map<String, Set<String>> XIAOMI = Map.of("24129PN74", Set.of("2", "3", "4"), "25010PN30", Set.of("2", "3", "4", "5"));
    private static final Map<String, Set<String>> SONY = Map.of("SO-41", Set.of("0", "2", "4"), "SO-52", Set.of("0", "2", "3"),
        "XQ-DQ72", Set.of("2", "3", "4"), "XQ-DC54", Set.of("2", "3", "4"));

    private static String normalized(String value) { return value.trim().toUpperCase(Locale.US); }
    private static boolean identifies(String brand, String manufacturer, String needle) {
        return brand.contains(needle) || manufacturer.contains(needle);
    }

    static Set<String> excluded(String brand, String manufacturer, String model) {
        brand = normalized(brand);
        manufacturer = normalized(manufacturer);
        model = normalized(model);
        Map<String, Set<String>> models;
        if (identifies(brand, manufacturer, "SAMSUNG")) models = SAMSUNG;
        else if (identifies(brand, manufacturer, "OPPO") || identifies(brand, manufacturer, "ONEPLUS")) models = OPPO;
        else if (identifies(brand, manufacturer, "XIAOMI")) models = XIAOMI;
        else if (identifies(brand, manufacturer, "SONY")) models = SONY;
        else return Set.of();
        String best = "";
        for (String prefix : models.keySet()) if (prefix.length() > best.length() && model.startsWith(prefix)) best = prefix;
        return models.getOrDefault(best, Set.of());
    }

    // A hidden physical ID may not be in getCameraIdList(), but its static metadata is queryable.
    static Object[][] query(String logicalId) {
        Context context = KilnContent.context();
        CameraManager manager = context == null ? null : context.getSystemService(CameraManager.class);
        if (manager == null) return null;
        var excluded = excluded(Build.BRAND, Build.MANUFACTURER, Build.MODEL);
        var result = new ArrayList<Object[]>();
        try {
            for (String id : manager.getCameraCharacteristics(logicalId).getPhysicalCameraIds()) {
                if (excluded.contains(id)) continue;
                try {
                    var sensor = manager.getCameraCharacteristics(id);
                    int[] capabilities = sensor.get(CameraCharacteristics.REQUEST_AVAILABLE_CAPABILITIES);
                    if (capabilities == null) continue;
                    for (int capability : capabilities) {
                        if (capability == CameraCharacteristics.REQUEST_AVAILABLE_CAPABILITIES_BACKWARD_COMPATIBLE) {
                            result.add(new Object[] { id, sensor });
                            break;
                        }
                    }
                } catch (CameraAccessException | RuntimeException ignored) {} // A sensor can be unavailable independently.
            }
        } catch (CameraAccessException | RuntimeException e) { return null; }
        return result.toArray(new Object[0][]);
    }
}
