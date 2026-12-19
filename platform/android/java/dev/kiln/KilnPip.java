package dev.kiln;

import android.annotation.SuppressLint;
import android.app.Activity;
import android.app.PendingIntent;
import android.app.PictureInPictureParams;
import android.app.RemoteAction;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.ContextWrapper;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Rect;
import android.graphics.drawable.Icon;
import android.os.Build;
import android.util.Rational;
import android.view.View;

import java.io.InputStream;
import java.util.ArrayList;
import java.util.List;

/** Picture-in-picture and the requested orientation for kiln's ui::PictureInPicture. */
final class KilnPip {
    private KilnPip() {}

    static Activity activityOf(View view) {
        Context c = view.getContext();
        while (c instanceof ContextWrapper) {
            if (c instanceof Activity) return (Activity) c;
            c = ((ContextWrapper) c).getBaseContext();
        }
        return null;
    }

    /** The broadcast the actions' PendingIntents send, to this process only. */
    private static final String ACTION_CLICKED = "dev.kiln.PIP_ACTION_CLICKED";
    private static final String EXTRA_ID = "id", EXTRA_TOKEN = "token";
    /** Before API 33 the receiver can't be unexported: clicks carry this process's secret. */
    private static final String TOKEN = java.util.UUID.randomUUID().toString();
    private static BroadcastReceiver sReceiver;

    @SuppressLint("UnspecifiedRegisterReceiverFlag")   // before API 33 there is no flag: TOKEN guards the receiver
    private static void ensureReceiver(Context app) {
        if (sReceiver != null) return;
        sReceiver = new BroadcastReceiver() {
            @Override public void onReceive(Context context, Intent intent) {
                if (!TOKEN.equals(intent.getStringExtra(EXTRA_TOKEN))) return;
                String id = intent.getStringExtra(EXTRA_ID);
                if (id != null) KilnNative.pictureInPictureActionClicked(id);
            }
        };
        IntentFilter filter = new IntentFilter(ACTION_CLICKED);
        if (Build.VERSION.SDK_INT >= 33) app.registerReceiver(sReceiver, filter, Context.RECEIVER_NOT_EXPORTED);
        else app.registerReceiver(sReceiver, filter);
    }

    private static Icon iconOf(Context context, String icon) {
        try {
            if (icon.startsWith("asset:")) {
                try (InputStream in = context.getAssets().open(icon.substring(6))) {
                    Bitmap bitmap = BitmapFactory.decodeStream(in);
                    if (bitmap != null) return Icon.createWithBitmap(bitmap);
                }
            } else if (!icon.isEmpty()) {
                int id = context.getResources().getIdentifier(icon, "drawable", context.getPackageName());
                if (id != 0) return Icon.createWithResource(context, id);
                id = context.getResources().getIdentifier(icon, "drawable", "android");
                if (id != 0) return Icon.createWithResource("android", id);
            }
        } catch (java.io.IOException e) {
            android.util.Log.w("kiln", "picture-in-picture icon " + icon + ": " + e.getMessage());
        }
        return Icon.createWithResource(context, context.getApplicationInfo().icon);
    }

    private static RemoteAction actionOf(Context context, String id, String title, String description, String icon, boolean enabled,
                                         boolean showIcon) {
        Intent intent = new Intent(ACTION_CLICKED).setPackage(context.getPackageName()).putExtra(EXTRA_ID, id).putExtra(EXTRA_TOKEN, TOKEN);
        // One request code per id, so each action keeps its own extras.
        PendingIntent pending = PendingIntent.getBroadcast(context, id.hashCode(), intent,
                                                           PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        RemoteAction action = new RemoteAction(iconOf(context, icon), title, description.isEmpty() ? title : description, pending);
        action.setEnabled(enabled);
        action.setShouldShowIcon(showIcon);
        return action;
    }

    /** Builder.setActions(actions, primary) and setOverlayActions(actions, primary): API 37.2. */
    private static boolean callIfPresent(PictureInPictureParams.Builder b, String name, List<RemoteAction> actions, RemoteAction primary) {
        try {
            b.getClass().getMethod(name, List.class, RemoteAction.class).invoke(b, actions, primary);
            return true;
        } catch (ReflectiveOperationException e) {
            return false;
        }
    }

    /**
     * setPictureInPictureParams, or enterPictureInPictureMode when `enter`. The actions come as
     * parallel arrays; kinds: 0 the menu's, 1 the overlay's, 2 the close action.
     */
    static boolean apply(View view, boolean enter, int aspectWidth, int aspectHeight, int[] hint, boolean autoEnter,
                         boolean seamlessResize, String title, String subtitle, int expandedWidth, int expandedHeight,
                         int[] kinds, String[] ids, String[] titles, String[] descriptions, String[] icons, boolean[] enabled,
                         boolean[] showIcon, String primaryAction, String primaryOverlayAction) {
        Activity activity = activityOf(view);
        if (activity == null) return false;
        try {
            List<RemoteAction> actions = new ArrayList<>(), overlay = new ArrayList<>();
            RemoteAction close = null, primary = null, primaryOverlay = null;
            if (kinds.length > 0) ensureReceiver(activity.getApplicationContext());
            for (int i = 0; i < kinds.length; ++i) {
                RemoteAction a = actionOf(activity, ids[i], titles[i], descriptions[i], icons[i], enabled[i], showIcon[i]);
                if (kinds[i] == 0) {
                    actions.add(a);
                    if (ids[i].equals(primaryAction)) primary = a;
                } else if (kinds[i] == 1) {
                    overlay.add(a);
                    if (ids[i].equals(primaryOverlayAction)) primaryOverlay = a;
                } else {
                    close = a;
                }
            }
            PictureInPictureParams.Builder b = new PictureInPictureParams.Builder();
            if (aspectWidth > 0 && aspectHeight > 0) b.setAspectRatio(new Rational(aspectWidth, aspectHeight));
            if (hint != null) b.setSourceRectHint(new Rect(hint[0], hint[1], hint[2], hint[3]));
            b.setAutoEnterEnabled(autoEnter);
            b.setSeamlessResizeEnabled(seamlessResize);
            // PictureInPictureParamsCompat: the primaries and overlay on 37.2, else the menu only.
            if (!callIfPresent(b, "setActions", actions, primary)) b.setActions(actions);
            callIfPresent(b, "setOverlayActions", overlay, primaryOverlay);
            if (Build.VERSION.SDK_INT >= 33) {
                if (!title.isEmpty()) b.setTitle(title);
                if (!subtitle.isEmpty()) b.setSubtitle(subtitle);
                if (close != null) b.setCloseAction(close);
                if (expandedWidth > 0 && expandedHeight > 0) b.setExpandedAspectRatio(new Rational(expandedWidth, expandedHeight));
            }
            PictureInPictureParams params = b.build();
            if (enter) return activity.enterPictureInPictureMode(params);
            activity.setPictureInPictureParams(params);
            return true;
        } catch (IllegalArgumentException | IllegalStateException e) {
            // An aspect ratio out of range, or an activity without supportsPictureInPicture.
            android.util.Log.w("kiln", "picture-in-picture: " + e.getMessage());
            return false;
        }
    }

    static void setRequestedOrientation(View view, int orientation) {
        Activity activity = activityOf(view);
        if (activity != null) activity.setRequestedOrientation(orientation);
    }

    static int requestedOrientation(View view) {
        Activity activity = activityOf(view);
        return activity != null ? activity.getRequestedOrientation() : -1;
    }

    static boolean isInPictureInPictureMode(View view) {
        Activity activity = activityOf(view);
        return activity != null && activity.isInPictureInPictureMode();
    }
}
