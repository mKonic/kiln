package dev.kiln;

import android.content.Context;
import java.util.ArrayList;

/**
 * The application's context, for the parts of kiln that work without an activity. Set before the
 * native library loads, so a part finds it whenever it is first used; nothing here names the
 * parts, so that an app has only those it uses.
 */
final class KilnApp {
    private static volatile Context sContext;
    private static final ArrayList<Runnable> sWaiting = new ArrayList<>();

    private KilnApp() {}

    static void attach(Context context) {
        if (sContext != null) return;
        Context app = context.getApplicationContext();
        ArrayList<Runnable> waiting;
        synchronized (sWaiting) {
            sContext = app != null ? app : context;   // null while a ContentProvider is made
            waiting = new ArrayList<>(sWaiting);
            sWaiting.clear();
        }
        for (Runnable r : waiting) r.run();
    }

    /** Runs start once there is a context: at once, unless Kotlin loaded the library before that. */
    static void whenAttached(Runnable start) {
        synchronized (sWaiting) {
            if (sContext == null) {
                sWaiting.add(start);
                return;
            }
        }
        start.run();
    }

    static Context context() { return sContext; }
}
