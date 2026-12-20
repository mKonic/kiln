package dev.kiln;

import android.annotation.TargetApi;
import android.graphics.Rect;
import android.hardware.camera2.CameraExtensionCharacteristics;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.CaptureResult;
import android.hardware.camera2.params.MeteringRectangle;
import android.os.Build;
import android.util.Range;

import java.util.Set;

/** A snapshot of the native camera control request, filtered by the selected vendor's keys. */
final class KilnCameraExtensionRequest {
    static final int ZOOM_RATIO = 1, CROP_REGION = 1 << 1, AUTOFOCUS = 1 << 2,
        AF_REGIONS = 1 << 3, AE_REGIONS = 1 << 4, AWB_REGIONS = 1 << 5,
        FLASH = 1 << 6, TORCH = 1 << 7, EXPOSURE = 1 << 8, AE_LOCK = 1 << 9, AWB_LOCK = 1 << 10;

    final long revision;
    private final float zoomRatio;
    private final int[] values;

    KilnCameraExtensionRequest(long revision, float zoomRatio, int[] values) {
        this.revision = revision;
        this.zoomRatio = zoomRatio;
        this.values = values;
    }

    static Set<?> keys(CameraExtensionCharacteristics info, int mode) {
        if (Build.VERSION.SDK_INT < 33) return Set.of();
        try { return info.getAvailableCaptureRequestKeys(mode); }
        catch (RuntimeException e) { return Set.of(); }
    }

    static int controls(Set<?> keys) {
        int bits = 0;
        if (keys.contains(CaptureRequest.CONTROL_ZOOM_RATIO)) bits |= ZOOM_RATIO;
        if (keys.contains(CaptureRequest.SCALER_CROP_REGION)) bits |= CROP_REGION;
        if (keys.contains(CaptureRequest.CONTROL_AF_MODE) && keys.contains(CaptureRequest.CONTROL_AF_TRIGGER)) bits |= AUTOFOCUS;
        if (keys.contains(CaptureRequest.CONTROL_AF_REGIONS)) bits |= AF_REGIONS;
        if (keys.contains(CaptureRequest.CONTROL_AE_REGIONS)) bits |= AE_REGIONS;
        if (keys.contains(CaptureRequest.CONTROL_AWB_REGIONS)) bits |= AWB_REGIONS;
        if (keys.contains(CaptureRequest.CONTROL_AE_MODE) && keys.contains(CaptureRequest.CONTROL_AE_PRECAPTURE_TRIGGER)) bits |= FLASH;
        if (keys.contains(CaptureRequest.CONTROL_AE_MODE) && keys.contains(CaptureRequest.FLASH_MODE)) bits |= TORCH;
        if (keys.contains(CaptureRequest.CONTROL_AE_EXPOSURE_COMPENSATION)) bits |= EXPOSURE;
        if (keys.contains(CaptureRequest.CONTROL_AE_LOCK)) bits |= AE_LOCK;
        if (keys.contains(CaptureRequest.CONTROL_AWB_LOCK)) bits |= AWB_LOCK;
        return bits;
    }

    private static <T> void set(CaptureRequest.Builder request, Set<?> keys, CaptureRequest.Key<T> key, T value) {
        if (keys.contains(key)) request.set(key, value);
    }

    int torchStrength() { return values[values.length - 2]; }
    int stabilization() { return values[values.length - 1]; }
    void setStabilization(CaptureRequest.Builder request) {
        if (stabilization() >= 0) request.set(CaptureRequest.CONTROL_VIDEO_STABILIZATION_MODE, stabilization());
    }
    int aeMode() { return values[2]; }
    boolean allowsZeroShutterLag() { return (values[0] & 16) != 0; }
    Range<Integer> targetFrameRate() {
        final int minimum = values[values.length - 4], maximum = values[values.length - 3];
        return minimum > 0 ? new Range<>(minimum, maximum) : null;
    }

    static int boostState(CaptureResult result) {
        return Build.VERSION.SDK_INT >= 35 ? Api35.boostState(result) : -1;
    }

    void applyOrdinary(CaptureRequest.Builder request, Set<?> keys, int trigger) {
        apply(request, keys, trigger);
        if (Build.VERSION.SDK_INT >= 35) Api35.setTorchStrength(request, torchStrength());
        setStabilization(request);
    }

    @TargetApi(35)
    private static final class Api35 {
        static int boostState(CaptureResult result) {
            var state = result.get(CaptureResult.CONTROL_LOW_LIGHT_BOOST_STATE);
            return state == null ? -1 : state;
        }
        static void setTorchStrength(CaptureRequest.Builder request, int level) {
            // CameraX uses the declared maximum. Some HALs publish the levels and accept this
            // public key but omit it from availableCaptureRequestKeys (including the stock AVD).
            if (level > 0 || request.get(CaptureRequest.FLASH_STRENGTH_LEVEL) != null)
                request.set(CaptureRequest.FLASH_STRENGTH_LEVEL, level > 0 ? level : null);
        }
    }

    void apply(CaptureRequest.Builder request, Set<?> keys, int trigger) {
        // Packet: flags, AF mode, AE mode, EV, crop LTRB, regions, FPS min/max, torch strength, stabilization.
        final int flags = values[0];
        if ((flags & 8) != 0)
            set(request, keys, CaptureRequest.SCALER_CROP_REGION, new Rect(values[4], values[5], values[6], values[7]));
        else set(request, keys, CaptureRequest.CONTROL_ZOOM_RATIO, zoomRatio);
        set(request, keys, CaptureRequest.CONTROL_AF_MODE, values[1]);
        set(request, keys, CaptureRequest.CONTROL_AE_MODE, values[2]);
        set(request, keys, CaptureRequest.CONTROL_AE_EXPOSURE_COMPENSATION, values[3]);
        set(request, keys, CaptureRequest.CONTROL_AE_LOCK, (flags & 2) != 0);
        set(request, keys, CaptureRequest.CONTROL_AWB_LOCK, (flags & 4) != 0);
        set(request, keys, CaptureRequest.FLASH_MODE, (flags & 1) != 0 ? CaptureRequest.FLASH_MODE_TORCH : CaptureRequest.FLASH_MODE_OFF);
        int offset = regions(request, keys, CaptureRequest.CONTROL_AF_REGIONS, 8);
        offset = regions(request, keys, CaptureRequest.CONTROL_AE_REGIONS, offset);
        regions(request, keys, CaptureRequest.CONTROL_AWB_REGIONS, offset);
        switch (trigger) {
            case 0: set(request, keys, CaptureRequest.CONTROL_AF_TRIGGER, CaptureRequest.CONTROL_AF_TRIGGER_START); break;
            case 1: set(request, keys, CaptureRequest.CONTROL_AF_TRIGGER, CaptureRequest.CONTROL_AF_TRIGGER_CANCEL); break;
            case 2: set(request, keys, CaptureRequest.CONTROL_AE_PRECAPTURE_TRIGGER, CaptureRequest.CONTROL_AE_PRECAPTURE_TRIGGER_START); break;
            case 3: set(request, keys, CaptureRequest.CONTROL_AE_PRECAPTURE_TRIGGER, CaptureRequest.CONTROL_AE_PRECAPTURE_TRIGGER_CANCEL); break;
            default: break; // Use the template's idle triggers on repeating and still requests.
        }
    }

    private int regions(CaptureRequest.Builder request, Set<?> keys, CaptureRequest.Key<MeteringRectangle[]> key, int offset) {
        int count = values[offset++];
        if (count <= 0 || !keys.contains(key)) return offset + Math.max(0, count) * 5;
        var rectangles = new MeteringRectangle[count];
        for (int i = 0; i < count; i++, offset += 5) {
            Rect region = new Rect(values[offset], values[offset + 1], values[offset + 2], values[offset + 3]);
            rectangles[i] = new MeteringRectangle(region, values[offset + 4]);
        }
        request.set(key, rectangles);
        return offset;
    }
}
