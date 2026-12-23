package dev.kiln;

import android.Manifest;
import android.app.ForegroundServiceStartNotAllowedException;
import android.app.Notification;
import android.app.NotificationManager;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.IBinder;
import android.util.Log;

/**
 * kiln::media's MediaSessionService: posts the sessions' notifications, in the foreground (a
 * mediaPlayback foreground service) while the user listens and for the timeout after, so the
 * process keeps playing with the app in the background; runs the notification's buttons.
 * Manifests declare it with android:foregroundServiceType="mediaPlayback"; the app declares
 * android.permission.FOREGROUND_SERVICE and FOREGROUND_SERVICE_MEDIA_PLAYBACK. Without them the
 * notifications are posted without the service.
 *
 * A service asked for with startForegroundService has to show itself before it stops, or the system
 * ends the app: until its first command it is not stopped, and after it by the command's id only,
 * which leaves it running when another one is on its way.
 */
public class KilnMediaService extends Service {
    private static KilnMediaService current;
    private static boolean starting;
    private static boolean refused;   // told in the log
    private int lastCommand;          // 0: none yet
    private boolean inForeground;

    @Override
    public void onCreate() {
        super.onCreate();
        current = this;
        KilnApp.attach(this);
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        starting = false;
        lastCommand = startId;
        apply();
        if (!inForeground && allowed(this)) {
            // Playback paused or the session closed meanwhile, or the process is a new one.
            Notification n = null;
            int id = KilnMedia.NOTIFICATION_ID;
            for (int i = 0; i < KilnMedia.sessionCount() && n == null; i++) {
                n = KilnMedia.notification(i);
                if (n != null) id += KilnMedia.sessionId(i);
            }
            try {
                startForeground(id, n != null ? n : KilnMedia.emptyNotification(this), ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK);
                stopForeground(n != null ? STOP_FOREGROUND_DETACH : STOP_FOREGROUND_REMOVE);
            } catch (ForegroundServiceStartNotAllowedException | SecurityException e) {
                Log.w("kiln", "media session: cannot run in the foreground: " + e);
            }
        }
        if (intent != null && KilnMedia.ACTION_COMMAND.equals(intent.getAction())) {
            int id = intent.getIntExtra("id", 0), command = intent.getIntExtra("command", -1);
            String custom = intent.getStringExtra("custom");
            if (KilnMedia.sessionCount() > 0) {
                if (custom != null) KilnMedia.customAction(id, custom);
                else KilnMedia.sessionCommand(id, command, intent.getLongExtra("position", 0), 0);
            }
        }
        stopWhenDone();
        return START_NOT_STICKY;
    }

    @Override
    public void onTaskRemoved(Intent rootIntent) {
        // MediaSessionService.onTaskRemoved: swiped away while not playing, the service goes.
        if (!anyForeground() && lastCommand != 0) stopSelf(lastCommand);
    }

    @Override
    public void onDestroy() {
        if (current == this) current = null;
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) { return null; }

    private static boolean anyForeground() {
        for (int i = 0; i < KilnMedia.sessionCount(); i++)
            if (KilnMedia.notification(i) != null && KilnMedia.foreground(i)) return true;
        return false;
    }
    private static boolean anyShown() {
        for (int i = 0; i < KilnMedia.sessionCount(); i++)
            if (KilnMedia.notification(i) != null) return true;
        return false;
    }

    /** Whether the app may run this service in the foreground. */
    static boolean allowed(Context c) {
        String missing = lacks(c, Manifest.permission.FOREGROUND_SERVICE) ? Manifest.permission.FOREGROUND_SERVICE
                : Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE && lacks(c, Manifest.permission.FOREGROUND_SERVICE_MEDIA_PLAYBACK)
                ? Manifest.permission.FOREGROUND_SERVICE_MEDIA_PLAYBACK : null;
        if (missing == null) return true;
        if (!refused) Log.e("kiln", "media session: playback stops in the background without " + missing + " (permissions in kiln.toml)");
        refused = true;
        return false;
    }
    private static boolean lacks(Context c, String permission) { return c.checkSelfPermission(permission) != PackageManager.PERMISSION_GRANTED; }

    /** After a session changed: start, update or stop the service (MediaNotificationManager.updateNotificationInternal). */
    static void sync() {
        if (current != null) {
            current.apply();
            current.stopWhenDone();
            return;
        }
        Context c = KilnApp.context();
        if (c == null) return;
        if (!anyForeground() || starting || !allowed(c)) {
            postWithoutService();
            return;
        }
        try {
            starting = true;
            c.startForegroundService(new Intent(c, KilnMediaService.class));
        } catch (IllegalStateException e) {
            starting = false;
            // ForegroundServiceStartNotAllowedException: started from the background; the
            // notification is still posted, without the service.
            Log.w("kiln", "media session: cannot start the media service: " + e);
            postWithoutService();
        }
    }

    private static void postWithoutService() {
        Context c = KilnApp.context();
        NotificationManager nm = c == null ? null : c.getSystemService(NotificationManager.class);
        if (nm == null) return;
        for (int i = 0; i < KilnMedia.sessionCount(); i++) {
            Notification n = KilnMedia.notification(i);
            int id = KilnMedia.NOTIFICATION_ID + KilnMedia.sessionId(i);
            if (n != null) nm.notify(id, n);
            else nm.cancel(id);
        }
    }

    private void apply() {
        NotificationManager nm = getSystemService(NotificationManager.class);
        int foregroundId = -1;
        Notification foreground = null;
        for (int i = 0; i < KilnMedia.sessionCount(); i++) {
            Notification n = KilnMedia.notification(i);
            int id = KilnMedia.NOTIFICATION_ID + KilnMedia.sessionId(i);
            if (n != null && KilnMedia.foreground(i) && foreground == null) {
                foreground = n;
                foregroundId = id;
            } else if (n != null) {
                nm.notify(id, n);
            } else {
                nm.cancel(id);
            }
        }
        if (foreground != null && !allowed(this)) {
            nm.notify(foregroundId, foreground);
        } else if (foreground != null) {
            try {
                startForeground(foregroundId, foreground, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK);
                inForeground = true;
            } catch (ForegroundServiceStartNotAllowedException | SecurityException e) {
                Log.w("kiln", "media session: cannot run in the foreground: " + e);
                nm.notify(foregroundId, foreground);
            }
        } else if (inForeground) {
            // Paused past the timeout: the notification stays, the service leaves the foreground.
            stopForeground(anyShown() ? STOP_FOREGROUND_DETACH : STOP_FOREGROUND_REMOVE);
            inForeground = false;
        }
    }

    private void stopWhenDone() {
        if (!anyShown() && lastCommand != 0) stopSelf(lastCommand);
    }
}
