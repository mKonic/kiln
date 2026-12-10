package dev.kiln;

import android.content.ComponentName;
import android.content.Context;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.drawable.BitmapDrawable;
import android.graphics.drawable.Drawable;

import java.io.ByteArrayOutputStream;

/**
 * ui::GetApplicationLabel / GetApplicationIcon / GetActivityIcon on PackageManager (ShareCompat
 * IntentReader's calling app). Icons come back as PNG bytes; null when the package is unknown or
 * not visible to the app (Android 11's package visibility).
 */
final class KilnPackages {
    private KilnPackages() {}

    static String label(String packageName) {
        Context c = KilnContent.context();
        if (c == null) return null;
        try {
            PackageManager pm = c.getPackageManager();
            return pm.getApplicationLabel(pm.getApplicationInfo(packageName, 0)).toString();
        } catch (PackageManager.NameNotFoundException e) {
            return null;
        }
    }

    static byte[] appIcon(String packageName) {
        Context c = KilnContent.context();
        if (c == null) return null;
        try {
            return png(c.getPackageManager().getApplicationIcon(packageName));
        } catch (PackageManager.NameNotFoundException e) {
            return null;
        }
    }

    /** component: "package/class" (ComponentName.flattenToString). */
    static byte[] activityIcon(String component) {
        Context c = KilnContent.context();
        ComponentName name = ComponentName.unflattenFromString(component);
        if (c == null || name == null) return null;
        try {
            return png(c.getPackageManager().getActivityIcon(name));
        } catch (PackageManager.NameNotFoundException e) {
            return null;
        }
    }

    private static byte[] png(Drawable d) {
        Bitmap bm;
        if (d instanceof BitmapDrawable && ((BitmapDrawable) d).getBitmap() != null) {
            bm = ((BitmapDrawable) d).getBitmap();
        } else {
            int w = Math.max(1, d.getIntrinsicWidth()), h = Math.max(1, d.getIntrinsicHeight());
            bm = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
            d.setBounds(0, 0, w, h);
            d.draw(new Canvas(bm));
        }
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        bm.compress(Bitmap.CompressFormat.PNG, 100, out);
        return out.toByteArray();
    }
}
