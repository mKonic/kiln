package dev.kiln;

import android.Manifest;
import android.app.ForegroundServiceStartNotAllowedException;
import android.app.Notification;
import android.app.NotificationManager;
import android.app.Service;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.content.pm.ServiceInfo;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.util.Log;

import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.Map;

/**
 * The foreground service of kiln::work's long runs (WorkManager's SystemForegroundService and
 * SystemForegroundDispatcher). One service for all of them: it shows the notification of one, the
 * others are ordinary notifications. What a run needs is watched here, for its job may be over.
 * All on the main thread.
 */
public class KilnLongWork extends Service {
    private static final class Run {
        int notificationId, type, network;
        String tag;
        Notification notification;
        boolean charging, batteryNotLow, storageNotLow;
    }

    // JobParameters.STOP_REASON_*.
    private static final int BATTERY_NOT_LOW = 5, CHARGING = 6, CONNECTIVITY = 7, STORAGE_NOT_LOW = 9, SERVICE_TIMEOUT = -128;

    private static final Map<String, Run> sRuns = new LinkedHashMap<>();
    private static String sOwner;           // whose notification is the service's
    private static Run sLast;               // the last one, for a service that starts when its run has ended
    private static String sRefused;         // may not start the service now, as told in the log
    private static KilnLongWork sService;
    private static boolean sStarting;
    private static PowerManager.WakeLock sLock;
    private static ConnectivityManager.NetworkCallback sNetwork;
    private static BroadcastReceiver sDevice;

    private static native void stop(String workId, int reason);

    static boolean show(String workId, byte[] notification, int type, int network, boolean charging, boolean batteryNotLow, boolean storageNotLow) {
        Context context = KilnApp.context();
        if (context == null || !allowed(context, type)) return false;
        Run run = new Run();
        KilnNotifications.Built built = KilnNotifications.built(notification);
        run.notificationId = built.id;
        run.tag = built.tag;
        run.notification = built.notification;
        run.type = type;
        run.network = network;
        run.charging = charging;
        run.batteryNotLow = batteryNotLow;
        run.storageNotLow = storageNotLow;
        boolean isNew = !sRuns.containsKey(workId);
        sRuns.put(workId, run);
        sLast = run;
        if (sOwner == null) sOwner = workId;
        if (sService == null && !sStarting) {
            try {
                context.startForegroundService(new Intent(context, KilnLongWork.class));
                sStarting = true;
            } catch (ForegroundServiceStartNotAllowedException | SecurityException e) {
                // A run shows its progress many times.
                if (!workId.equals(sRefused)) Log.w("kiln", "work: cannot run in the foreground: " + e);
                sRefused = workId;
                sRuns.remove(workId);
                if (workId.equals(sOwner)) sOwner = null;
                return false;
            }
        } else if (sService != null) {
            sService.apply(workId);
        }
        if (isNew) {
            keepAwake(context);
            watch(context);
        }
        return true;
    }

    private static boolean allowed(Context context, int type) {
        String missing = lacks(context, Manifest.permission.FOREGROUND_SERVICE) ? Manifest.permission.FOREGROUND_SERVICE : null;
        if (missing == null && Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
            String own = type == ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC ? Manifest.permission.FOREGROUND_SERVICE_DATA_SYNC
                    : type == ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROCESSING ? Manifest.permission.FOREGROUND_SERVICE_MEDIA_PROCESSING : null;
            if (own != null && lacks(context, own)) missing = own;
        }
        if (missing != null) Log.e("kiln", "work: cannot run in the foreground without " + missing + " (permissions in kiln.toml)");
        return missing == null;
    }
    private static boolean lacks(Context context, String permission) { return context.checkSelfPermission(permission) != PackageManager.PERMISSION_GRANTED; }

    /** The run has ended, or stopped. */
    static void ended(String workId) {
        Run run = sRuns.remove(workId);
        if (run == null) return;
        Context context = KilnApp.context();
        if (workId.equals(sOwner)) {
            // The last one shown takes its place.
            sOwner = null;
            for (String id : sRuns.keySet()) sOwner = id;
            if (sOwner != null && sService != null) {
                Run next = sRuns.get(sOwner);
                sService.apply(sOwner);
                // It was an ordinary notification until now; the service's has no tag.
                if (!next.tag.isEmpty()) manager(context).cancel(next.tag, next.notificationId);
            }
        }
        if (sRuns.isEmpty()) {
            if (sLock != null) sLock.release();
            sLock = null;
            unwatch(context);
            // Until its first command it has not shown itself: it ends there.
            if (sService != null && !sStarting) sService.end();
        }
        Run owner = sOwner == null ? null : sRuns.get(sOwner);
        if (owner == null || owner.notificationId != run.notificationId) manager(context).cancel(null, run.notificationId);
        if (!run.tag.isEmpty()) manager(context).cancel(run.tag, run.notificationId);
    }

    private static NotificationManager manager(Context context) { return context.getSystemService(NotificationManager.class); }

    // --- the service --------------------------------------------------------------------------------

    @Override public void onCreate() {
        super.onCreate();
        KilnApp.attach(this);
        sService = this;
    }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        sStarting = false;
        sService = this;
        if (sRuns.isEmpty()) {
            // Ended meanwhile, but a service that was asked for has to show itself.
            if (sLast != null) foreground(sLast, sLast.type);
            end();
        } else {
            apply(sOwner);
            for (String id : sRuns.keySet()) if (!id.equals(sOwner)) apply(id);
        }
        // The job is kept: the work runs again without this service if the process dies.
        return START_NOT_STICKY;
    }

    private void apply(String workId) {
        Run run = sRuns.get(workId), owner = sRuns.get(sOwner);
        if (run != owner) manager(this).notify(run.tag.isEmpty() ? null : run.tag, run.notificationId, run.notification);
        int types = 0;
        for (Run r : sRuns.values()) types |= r.type;
        foreground(owner, types);
    }

    private void foreground(Run run, int types) {
        try {
            startForeground(run.notificationId, run.notification, types);
        } catch (ForegroundServiceStartNotAllowedException | SecurityException e) {
            Log.w("kiln", "work: cannot run in the foreground: " + e);
        }
    }

    private void end() {
        stopForeground(STOP_FOREGROUND_REMOVE);
        stopSelf();
        sService = null;
    }

    @Override public void onDestroy() {
        if (sService == this) sService = null;
        super.onDestroy();
    }

    @Override public void onTimeout(int startId) {
        // Android 15 calls both.
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.VANILLA_ICE_CREAM) onTimeout(startId, ServiceInfo.FOREGROUND_SERVICE_TYPE_SHORT_SERVICE);
    }
    @Override public void onTimeout(int startId, int type) {
        for (Map.Entry<String, Run> e : new ArrayList<>(sRuns.entrySet())) if (e.getValue().type == type) stop(e.getKey(), SERVICE_TIMEOUT);
        if (sService == this) end();
    }

    @Override public IBinder onBind(Intent intent) { return null; }

    // --- what the runs need ------------------------------------------------------------------------

    /** The job kept the processor awake until now; the service does not. */
    private static void keepAwake(Context context) {
        if (sLock != null || lacks(context, Manifest.permission.WAKE_LOCK)) return;
        sLock = context.getSystemService(PowerManager.class).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "kiln:work");
        sLock.acquire();
    }

    private static void watch(Context context) {
        boolean network = false, device = false;
        for (Run r : sRuns.values()) {
            network |= r.network != 0;
            device |= r.charging || r.batteryNotLow || r.storageNotLow;
        }
        if (network && sNetwork == null && !lacks(context, Manifest.permission.ACCESS_NETWORK_STATE)) {
            sNetwork = new ConnectivityManager.NetworkCallback() {
                @Override public void onCapabilitiesChanged(Network n, NetworkCapabilities c) { networkIs(c); }
                @Override public void onLost(Network n) { networkIs(null); }
            };
            context.getSystemService(ConnectivityManager.class).registerDefaultNetworkCallback(sNetwork, new Handler(Looper.getMainLooper()));
        }
        if (device && sDevice == null) {
            sDevice = new BroadcastReceiver() {
                @Override public void onReceive(Context c, Intent intent) {
                    switch (String.valueOf(intent.getAction())) {
                        case Intent.ACTION_POWER_DISCONNECTED: stopWhere(r -> r.charging, CHARGING); break;
                        case Intent.ACTION_BATTERY_LOW: stopWhere(r -> r.batteryNotLow, BATTERY_NOT_LOW); break;
                        case Intent.ACTION_DEVICE_STORAGE_LOW: stopWhere(r -> r.storageNotLow, STORAGE_NOT_LOW); break;
                        default: break;
                    }
                }
            };
            IntentFilter filter = new IntentFilter(Intent.ACTION_POWER_DISCONNECTED);
            filter.addAction(Intent.ACTION_BATTERY_LOW);
            filter.addAction(Intent.ACTION_DEVICE_STORAGE_LOW);
            context.registerReceiver(sDevice, filter);
        }
    }

    private static void unwatch(Context context) {
        if (sNetwork != null) context.getSystemService(ConnectivityManager.class).unregisterNetworkCallback(sNetwork);
        if (sDevice != null) context.unregisterReceiver(sDevice);
        sNetwork = null;
        sDevice = null;
    }

    private static void networkIs(NetworkCapabilities c) { stopWhere(r -> !fits(r.network, c), CONNECTIVITY); }

    /** Whether it is what a work asks for (kiln::work::NetworkType's order; WorkManager's NetworkState controllers). */
    private static boolean fits(int wanted, NetworkCapabilities c) {
        if (wanted == 0) return true;
        if (c == null || !c.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)) return false;
        boolean unmetered = c.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED);
        switch (wanted) {
            case 2: return unmetered;
            case 3: return c.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_ROAMING);
            case 4: return !unmetered;
            case 5: return unmetered || c.hasCapability(NetworkCapabilities.NET_CAPABILITY_TEMPORARILY_NOT_METERED);
            default: return true;
        }
    }

    private interface Test { boolean of(Run run); }
    private static void stopWhere(Test test, int reason) {
        for (Map.Entry<String, Run> e : new ArrayList<>(sRuns.entrySet())) if (test.of(e.getValue())) stop(e.getKey(), reason);
    }
}
