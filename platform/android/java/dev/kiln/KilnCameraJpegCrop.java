package dev.kiln;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.BitmapRegionDecoder;
import android.graphics.Rect;
import android.os.Build;

import java.io.ByteArrayOutputStream;
import java.io.IOException;

final class KilnCameraJpegCrop {
    private KilnCameraJpegCrop() { }

    @SuppressWarnings("deprecation")
    static byte[] cropUltraHdr(byte[] encoded, int left, int top, int right, int bottom, int quality) throws IOException {
        if (Build.VERSION.SDK_INT < 34) throw new IOException("Ultra HDR JPEG cropping needs Android 14.");
        BitmapRegionDecoder decoder = BitmapRegionDecoder.newInstance(encoded, 0, encoded.length, false);
        if (decoder == null) throw new IOException("The viewport could not decode the Ultra HDR JPEG.");
        try {
            Bitmap cropped = decoder.decodeRegion(new Rect(left, top, right, bottom), new BitmapFactory.Options());
            if (cropped == null) throw new IOException("The viewport could not crop the Ultra HDR JPEG.");
            try {
                if (!cropped.hasGainmap()) throw new IOException("The cropped bitmap has no HDR gain map.");
                ByteArrayOutputStream output = new ByteArrayOutputStream();
                if (!cropped.compress(Bitmap.CompressFormat.JPEG, quality, output))
                    throw new IOException("The viewport could not encode the Ultra HDR JPEG.");
                return output.toByteArray();
            } finally {
                cropped.recycle();
            }
        } finally {
            decoder.recycle();
        }
    }
}
