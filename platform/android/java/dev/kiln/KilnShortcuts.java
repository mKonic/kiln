package dev.kiln;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.Context;
import android.content.Intent;
import android.content.LocusId;
import android.content.pm.PackageManager;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.Icon;
import android.net.Uri;
import android.os.Build;
import android.os.PersistableBundle;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/**
 * ui::Shortcuts on ShortcutManager, with the application's context. A shortcut comes as Object[]
 * {id, shortLabel, longLabel, icon, rank, data, intent spec or null, String[] categories,
 * Object[] persons, "true" long-lived, locus id, disabled message, "true" always badged,
 * excluded surfaces, Object[] capability bindings (String[] {capability, parameter, values...}),
 * slice URI}; read back, a String[] of its state follows.
 */
final class KilnShortcuts {
    /** ShortcutInfoCompat's extras key for the slice URI. */
    private static final String EXTRA_SLICE_URI = "extraSliceUri";


    private KilnShortcuts() {}

    private static ShortcutManager manager() { return KilnApp.context() == null ? null : KilnApp.context().getSystemService(ShortcutManager.class); }

    /** 0 set, 1 add, 2 update, 3 push, 4 request pin. */
    static boolean publish(int op, Object[] shortcuts) {
        ShortcutManager sm = manager();
        if (sm == null) return false;
        try {
            List<ShortcutInfo> infos = infos(shortcuts);
            switch (op) {
                case 0: return sm.setDynamicShortcuts(infos);
                case 1: return sm.addDynamicShortcuts(infos);
                case 2: return sm.updateShortcuts(infos);
                case 3:
                    // ShortcutManagerCompat.pushDynamicShortcut: the push counts as a use (ranking).
                    sm.pushDynamicShortcut(infos.get(0));
                    sm.reportShortcutUsed(infos.get(0).getId());
                    return true;
                case 4: return sm.requestPinShortcut(infos.get(0), null);
                default: return false;
            }
        } catch (IllegalArgumentException | IllegalStateException e) {
            // Too many shortcuts, a rate limit, or a shortcut the system refuses.
            android.util.Log.w("kiln", "shortcuts: " + e.getMessage());
            return false;
        }
    }

    /** 0 remove, 1 remove long-lived, 2 enable, 3 disable (with the message), 4 remove all, 5 report used. */
    static void change(int op, String[] ids, String message) {
        ShortcutManager sm = manager();
        if (sm == null) return;
        try {
            List<String> list = Arrays.asList(ids);
            switch (op) {
                case 0: sm.removeDynamicShortcuts(list); break;
                case 1: sm.removeLongLivedShortcuts(list); break;
                case 2: sm.enableShortcuts(list); break;
                case 3: sm.disableShortcuts(list, message.isEmpty() ? null : message); break;
                case 4: sm.removeAllDynamicShortcuts(); break;
                case 5: sm.reportShortcutUsed(ids[0]); break;
                default: break;
            }
        } catch (IllegalArgumentException | IllegalStateException e) {
            android.util.Log.w("kiln", "shortcuts: " + e.getMessage());
        }
    }

    /** 0 max count per activity, 1 icon max width, 2 icon max height. */
    static int number(int which) {
        ShortcutManager sm = manager();
        if (sm == null) return 0;
        return which == 0 ? sm.getMaxShortcutCountPerActivity() : which == 1 ? sm.getIconMaxWidth() : sm.getIconMaxHeight();
    }

    /** 0 rate limiting active, 1 pinning supported. */
    static boolean query(int which) {
        ShortcutManager sm = manager();
        if (sm == null) return false;
        return which == 0 ? sm.isRateLimitingActive() : sm.isRequestPinShortcutSupported();
    }

    /** getShortcuts(matchFlags), each as a shortcut array with its state. */
    static Object[] get(int flags) {
        ShortcutManager sm = manager();
        if (sm == null) return new Object[0];
        List<ShortcutInfo> list = sm.getShortcuts(flags);
        Object[] out = new Object[list.size()];
        for (int i = 0; i < out.length; i++) out[i] = fromInfo(list.get(i));
        return out;
    }

    // --- building -----------------------------------------------------------------------------

    private static List<ShortcutInfo> infos(Object[] shortcuts) {
        List<ShortcutInfo> out = new ArrayList<>();
        for (Object o : shortcuts) out.add(info((Object[]) o));
        return out;
    }

    /** ShortcutInfoCompat.toShortcutInfo, with Builder.build's capability and slice extras. */
    private static ShortcutInfo info(Object[] s) {
        Context context = KilnApp.context();
        ShortcutInfo.Builder b = new ShortcutInfo.Builder(context, (String) s[0]);
        b.setShortLabel((String) s[1]);
        if (!((String) s[2]).isEmpty()) b.setLongLabel((String) s[2]);
        b.setIcon(Icon.createWithResource(context, iconId((String) s[3])));
        b.setRank(Integer.parseInt((String) s[4]));
        b.setIntent(intent(s));
        Set<String> categories = new HashSet<>(Arrays.asList((String[]) s[7]));
        PersistableBundle extras = new PersistableBundle();
        for (Object o : (Object[]) s[14]) {
            String[] binding = (String[]) o;
            categories.add(binding[0]);
            if (binding[1].isEmpty() || binding.length <= 2) continue;
            // <capability> -> [params], <capability>/<param> -> [values]
            String[] params = extras.getStringArray(binding[0]);
            List<String> names = params == null ? new ArrayList<>() : new ArrayList<>(Arrays.asList(params));
            if (!names.contains(binding[1])) names.add(binding[1]);
            extras.putStringArray(binding[0], names.toArray(new String[0]));
            extras.putStringArray(binding[0] + "/" + binding[1], Arrays.copyOfRange(binding, 2, binding.length));
        }
        if (!((String) s[15]).isEmpty()) extras.putString(EXTRA_SLICE_URI, (String) s[15]);
        if (!categories.isEmpty()) b.setCategories(categories);
        if (!extras.isEmpty()) b.setExtras(extras);
        Object[] persons = (Object[]) s[8];
        if (persons.length > 0) {
            android.app.Person[] ps = new android.app.Person[persons.length];
            for (int i = 0; i < ps.length; ++i) ps[i] = KilnNotifications.person(context, (String[]) persons[i]);
            b.setPersons(ps);
        }
        if (!((String) s[10]).isEmpty()) b.setLocusId(new LocusId((String) s[10]));
        b.setLongLived("true".equals(s[9]));
        if (!((String) s[11]).isEmpty()) b.setDisabledMessage((String) s[11]);
        int excluded = Integer.parseInt((String) s[13]);
        if (Build.VERSION.SDK_INT >= 33 && excluded != 0) b.setExcludedFromSurfaces(excluded);
        return b.build();
    }

    private static Intent intent(Object[] s) {
        if (s[6] != null) {
            Intent intent = KilnActivityResults.toIntent((Object[]) s[6]);
            if (intent.getAction() == null) intent.setAction(Intent.ACTION_VIEW);
            return intent;
        }
        // The app's launcher activity, opened at the shortcut's deep link.
        Intent intent = new Intent(Intent.ACTION_VIEW);
        if (launcher() != null) intent.setComponent(launcher());
        if (!((String) s[5]).isEmpty()) intent.setData(Uri.parse((String) s[5]));
        return intent;
    }

    private static android.content.ComponentName launcher() {
        Intent launch = KilnApp.context().getPackageManager().getLaunchIntentForPackage(KilnApp.context().getPackageName());
        return launch == null ? null : launch.getComponent();
    }

    private static int iconId(String name) {
        int id = 0;
        if (!name.isEmpty()) {
            id = KilnApp.context().getResources().getIdentifier(name, "drawable", KilnApp.context().getPackageName());
            if (id == 0) id = KilnApp.context().getResources().getIdentifier(name, "mipmap", KilnApp.context().getPackageName());
        }
        return id == 0 ? KilnApp.context().getApplicationInfo().icon : id;
    }

    // --- reading ------------------------------------------------------------------------------

    private static Object[] fromInfo(ShortcutInfo info) {
        Intent intent = info.getIntent();
        boolean plain = intent != null && Intent.ACTION_VIEW.equals(intent.getAction()) && intent.getExtras() == null
                && intent.getCategories() == null && intent.getComponent() != null && intent.getComponent().equals(launcher());
        PersistableBundle extras = info.getExtras();
        List<String> categories = new ArrayList<>();
        List<Object> bindings = new ArrayList<>();
        if (info.getCategories() != null)
            for (String c : info.getCategories()) {
                String[] params = extras == null ? null : extras.getStringArray(c);
                if (params == null) {
                    categories.add(c);
                    continue;
                }
                for (String p : params) {
                    String[] values = extras.getStringArray(c + "/" + p);
                    String[] binding = new String[2 + (values == null ? 0 : values.length)];
                    binding[0] = c;
                    binding[1] = p;
                    if (values != null) System.arraycopy(values, 0, binding, 2, values.length);
                    bindings.add(binding);
                }
            }
        String slice = extras == null ? null : extras.getString(EXTRA_SLICE_URI);
        CharSequence longLabel = info.getLongLabel(), disabled = info.getDisabledMessage();
        return new Object[] {
            info.getId(), String.valueOf(info.getShortLabel()), longLabel == null ? "" : longLabel.toString(), "",
            Integer.toString(info.getRank()),
            plain && intent.getData() != null ? intent.getData().toString() : "",
            plain || intent == null ? null : KilnActivityResults.fromIntent(intent),
            categories.toArray(new String[0]), new Object[0], "false",
            info.getLocusId() == null ? "" : info.getLocusId().getId(),
            disabled == null ? "" : disabled.toString(), "false",
            Integer.toString(Build.VERSION.SDK_INT >= 33 ? info.getExcludedFromSurfaces() : 0),
            bindings.toArray(), slice == null ? "" : slice,
            new String[] {
                Boolean.toString(info.isEnabled()), Integer.toString(info.getDisabledReason()), Boolean.toString(info.isDynamic()),
                Boolean.toString(info.isPinned()), Boolean.toString(info.isCached()), Boolean.toString(info.isDeclaredInManifest()),
                Boolean.toString(info.isImmutable()), Long.toString(info.getLastChangedTimestamp()),
            },
        };
    }

    // --- ACTION_CREATE_SHORTCUT ---------------------------------------------------------------

    /**
     * ShortcutManagerCompat.createShortcutResultIntent: the system's intent, with
     * ShortcutInfoCompat.addToIntent's legacy extras (the intent, name and icon, badged with the
     * app's icon when alwaysBadged). Sets it as the activity's result and finishes it.
     */
    static boolean finishWithResult(Activity activity, Object[] s) {
        ShortcutManager sm = manager();
        if (sm == null || activity == null) return false;
        try {
            ShortcutInfo info = info(s);
            Intent result = sm.createShortcutResultIntent(info);
            if (result == null) result = new Intent();
            result.putExtra(Intent.EXTRA_SHORTCUT_INTENT, info.getIntent()).putExtra(Intent.EXTRA_SHORTCUT_NAME, (String) s[1]);
            int icon = iconId((String) s[3]);
            if (!"true".equals(s[12])) {
                result.putExtra(Intent.EXTRA_SHORTCUT_ICON_RESOURCE, Intent.ShortcutIconResource.fromContext(KilnApp.context(), icon));
            } else {
                // IconCompat.addToShortcutIntent with a badge: the icon drawn, the app's icon over
                // its bottom-right quarter.
                PackageManager pm = KilnApp.context().getPackageManager();
                Drawable badge = KilnApp.context().getApplicationInfo().loadIcon(pm);
                Drawable dr = KilnApp.context().getDrawable(icon);
                int w = dr.getIntrinsicWidth(), h = dr.getIntrinsicHeight();
                if (w <= 0 || h <= 0) w = h = KilnApp.context().getSystemService(ActivityManager.class).getLauncherLargeIconSize();
                Bitmap bitmap = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
                Canvas canvas = new Canvas(bitmap);
                dr.setBounds(0, 0, w, h);
                dr.draw(canvas);
                badge.setBounds(w / 2, h / 2, w, h);
                badge.draw(canvas);
                result.putExtra(Intent.EXTRA_SHORTCUT_ICON, bitmap);
            }
            activity.setResult(Activity.RESULT_OK, result);
            activity.finish();
            return true;
        } catch (IllegalArgumentException | IllegalStateException e) {
            android.util.Log.w("kiln", "shortcuts: " + e.getMessage());
            return false;
        }
    }
}
