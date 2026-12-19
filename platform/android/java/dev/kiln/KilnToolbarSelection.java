package dev.kiln;

import android.os.Build;
import android.os.LocaleList;
import android.view.ActionMode;

import java.lang.reflect.Method;

/**
 * The selected text a floating toolbar is for, which the platform classifies itself on API 37.2
 * (ActionMode.setTextSelection and clearTextSelection, reflected: newer than the SDK this builds with).
 */
final class KilnToolbarSelection {
    private static final int CINNAMON_BUN_2 = 3_700_002;   // Build.VERSION_CODES_FULL.CINNAMON_BUN_2
    private static final Method SET, CLEAR;

    static {
        Method set = null, clear = null;
        if (Build.VERSION.SDK_INT >= 37 && Build.VERSION.SDK_INT_FULL >= CINNAMON_BUN_2) {
            try {
                set = ActionMode.class.getMethod("setTextSelection", CharSequence.class, int.class, int.class, LocaleList.class);
                clear = ActionMode.class.getMethod("clearTextSelection");
            } catch (NoSuchMethodException e) {
                set = null;
            }
        }
        SET = set;
        CLEAR = clear;
    }

    private final String text;
    private final int start, end;
    private final LocaleList locales;

    KilnToolbarSelection(String text, int start, int end, String[] locales) {
        this.text = text;
        this.start = start;
        this.end = end;
        this.locales = LocaleList.forLanguageTags(String.join(",", locales));
    }

    static boolean supported() { return SET != null; }

    void applyTo(ActionMode mode) { invoke(SET, mode, text, start, end, locales); }

    static void clear(ActionMode mode) { invoke(CLEAR, mode); }

    private static void invoke(Method method, ActionMode mode, Object... args) {
        if (method == null) return;
        try {
            method.invoke(mode, args);
        } catch (ReflectiveOperationException e) {
            throw new IllegalStateException(e);
        }
    }
}
