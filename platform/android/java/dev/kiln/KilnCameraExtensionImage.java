package dev.kiln;

import android.graphics.ImageFormat;
import android.graphics.Rect;
import android.graphics.YuvImage;
import android.media.Image;

import java.io.ByteArrayOutputStream;
import java.nio.ByteBuffer;

/** An owned Camera2 image, independent of the lifetime of its ImageReader. */
final class KilnCameraExtensionImage {
    final long timestamp;
    final int width, height;
    final byte[][] planes;
    final int[] strides;

    KilnCameraExtensionImage(long timestamp, int width, int height, byte[][] planes, int[] strides) {
        this.timestamp = timestamp;
        this.width = width;
        this.height = height;
        this.planes = planes;
        this.strides = strides;
    }

    static KilnCameraExtensionImage copy(Image image) {
        boolean yuv = image.getFormat() == ImageFormat.YUV_420_888;
        Image.Plane[] input = image.getPlanes();
        if (input.length != (yuv ? 3 : 1)) return null;
        byte[][] bytes = new byte[input.length][];
        int[] strides = yuv ? new int[6] : null;
        for (int i = 0; i < input.length; i++) {
            ByteBuffer buffer = input[i].getBuffer();
            bytes[i] = new byte[buffer.remaining()];
            buffer.get(bytes[i]);
            if (yuv) {
                strides[i * 2] = input[i].getRowStride();
                strides[i * 2 + 1] = input[i].getPixelStride();
            }
        }
        return new KilnCameraExtensionImage(image.getTimestamp(), image.getWidth(), image.getHeight(), bytes, strides);
    }

    boolean isYuv() { return strides != null; }

    byte[] encodeJpeg(int quality, int rotation) {
        if (!isYuv()) return planes[0]; // Preserve JPEG/R, including the gain map.
        final int w = width & ~1, h = height & ~1; // NV21's chroma-aligned crop.
        byte[] nv21 = packNv21(w, h);
        if (nv21 == null) return null;
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        YuvImage yuv = new YuvImage(nv21, ImageFormat.NV21, w, h, null);
        if (!yuv.compressToJpeg(new Rect(0, 0, w, h), Math.max(1, Math.min(100, quality)), out)) return null;
        return withOrientation(out.toByteArray(), rotation);
    }

    private boolean validPlane(int plane, int cols, int rows) {
        int row = strides[plane * 2], pixel = strides[plane * 2 + 1];
        return row > 0 && pixel > 0 && (long) (rows - 1) * row + (long) (cols - 1) * pixel < planes[plane].length;
    }

    byte[] packNv21(int w, int h) {
        if (w <= 0 || h <= 0 || w > width || h > height || (w & 1) != 0 || (h & 1) != 0 ||
            planes.length != 3 || strides == null || strides.length != 6 ||
            !validPlane(0, w, h) || !validPlane(1, w / 2, h / 2) || !validPlane(2, w / 2, h / 2)) return null;
        long pixels = (long) w * h;
        long count = pixels + pixels / 2;
        if (count > Integer.MAX_VALUE) return null;
        byte[] out = new byte[(int) count];
        for (int y = 0; y < h; y++) {
            if (strides[1] == 1) System.arraycopy(planes[0], y * strides[0], out, y * w, w);
            else for (int x = 0; x < w; x++) out[y * w + x] = planes[0][y * strides[0] + x * strides[1]];
        }
        int offset = (int) pixels;
        for (int y = 0; y < h / 2; y++) for (int x = 0; x < w / 2; x++) {
            out[offset++] = planes[2][y * strides[4] + x * strides[5]];
            out[offset++] = planes[1][y * strides[2] + x * strides[3]];
        }
        return out;
    }

    private static byte[] withOrientation(byte[] jpeg, int rotation) {
        if (jpeg.length < 2 || jpeg[0] != (byte) 0xff || jpeg[1] != (byte) 0xd8) return null;
        final int tag;
        switch (rotation) {
            case 90: tag = 6; break;
            case 180: tag = 3; break;
            case 270: tag = 8; break;
            default: tag = 1;
        }
        // YuvImage's JPEG has no EXIF. Insert a little-endian TIFF IFD with the orientation tag.
        byte[] app1 = { (byte) 0xff, (byte) 0xe1, 0, 34, 'E', 'x', 'i', 'f', 0, 0,
            'I', 'I', 42, 0, 8, 0, 0, 0, 1, 0, 0x12, 1, 3, 0, 1, 0, 0, 0, (byte) tag, 0, 0, 0, 0, 0, 0, 0 };
        byte[] result = new byte[jpeg.length + app1.length];
        System.arraycopy(jpeg, 0, result, 0, 2);
        System.arraycopy(app1, 0, result, 2, app1.length);
        System.arraycopy(jpeg, 2, result, 2 + app1.length, jpeg.length - 2);
        return result;
    }
}
