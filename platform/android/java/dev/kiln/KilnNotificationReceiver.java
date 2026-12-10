package dev.kiln;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

/**
 * A notification's tap, action, reply or dismissal for a native handler
 * (ui::NotificationActionRegistration): the app's library is loaded first in a cold process.
 */
public class KilnNotificationReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context context, Intent intent) {
        if (!KilnNotifications.ACTION_HANDLER.equals(intent.getAction())) return;
        KilnProcess.ensureLoaded(context);
        KilnNotifications.handle(intent);
    }
}
