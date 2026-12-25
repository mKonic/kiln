package dev.kiln;

import android.graphics.ImageFormat;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.CaptureResult;
import android.hardware.camera2.TotalCaptureResult;
import android.media.Image;
import android.media.ImageReader;
import android.media.ImageWriter;
import android.os.Build;
import android.os.Handler;
import android.util.Size;
import android.view.Surface;

import java.util.Arrays;
import java.util.Locale;
import java.util.TreeMap;

/** One Camera2 reprocessing session's PRIVATE images, matched only to their exact results. */
final class KilnCameraZsl implements AutoCloseable {
    private static final int COUNT = 3;
    private final ImageReader reader;
    final Size size;
    private final TreeMap<Long, Image> images = new TreeMap<>();
    private final TreeMap<Long, TotalCaptureResult> results = new TreeMap<>();
    private final TreeMap<Long, Frame> ready = new TreeMap<>();
    private ImageWriter writer;
    private boolean buffering;

    private static final class Frame {
        final Image image;
        final TotalCaptureResult result;
        Frame(Image image, TotalCaptureResult result) { this.image = image; this.result = result; }
    }
    static final class Reprocess {
        final CaptureRequest request;
        final long timestamp;
        final int flashState;
        Reprocess(CaptureRequest request, long timestamp, int flashState) {
            this.request = request; this.timestamp = timestamp; this.flashState = flashState;
        }
    }

    KilnCameraZsl(Size size, Handler main) {
        this.size = size;
        reader = ImageReader.newInstance(size.getWidth(), size.getHeight(), ImageFormat.PRIVATE, COUNT * 3);
        reader.setOnImageAvailableListener(this::imageAvailable, main);
    }

    static boolean supported(String id) {
        var context = KilnApp.context();
        var manager = context == null ? null : context.getSystemService(CameraManager.class);
        if (manager == null) return false;
        try { return inputSize(manager.getCameraCharacteristics(id)) != null; }
        catch (CameraAccessException | RuntimeException ignored) { return false; }
    }

    static Size inputSize(CameraCharacteristics info) {
        if (disabled(Build.BRAND, Build.MANUFACTURER, Build.MODEL, Build.DEVICE)) return null;
        try {
            int[] caps = info.get(CameraCharacteristics.REQUEST_AVAILABLE_CAPABILITIES);
            if (caps == null || Arrays.stream(caps).noneMatch(x -> x == CameraCharacteristics.REQUEST_AVAILABLE_CAPABILITIES_PRIVATE_REPROCESSING)) return null;
            var map = info.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            if (map == null || !contains(map.getValidOutputFormatsForInput(ImageFormat.PRIVATE), ImageFormat.JPEG)) return null;
            var in = map.getInputSizes(ImageFormat.PRIVATE);
            var out = map.getOutputSizes(ImageFormat.PRIVATE);
            if (in == null || out == null) return null;
            Size largest = null;
            for (var size : in) if (Arrays.asList(out).contains(size) && (largest == null || area(size) > area(largest))) largest = size;
            return largest;
        } catch (RuntimeException unavailable) { return null; }
    }

    private static long area(Size s) { return (long)s.getWidth() * s.getHeight(); }
    private static boolean contains(int[] values, int value) { return values != null && Arrays.stream(values).anyMatch(x -> x == value); }
    private static boolean vendor(String brand, String manufacturer, String name) {
        return name.equalsIgnoreCase(brand) || name.equalsIgnoreCase(manufacturer);
    }
    private static boolean modelStartsWith(String model, String... prefixes) {
        final String normalized = model.toUpperCase(Locale.ROOT);
        return Arrays.stream(prefixes).anyMatch(normalized::startsWith);
    }
    static boolean disabled(String brand, String manufacturer, String model, String device) {
        if (vendor(brand, manufacturer, "Samsung"))
            return modelStartsWith(model, "SM-F936", "SM-F971", "SM-S901U", "SM-S908U", "SM-S908U1", "SM-F721", "SM-F731", "SM-S928U1", "SM-G920", "SM-A057");
        if (vendor(brand, manufacturer, "Xiaomi") || vendor(brand, manufacturer, "Redmi") || vendor(brand, manufacturer, "Poco"))
            return modelStartsWith(model, "MI 8", "2201117", "23028RA60", "23129RA5F") || "tapas".equalsIgnoreCase(device) || "topaz".equalsIgnoreCase(device);
        if (vendor(brand, manufacturer, "Motorola")) return modelStartsWith(model, "MOTOROLA RAZR PLUS 2024");
        if (vendor(brand, manufacturer, "OnePlus")) return modelStartsWith(model, "CPH2583");
        return vendor(brand, manufacturer, "Honor") && modelStartsWith(model, "REA-NX9");
    }

    Surface surface() { return reader.getSurface(); }

    boolean connect(CameraCaptureSession session) {
        try {
            if (!session.isReprocessable() || session.getInputSurface() == null) return false;
            writer = ImageWriter.newInstance(session.getInputSurface(), 1);
            return true;
        } catch (RuntimeException refused) { return false; }
    }

    void setBuffering(boolean enabled) {
        enabled &= writer != null;
        if (buffering && !enabled) clear();
        buffering = enabled;
    }

    private void imageAvailable(ImageReader source) {
        try {
            var image = source.acquireLatestImage();
            if (image == null) return;
            final long timestamp = image.getTimestamp();
            if (!buffering || timestamp <= 0) { image.close(); return; }
            var old = images.put(timestamp, image);
            if (old != null) old.close();
            pair(timestamp);
            while (images.size() > COUNT) images.pollFirstEntry().getValue().close();
        } catch (IllegalStateException ignored) { }
    }

    void result(TotalCaptureResult result) {
        if (!buffering) return;
        Long timestamp = result.get(CaptureResult.SENSOR_TIMESTAMP);
        if (timestamp == null || timestamp <= 0) return;
        results.put(timestamp, result);
        pair(timestamp);
        while (results.size() > COUNT) results.pollFirstEntry();
    }

    private void pair(long timestamp) {
        if (!images.containsKey(timestamp) || !results.containsKey(timestamp)) return;
        var image = images.remove(timestamp);
        var result = results.remove(timestamp);
        var af = result.get(CaptureResult.CONTROL_AF_STATE);
        var ae = result.get(CaptureResult.CONTROL_AE_STATE);
        var awb = result.get(CaptureResult.CONTROL_AWB_STATE);
        if (af != null && (af == CaptureResult.CONTROL_AF_STATE_FOCUSED_LOCKED || af == CaptureResult.CONTROL_AF_STATE_PASSIVE_FOCUSED) &&
            ae != null && ae == CaptureResult.CONTROL_AE_STATE_CONVERGED && awb != null && awb == CaptureResult.CONTROL_AWB_STATE_CONVERGED) {
            var old = ready.put(timestamp, new Frame(image, result));
            if (old != null) old.image.close();
            while (ready.size() > COUNT) ready.pollFirstEntry().getValue().image.close();
        } else image.close();
    }

    Reprocess request(CameraDevice camera, Surface output, int quality, int orientation) {
        if (!buffering || ready.isEmpty()) return null;
        var entry = ready.pollLastEntry();
        var frame = entry.getValue();
        try (var image = frame.image) {
            var builder = camera.createReprocessCaptureRequest(frame.result);
            builder.addTarget(output);
            builder.set(CaptureRequest.JPEG_QUALITY, (byte)quality);
            builder.set(CaptureRequest.JPEG_ORIENTATION, orientation);
            var result = new Reprocess(builder.build(), entry.getKey(), KilnCameraMetadata.flashState(frame.result));
            writer.queueInputImage(image);
            return result;
        } catch (CameraAccessException | RuntimeException refused) {
            abandonWriter();
            return null; // No reprocess request was submitted; use the ordinary still path.
        }
    }

    void abandonWriter() {
        setBuffering(false);
        if (writer != null) writer.close();
        writer = null;
    }

    private void clear() {
        for (var image : images.values()) image.close();
        for (var frame : ready.values()) frame.image.close();
        images.clear(); ready.clear(); results.clear();
    }

    @Override public void close() {
        abandonWriter();
        reader.close();
    }
}
