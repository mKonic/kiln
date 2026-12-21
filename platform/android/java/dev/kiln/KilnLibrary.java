package dev.kiln;

import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import java.io.File;

/** Loads the app's native library. */
final class KilnLibrary {
    private KilnLibrary() {}

    /**
     * The library called name: the APK's, or in a debuggable app a newer one that `kiln run` left
     * in the app's cache, which spares installing the APK again when only code changed.
     */
    static void load(Context context, String name) {
        KilnApp.attach(context);
        if ((context.getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0) {
            File newer = new File(context.getCodeCacheDir(), "kiln/lib" + name + ".so");
            try {
                long installed = context.getPackageManager().getPackageInfo(context.getPackageName(), 0).lastUpdateTime;
                if (newer.lastModified() > installed) {
                    System.load(newer.getPath());
                    return;
                }
            } catch (PackageManager.NameNotFoundException e) {
                throw new IllegalStateException(e);   // this app
            }
        }
        System.loadLibrary(name);
    }
}
