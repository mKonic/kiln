package dev.kiln;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationChannelGroup;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.RemoteInput;
import android.content.Context;
import android.content.Intent;
import android.graphics.drawable.Icon;
import android.media.AudioAttributes;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.service.notification.StatusBarNotification;

import java.io.ByteArrayOutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.time.Duration;
import java.time.Instant;
import java.time.LocalDate;
import java.time.LocalTime;
import java.util.ArrayList;
import java.util.List;

/**
 * ui::Notifications over NotificationManager (NotificationManagerCompat and NotificationCompat's
 * builder on the platform's). Notifications, channels and groups arrive as bytes in
 * kiln/jvm/Codec.h's format, in the order ui::detail::EncodeNotification / EncodeChannel write
 * them. Taps and actions open the app at a deep link, or reach a native handler through
 * {@link KilnNotificationReceiver}.
 */
final class KilnNotifications {
    private static int sRequestCode;

    static final String ACTION_HANDLER = "dev.kiln.NOTIFICATION_ACTION";
    static final String EXTRA_HANDLER = "dev.kiln.notification.handler";
    static final String EXTRA_DATA = "dev.kiln.notification.data";
    static final String EXTRA_ID = "dev.kiln.notification.id";
    static final String EXTRA_TAG = "dev.kiln.notification.tag";
    static final String KEY_REPLY = "dev.kiln.notification.reply";

    private KilnNotifications() {}

    private static NotificationManager manager() { return KilnApp.context() == null ? null : KilnApp.context().getSystemService(NotificationManager.class); }

    // --- reading the bytes ---------------------------------------------------------------------

    private static String str(ByteBuffer b) {
        byte[] bytes = new byte[b.getInt()];
        b.get(bytes);
        return new String(bytes, StandardCharsets.UTF_8);
    }
    private static boolean bool(ByteBuffer b) { return b.get() != 0; }
    private static String[] strs(ByteBuffer b) {
        String[] out = new String[b.getInt()];
        for (int i = 0; i < out.length; i++) out[i] = str(b);
        return out;
    }
    private static ByteBuffer wrap(byte[] bytes) { return ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN); }

    /** The reverse: bytes for native code. */
    static final class Out {
        private final ByteArrayOutputStream mBytes = new ByteArrayOutputStream();
        private final ByteBuffer mScratch = ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN);
        Out i32(int v) { mScratch.clear(); mScratch.putInt(v); mBytes.write(mScratch.array(), 0, 4); return this; }
        Out i64(long v) { mScratch.clear(); mScratch.putLong(v); mBytes.write(mScratch.array(), 0, 8); return this; }
        Out bool(boolean v) { mBytes.write(v ? 1 : 0); return this; }
        Out str(CharSequence s) {
            byte[] b = (s == null ? "" : s.toString()).getBytes(StandardCharsets.UTF_8);
            i32(b.length);
            mBytes.write(b, 0, b.length);
            return this;
        }
        byte[] bytes() { return mBytes.toByteArray(); }
    }

    // --- icons and intents ---------------------------------------------------------------------

    private static int resource(String name, String... types) {
        for (String type : types) {
            int id = KilnApp.context().getResources().getIdentifier(name, type, KilnApp.context().getPackageName());
            if (id != 0) return id;
        }
        return 0;
    }

    /** The small icon: a drawable or mipmap by name, else the app's. */
    private static Icon icon(String name) {
        int id = name.isEmpty() ? 0 : resource(name, "drawable", "mipmap");
        if (id == 0) id = KilnApp.context().getApplicationInfo().icon;
        // No launcher icon either: a notification without one cannot be posted.
        if (id == 0) id = resource("kiln_ic_notification", "drawable");
        return Icon.createWithResource(KilnApp.context(), id);
    }

    /** A picture: a drawable or mipmap by name, a file path, or a URI; null when empty or unknown. */
    private static Icon picture(String s) {
        if (s.isEmpty()) return null;
        if (s.startsWith("/")) return Icon.createWithFilePath(s);
        if (s.startsWith("content:")) return Icon.createWithContentUri(s);
        if (s.contains(":")) return Icon.createWithContentUri(Uri.parse(s));
        int id = resource(s, "drawable", "mipmap");
        return id == 0 ? null : Icon.createWithResource(KilnApp.context(), id);
    }

    /** The app's launcher activity, at `data`; a running app gets it through onNewIntent. */
    private static PendingIntent open(String data) {
        Intent launch = KilnApp.context().getPackageManager().getLaunchIntentForPackage(KilnApp.context().getPackageName());
        Intent i = new Intent(data.isEmpty() ? Intent.ACTION_MAIN : Intent.ACTION_VIEW);
        if (launch != null && launch.getComponent() != null) i.setComponent(launch.getComponent());
        if (!data.isEmpty()) i.setData(Uri.parse(data));
        else i.addCategory(Intent.CATEGORY_LAUNCHER);
        i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        return PendingIntent.getActivity(KilnApp.context(), ++sRequestCode, i, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
    }

    /**
     * A broadcast to a native handler. Each notification's slot (tap, delete, action n) has its
     * own data URI, so its PendingIntent stays its own; a reply needs a mutable one (the system
     * adds the reply), sent to the receiver by name.
     */
    private static PendingIntent handler(String handler, String data, int id, String tag, String slot, boolean mutable) {
        Intent i = new Intent(ACTION_HANDLER).setClass(KilnApp.context(), KilnNotificationReceiver.class);
        i.setData(new Uri.Builder().scheme("kiln-notification").authority(KilnApp.context().getPackageName())
                .appendPath(Integer.toString(id)).appendPath(slot).appendQueryParameter("tag", tag).build());
        i.putExtra(EXTRA_HANDLER, handler).putExtra(EXTRA_DATA, data).putExtra(EXTRA_ID, id).putExtra(EXTRA_TAG, tag);
        int flags = PendingIntent.FLAG_UPDATE_CURRENT | (mutable ? PendingIntent.FLAG_MUTABLE : PendingIntent.FLAG_IMMUTABLE);
        return PendingIntent.getBroadcast(KilnApp.context(), 0, i, flags);
    }

    /** A NotificationTarget {data, handler}: its handler, or the app at its data. */
    private static PendingIntent target(ByteBuffer b, int id, String tag, String slot) {
        String data = str(b), h = str(b);
        return h.isEmpty() ? open(data) : handler(h, data, id, tag, slot, false);
    }

    // --- people and actions --------------------------------------------------------------------

    /** A Person: name, key, uri, icon, bot, important. */
    private static android.app.Person person(ByteBuffer b) {
        android.app.Person.Builder p = new android.app.Person.Builder().setName(str(b));
        String key = str(b), uri = str(b), icon = str(b);
        if (!key.isEmpty()) p.setKey(key);
        if (!uri.isEmpty()) p.setUri(uri);
        Icon i = picture(icon);
        if (i != null) p.setIcon(i);
        return p.setBot(bool(b)).setImportant(bool(b)).build();
    }

    /** A Person from {name, key, uri, icon, "true" bot, "true" important} (KilnShortcuts' form). */
    static android.app.Person person(Context context, String[] p) {
        android.app.Person.Builder b = new android.app.Person.Builder().setName(p[0]);
        if (!p[1].isEmpty()) b.setKey(p[1]);
        if (!p[2].isEmpty()) b.setUri(p[2]);
        if (!p[3].isEmpty()) {
            int id = context.getResources().getIdentifier(p[3], "drawable", context.getPackageName());
            if (id == 0) id = context.getResources().getIdentifier(p[3], "mipmap", context.getPackageName());
            if (id != 0) b.setIcon(Icon.createWithResource(context, id));
        }
        return b.setBot("true".equals(p[4])).setImportant("true".equals(p[5])).build();
    }

    /** An action as its parts, kept for invisible actions' compat bundle. */
    private static final class ActionParts {
        Notification.Action action;
        int iconRes;
        RemoteInput reply;
        int semantic;
        boolean showsUi, allowGenerated;
    }

    private static ActionParts action(ByteBuffer b, int id, String tag, String slot) {
        String title = str(b), data = str(b), iconName = str(b), h = str(b);
        RemoteInput reply = null;
        if (bool(b)) {
            RemoteInput.Builder r = new RemoteInput.Builder(KEY_REPLY);
            String label = str(b);
            if (!label.isEmpty()) r.setLabel(label);
            String[] choices = strs(b);
            if (choices.length > 0) r.setChoices(choices);
            r.setAllowFreeFormInput(bool(b));
            r.setEditChoicesBeforeSending(b.getInt());
            for (String type : strs(b)) r.setAllowDataType(type, true);
            reply = r.build();
        }
        ActionParts p = new ActionParts();
        p.semantic = b.getInt();
        p.allowGenerated = bool(b);
        boolean contextual = bool(b), authentication = bool(b);
        p.showsUi = bool(b);
        int emphasis = b.getInt(), style = b.getInt();
        PendingIntent intent = h.isEmpty() ? open(data) : handler(h, data, id, tag, slot, reply != null);
        Icon icon = icon(iconName);
        Notification.Action.Builder a = new Notification.Action.Builder(icon, title, intent)
                .setSemanticAction(p.semantic).setAllowGeneratedReplies(p.allowGenerated)
                .setContextual(contextual).setAuthenticationRequired(authentication);
        if (reply != null) a.addRemoteInput(reply);
        if (Build.VERSION.SDK_INT >= 37) a.setEmphasisHint(emphasis).setStyleHint(style);
        // NotificationCompat keeps showsUserInterface (and the semantic action) in the extras.
        Bundle extras = new Bundle();
        extras.putBoolean("android.support.action.showsUserInterface", p.showsUi);
        extras.putInt("android.support.action.semanticAction", p.semantic);
        a.addExtras(extras);
        p.action = a.build();
        p.iconRes = iconName.isEmpty() ? 0 : resource(iconName, "drawable", "mipmap");
        p.reply = reply;
        return p;
    }

    /** NotificationCompatJellybean.getBundleForAction: an invisible action as compat reads it. */
    private static Bundle actionBundle(ActionParts p) {
        Bundle bundle = new Bundle();
        bundle.putInt("icon", p.iconRes);
        bundle.putCharSequence("title", p.action.title);
        bundle.putParcelable("actionIntent", p.action.actionIntent);
        Bundle extras = new Bundle(p.action.getExtras());
        extras.putBoolean("android.support.allowGeneratedReplies", p.allowGenerated);
        bundle.putBundle("extras", extras);
        Bundle[] inputs = new Bundle[p.reply == null ? 0 : 1];
        if (p.reply != null) {
            Bundle r = new Bundle();
            r.putString("resultKey", p.reply.getResultKey());
            r.putCharSequence("label", p.reply.getLabel());
            r.putCharSequenceArray("choices", p.reply.getChoices());
            r.putBoolean("allowFreeFormInput", p.reply.getAllowFreeFormInput());
            r.putBundle("extras", p.reply.getExtras());
            if (p.reply.getAllowedDataTypes() != null && !p.reply.getAllowedDataTypes().isEmpty())
                r.putStringArrayList("allowedDataTypes", new ArrayList<>(p.reply.getAllowedDataTypes()));
            inputs[0] = r;
        }
        bundle.putParcelableArray("remoteInputs", inputs);
        bundle.putBoolean("showsUserInterface", p.showsUi);
        bundle.putInt("semanticAction", p.semantic);
        return bundle;
    }

    private static Notification.MessagingStyle.Message message(ByteBuffer b) {
        String text = str(b);
        long when = b.getLong();
        android.app.Person sender = bool(b) ? person(b) : null;
        Notification.MessagingStyle.Message m = new Notification.MessagingStyle.Message(text, when, sender);
        String mime = str(b), uri = str(b);
        if (!mime.isEmpty() && !uri.isEmpty()) m.setData(mime, Uri.parse(uri));
        return m;
    }

    // --- styles --------------------------------------------------------------------------------

    private static final int STYLE_MESSAGING = 1, STYLE_CALL = 2, STYLE_PROGRESS = 3, STYLE_METRIC = 4, STYLE_BIG_PICTURE = 5,
            STYLE_INBOX = 6, STYLE_BIG_TEXT = 7;

    private static void messagingStyle(Notification.Builder n, ByteBuffer b) {
        Notification.MessagingStyle style = new Notification.MessagingStyle(person(b));
        String title = str(b);
        if (!title.isEmpty()) style.setConversationTitle(title);
        style.setGroupConversation(bool(b));
        for (int i = 0, count = b.getInt(); i < count; i++) style.addMessage(message(b));
        for (int i = 0, count = b.getInt(); i < count; i++) style.addHistoricMessage(message(b));
        n.setStyle(style);
    }

    private static void callStyle(Notification.Builder n, ByteBuffer b, int id, String tag) {
        int type = b.getInt();
        android.app.Person caller = person(b);
        PendingIntent answer = target(b, id, tag, "answer"), decline = target(b, id, tag, "decline"),
                hangUp = target(b, id, tag, "hangup");
        Notification.CallStyle style;
        switch (type) {
            case 2: style = Notification.CallStyle.forOngoingCall(caller, hangUp); break;
            case 3: style = Notification.CallStyle.forScreeningCall(caller, hangUp, answer); break;
            default: style = Notification.CallStyle.forIncomingCall(caller, decline, answer); break;
        }
        style.setIsVideo(bool(b));
        String verification = str(b), verificationIcon = str(b);
        if (!verification.isEmpty()) style.setVerificationText(verification);
        Icon vi = picture(verificationIcon);
        if (vi != null) style.setVerificationIcon(vi);
        int answerColor = b.getInt(), declineColor = b.getInt();
        if (answerColor != 0) style.setAnswerButtonColorHint(answerColor);
        if (declineColor != 0) style.setDeclineButtonColorHint(declineColor);
        n.setStyle(style);
    }

    /** NotificationCompat.ProgressStyle.apply: the platform's style on 36+, else a progress bar. */
    private static void progressStyle(Notification.Builder n, ByteBuffer b) {
        int segments = b.getInt();
        int[][] seg = new int[segments][4];
        for (int i = 0; i < segments; i++) for (int k = 0; k < 4; k++) seg[i][k] = b.getInt();
        int points = b.getInt();
        int[][] pts = new int[points][4];
        for (int i = 0; i < points; i++) for (int k = 0; k < 4; k++) pts[i][k] = b.getInt();
        int progress = b.getInt(), max = b.getInt();
        boolean indeterminate = bool(b), styledByProgress = bool(b);
        String tracker = str(b), start = str(b), end = str(b);
        if (Build.VERSION.SDK_INT >= 36) {
            Notification.ProgressStyle style = new Notification.ProgressStyle();
            style.setStyledByProgress(styledByProgress);
            style.setProgress(progress);
            style.setProgressIndeterminate(indeterminate);
            style.setProgressStartIcon(picture(start));
            style.setProgressEndIcon(picture(end));
            style.setProgressTrackerIcon(picture(tracker));
            for (int[] p : pts) {
                Notification.ProgressStyle.Point point = new Notification.ProgressStyle.Point(p[0]).setId(p[1]).setColor(p[2]);
                if (Build.VERSION.SDK_INT >= 37) point.setSemanticStyle(p[3]);
                style.addProgressPoint(point);
            }
            for (int[] s : seg) {
                Notification.ProgressStyle.Segment segment = new Notification.ProgressStyle.Segment(s[0]).setId(s[1]).setColor(s[2]);
                if (Build.VERSION.SDK_INT >= 37) segment.setSemanticStyle(s[3]);
                style.addProgressSegment(segment);
            }
            n.setStyle(style);
        } else {
            n.setProgress(max, Math.min(progress, max), indeterminate);
        }
    }

    /** NotificationCompat.MetricStyle.apply: the platform's style on 37+, else nothing. */
    private static void metricStyle(Notification.Builder n, ByteBuffer b) {
        int count = b.getInt();
        List<Object[]> metrics = new ArrayList<>();
        for (int i = 0; i < count; i++) {
            Object[] m = new Object[19];
            m[0] = b.getInt(); m[1] = str(b); m[2] = b.getInt(); m[3] = str(b); m[4] = b.getLong(); m[5] = b.getFloat();
            m[6] = b.getInt(); m[7] = b.getInt(); m[8] = str(b);
            for (int k = 9; k < 16; k++) m[k] = b.getInt();
            m[16] = b.getLong(); m[17] = b.getLong(); m[18] = b.getLong();
            metrics.add(m);
        }
        int critical = b.getInt();
        if (Build.VERSION.SDK_INT < 37) return;
        Notification.MetricStyle style = new Notification.MetricStyle();
        for (Object[] m : metrics) style.addMetric(new Notification.Metric(metricValue(m), (String) m[1], (int) m[2]));
        style.setCriticalMetric(critical);
        n.setStyle(style);
    }

    /** ui::NotificationMetric::Kind: Int, Float, Text, Date, Time, Timer, Stopwatch. */
    @android.annotation.TargetApi(37)
    private static Notification.Metric.MetricValue metricValue(Object[] m) {
        String unit = ((String) m[3]).isEmpty() ? null : (String) m[3];
        int format = (int) m[15];
        long zero = (long) m[16], paused = (long) m[17], elapsed = (long) m[18];
        switch ((int) m[0]) {
            case 0: return new Notification.Metric.FixedInt((int) (long) m[4], unit);
            case 1: return new Notification.Metric.FixedFloat((float) m[5], unit, (int) m[6], (int) m[7]);
            case 3: return new Notification.Metric.FixedDate(LocalDate.of((int) m[9], (int) m[10], (int) m[11]), format);
            case 4: return new Notification.Metric.FixedTime(LocalTime.of((int) m[12], (int) m[13], (int) m[14]));
            case 5:
                if (paused >= 0) return Notification.Metric.TimeDifference.forPausedTimer(Duration.ofMillis(paused), format);
                return elapsed >= 0 ? Notification.Metric.TimeDifference.forTimer(elapsed, format)
                                    : Notification.Metric.TimeDifference.forTimer(Instant.ofEpochMilli(zero), format);
            case 6:
                if (paused >= 0) return Notification.Metric.TimeDifference.forPausedStopwatch(Duration.ofMillis(paused), format);
                return elapsed >= 0 ? Notification.Metric.TimeDifference.forStopwatch(elapsed, format)
                                    : Notification.Metric.TimeDifference.forStopwatch(Instant.ofEpochMilli(zero), format);
            default: return new Notification.Metric.FixedText((String) m[8], unit);
        }
    }

    // --- notifications -------------------------------------------------------------------------

    /** Builds a notification from ui::detail::EncodeNotification's bytes. */
    private static Notification build(ByteBuffer b) {
        int id = b.getInt();
        String tag = str(b), channel = str(b), title = str(b), text = str(b), subText = str(b), smallIcon = str(b), largeIcon = str(b),
                data = str(b), tapHandler = str(b), deleteHandler = str(b), deleteData = str(b), fullScreen = str(b);
        Notification.Builder n = new Notification.Builder(KilnApp.context(), channel).setSmallIcon(icon(smallIcon));
        if (!title.isEmpty()) n.setContentTitle(title);
        if (!text.isEmpty()) n.setContentText(text);
        if (!subText.isEmpty()) n.setSubText(subText);
        Icon large = picture(largeIcon);
        if (large != null) n.setLargeIcon(large);
        n.setContentIntent(tapHandler.isEmpty() ? open(data) : handler(tapHandler, data, id, tag, "tap", false));
        if (!deleteHandler.isEmpty()) n.setDeleteIntent(handler(deleteHandler, deleteData, id, tag, "delete", false));
        if (!fullScreen.isEmpty()) n.setFullScreenIntent(open(fullScreen), true);
        n.setAutoCancel(bool(b)).setOngoing(bool(b)).setOnlyAlertOnce(bool(b));
        boolean silent = bool(b);
        n.setLocalOnly(bool(b));
        int progress = b.getInt(), progressMax = b.getInt();
        boolean indeterminate = bool(b);
        if (progressMax > 0 || indeterminate) n.setProgress(progressMax, progress, indeterminate);
        String group = str(b);
        boolean summary = bool(b);
        int groupAlert = b.getInt();
        String sortKey = str(b);
        if (!group.isEmpty()) n.setGroup(group);
        if (summary) n.setGroupSummary(true);
        if (!sortKey.isEmpty()) n.setSortKey(sortKey);
        // NotificationCompatBuilder: a silent notification alerts only through the other half
        // of its group (a group of its own when it has none).
        if (silent) {
            groupAlert = summary ? Notification.GROUP_ALERT_CHILDREN : Notification.GROUP_ALERT_SUMMARY;
            if (group.isEmpty()) n.setGroup("silent");
        }
        n.setGroupAlertBehavior(groupAlert);
        long when = b.getLong();
        // NotificationCompat shows the time by default; the platform's builder does not for
        // apps that target Android 7 and later.
        n.setShowWhen(bool(b)).setUsesChronometer(bool(b)).setChronometerCountDown(bool(b));
        if (when != 0) n.setWhen(when);
        long timeout = b.getLong();
        if (timeout > 0) n.setTimeoutAfter(timeout);
        int color = b.getInt();
        if (color != 0) n.setColor(color);
        n.setColorized(bool(b));
        n.setVisibility(b.getInt());
        if (bool(b)) {
            byte[] pub = new byte[b.getInt()];
            b.get(pub);
            n.setPublicVersion(build(wrap(pub)));
        }
        String ticker = str(b), settingsText = str(b);
        if (!ticker.isEmpty()) n.setTicker(ticker);
        if (!settingsText.isEmpty()) n.setSettingsText(settingsText);
        n.setBadgeIconType(b.getInt());
        boolean promoted = bool(b);
        String shortCritical = str(b);
        // NotificationCompat.Builder.setRequestPromotedOngoing: the extra the platform reads (the
        // builder's own setter is 36.1+).
        if (promoted) {
            Bundle promotedExtras = new Bundle();
            promotedExtras.putBoolean("android.requestPromotedOngoing", true);
            n.addExtras(promotedExtras);
        }
        if (Build.VERSION.SDK_INT >= 36 && !shortCritical.isEmpty()) n.setShortCriticalText(shortCritical);
        n.setAllowSystemGeneratedContextualActions(bool(b));
        for (int i = 0, count = b.getInt(); i < count; i++) n.addAction(action(b, id, tag, "action" + i).action);
        int invisible = b.getInt();
        if (invisible > 0) {
            Bundle list = new Bundle();
            for (int i = 0; i < invisible; i++) list.putBundle(Integer.toString(i), actionBundle(action(b, id, tag, "invisible" + i)));
            Bundle car = new Bundle();
            car.putBundle("invisible_actions", list);
            Bundle extras = new Bundle();
            extras.putBundle("android.car.EXTENSIONS", car);
            n.addExtras(extras);
        }
        String[] history = strs(b);
        if (history.length > 0) n.setRemoteInputHistory(history);
        int style = b.getInt();
        switch (style) {
            case STYLE_MESSAGING: messagingStyle(n, b); break;
            case STYLE_CALL: callStyle(n, b, id, tag); break;
            case STYLE_PROGRESS: progressStyle(n, b); break;
            case STYLE_METRIC: metricStyle(n, b); break;
            default: break;
        }
        // The styles with an expanded title and summary.
        Notification.Style titled = null;
        if (style == STYLE_BIG_PICTURE) {
            Notification.BigPictureStyle s = new Notification.BigPictureStyle();
            Icon picture = picture(str(b));
            if (picture != null) s.bigPicture(picture);
            String description = str(b);
            if (!description.isEmpty()) s.setContentDescription(description);
            boolean hasLarge = bool(b);
            String bigLarge = str(b);
            if (hasLarge) s.bigLargeIcon(picture(bigLarge));
            s.showBigPictureWhenCollapsed(bool(b));
            titled = s;
        } else if (style == STYLE_INBOX) {
            Notification.InboxStyle s = new Notification.InboxStyle();
            for (String line : strs(b)) s.addLine(line);
            titled = s;
        } else if (style == STYLE_BIG_TEXT) {
            titled = new Notification.BigTextStyle().bigText(str(b));
        }
        String bigTitle = str(b), summaryText = str(b);
        if (titled != null) {
            if (titled instanceof Notification.BigPictureStyle) {
                if (!bigTitle.isEmpty()) ((Notification.BigPictureStyle) titled).setBigContentTitle(bigTitle);
                if (!summaryText.isEmpty()) ((Notification.BigPictureStyle) titled).setSummaryText(summaryText);
            } else if (titled instanceof Notification.InboxStyle) {
                if (!bigTitle.isEmpty()) ((Notification.InboxStyle) titled).setBigContentTitle(bigTitle);
                if (!summaryText.isEmpty()) ((Notification.InboxStyle) titled).setSummaryText(summaryText);
            } else {
                if (!bigTitle.isEmpty()) ((Notification.BigTextStyle) titled).setBigContentTitle(bigTitle);
                if (!summaryText.isEmpty()) ((Notification.BigTextStyle) titled).setSummaryText(summaryText);
            }
            n.setStyle(titled);
        }
        String shortcutId = str(b), locusId = str(b), category = str(b);
        if (!shortcutId.isEmpty()) n.setShortcutId(shortcutId);
        if (!locusId.isEmpty()) n.setLocusId(new android.content.LocusId(locusId));
        if (!category.isEmpty()) n.setCategory(category);
        for (int i = 0, count = b.getInt(); i < count; i++) n.addPerson(person(b));
        if (bool(b)) {
            String bShortcut = str(b), bData = str(b), bIcon = str(b);
            int height = b.getInt();
            String heightRes = str(b);
            boolean autoExpand = bool(b), suppress = bool(b);
            String dismissedData = str(b), dismissedHandler = str(b);
            Notification.BubbleMetadata.Builder mb = !bShortcut.isEmpty()
                    ? new Notification.BubbleMetadata.Builder(bShortcut)
                    : new Notification.BubbleMetadata.Builder(bubbleIntent(bData), icon(bIcon));
            mb.setAutoExpandBubble(autoExpand).setSuppressNotification(suppress);
            int heightId = heightRes.isEmpty() ? 0 : resource(heightRes, "dimen");
            if (heightId != 0) mb.setDesiredHeightResId(heightId);
            else if (height != 0) mb.setDesiredHeight(height);
            if (!dismissedHandler.isEmpty()) mb.setDeleteIntent(handler(dismissedHandler, dismissedData, id, tag, "bubble", false));
            n.setBubbleMetadata(mb.build());
        }
        return n.build();
    }

    /** A bubble's activity: the launcher activity at `data`, mutable as bubbles need (API 31). */
    private static PendingIntent bubbleIntent(String data) {
        Intent launch = KilnApp.context().getPackageManager().getLaunchIntentForPackage(KilnApp.context().getPackageName());
        Intent i = new Intent(Intent.ACTION_VIEW);
        if (launch != null && launch.getComponent() != null) i.setComponent(launch.getComponent());
        if (!data.isEmpty()) i.setData(Uri.parse(data));
        return PendingIntent.getActivity(KilnApp.context(), ++sRequestCode, i, PendingIntent.FLAG_MUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
    }

    /** One that is made but not shown, for a service. */
    static final class Built {
        int id;
        String tag;
        Notification notification;
    }
    static Built built(byte[] bytes) {
        ByteBuffer b = wrap(bytes);
        Built r = new Built();
        r.id = b.getInt();
        r.tag = str(b);
        r.notification = build(wrap(bytes));
        return r;
    }

    static boolean notify(byte[] bytes) {
        NotificationManager nm = manager();
        if (nm == null || !nm.areNotificationsEnabled()) return false;
        try {
            ByteBuffer b = wrap(bytes);
            int id = b.getInt();
            String tag = str(b);
            Notification n = build(wrap(bytes));
            nm.notify(tag.isEmpty() ? null : tag, id, n);
            return true;
        } catch (RuntimeException e) {
            android.util.Log.w("kiln", "notification: " + e);
            return false;
        }
    }

    static void cancel(int id, String tag) { NotificationManager nm = manager(); if (nm != null) nm.cancel(tag.isEmpty() ? null : tag, id); }
    static void cancelAll() { NotificationManager nm = manager(); if (nm != null) nm.cancelAll(); }
    static boolean enabled() { NotificationManager nm = manager(); return nm != null && nm.areNotificationsEnabled(); }
    static int importance() { NotificationManager nm = manager(); return nm == null ? NotificationManager.IMPORTANCE_UNSPECIFIED : nm.getImportance(); }
    static int interruptionFilter() { NotificationManager nm = manager(); return nm == null ? 0 : nm.getCurrentInterruptionFilter(); }
    static boolean canUseFullScreenIntent() {
        NotificationManager nm = manager();
        if (nm == null) return false;
        if (Build.VERSION.SDK_INT >= 34) return nm.canUseFullScreenIntent();
        // Before Android 14 the permission is granted at install.
        return KilnApp.context().checkSelfPermission(android.Manifest.permission.USE_FULL_SCREEN_INTENT) == android.content.pm.PackageManager.PERMISSION_GRANTED;
    }
    static boolean canPostPromoted() {
        NotificationManager nm = manager();
        return nm != null && Build.VERSION.SDK_INT >= 36 && nm.canPostPromotedNotifications();
    }

    /** Notification.hasPromotableCharacteristics (36+) of the notification as it would be built. */
    static boolean promotable(byte[] bytes) {
        if (KilnApp.context() == null || Build.VERSION.SDK_INT < 36) return false;
        try {
            return build(wrap(bytes)).hasPromotableCharacteristics();
        } catch (RuntimeException e) {
            return false;
        }
    }

    static String enabledListeners() {
        if (KilnApp.context() == null) return "";
        String s = android.provider.Settings.Secure.getString(KilnApp.context().getContentResolver(), "enabled_notification_listeners");
        return s == null ? "" : s;
    }

    /** The shown notifications: a count, then id, tag, channel, group, post time each. */
    static byte[] active() {
        NotificationManager nm = manager();
        Out out = new Out();
        StatusBarNotification[] all = nm == null ? new StatusBarNotification[0] : nm.getActiveNotifications();
        out.i32(all.length);
        for (StatusBarNotification s : all) {
            Notification n = s.getNotification();
            out.i32(s.getId()).str(s.getTag()).str(n.getChannelId()).str(n.getGroup()).i64(s.getPostTime());
        }
        return out.bytes();
    }

    // --- channels and groups -------------------------------------------------------------------

    /** ui::detail::EncodeChannel's bytes. */
    private static NotificationChannel channel(ByteBuffer b) {
        String id = str(b), name = str(b), description = str(b);
        int importance = b.getInt();
        String group = str(b);
        NotificationChannel c = new NotificationChannel(id, name, importance);
        if (!description.isEmpty()) c.setDescription(description);
        if (!group.isEmpty()) c.setGroup(group);
        c.setShowBadge(bool(b));
        c.enableLights(bool(b));
        int lightColor = b.getInt();
        if (lightColor != 0) c.setLightColor(lightColor);
        c.enableVibration(bool(b));
        long[] pattern = new long[b.getInt()];
        for (int i = 0; i < pattern.length; i++) pattern[i] = b.getLong();
        if (pattern.length > 0) c.setVibrationPattern(pattern);
        int soundKind = b.getInt();
        String sound = str(b);
        AudioAttributes attributes = null;
        if (bool(b)) {
            AudioAttributes.Builder builder = new AudioAttributes.Builder().setUsage(b.getInt()).setContentType(b.getInt())
                    .setFlags(b.getInt()).setAllowedCapturePolicy(b.getInt());
            int spatializationBehavior = b.getInt();
            if (Build.VERSION.SDK_INT >= 32) builder.setSpatializationBehavior(spatializationBehavior);
            attributes = builder.build();
        }
        if (soundKind == 1) c.setSound(null, attributes);
        else if (soundKind == 2) c.setSound(Uri.parse(sound), attributes == null ? Notification.AUDIO_ATTRIBUTES_DEFAULT : attributes);
        else if (attributes != null) c.setSound(android.provider.Settings.System.DEFAULT_NOTIFICATION_URI, attributes);
        int visibility = b.getInt();
        if (visibility != android.service.notification.NotificationListenerService.Ranking.VISIBILITY_NO_OVERRIDE) c.setLockscreenVisibility(visibility);
        String parent = str(b), conversation = str(b);
        if (!parent.isEmpty() && !conversation.isEmpty()) c.setConversationId(parent, conversation);
        return c;
    }

    private static void write(Out out, NotificationChannel c) {
        out.str(c.getId()).str(c.getName()).str(c.getDescription()).i32(c.getImportance()).str(c.getGroup())
                .bool(c.canShowBadge()).bool(c.shouldShowLights()).i32(c.getLightColor()).bool(c.shouldVibrate());
        long[] pattern = c.getVibrationPattern();
        out.i32(pattern == null ? 0 : pattern.length);
        if (pattern != null) for (long v : pattern) out.i64(v);
        Uri sound = c.getSound();
        out.i32(sound == null ? 1 : sound.equals(android.provider.Settings.System.DEFAULT_NOTIFICATION_URI) ? 0 : 2);
        out.str(sound == null ? "" : sound.toString());
        AudioAttributes attributes = c.getAudioAttributes();
        out.bool(attributes != null);
        if (attributes != null) {
            out.i32(attributes.getUsage()).i32(attributes.getContentType()).i32(attributes.getFlags())
                    .i32(attributes.getAllowedCapturePolicy())
                    .i32(Build.VERSION.SDK_INT >= 32 ? attributes.getSpatializationBehavior() : 0);
        }
        out.i32(c.getLockscreenVisibility()).str(c.getParentChannelId()).str(c.getConversationId())
                .bool(c.canBubble()).bool(c.canBypassDnd()).bool(c.isImportantConversation());
    }

    static boolean createChannel(byte[] bytes) {
        NotificationManager nm = manager();
        if (nm == null) return false;
        nm.createNotificationChannel(channel(wrap(bytes)));
        return true;
    }
    static void deleteChannel(String id) { NotificationManager nm = manager(); if (nm != null) nm.deleteNotificationChannel(id); }

    static byte[] channel(String id, String conversationId) {
        NotificationManager nm = manager();
        if (nm == null) return null;
        NotificationChannel c = conversationId.isEmpty() ? nm.getNotificationChannel(id) : nm.getNotificationChannel(id, conversationId);
        if (c == null) return null;
        Out out = new Out();
        write(out, c);
        return out.bytes();
    }

    static byte[][] channels() {
        NotificationManager nm = manager();
        List<NotificationChannel> all = nm == null ? new ArrayList<>() : nm.getNotificationChannels();
        byte[][] out = new byte[all.size()][];
        for (int i = 0; i < out.length; i++) {
            Out o = new Out();
            write(o, all.get(i));
            out[i] = o.bytes();
        }
        return out;
    }

    /** ui::detail::EncodeChannelGroup's bytes (its channels are not created with it). */
    static boolean createGroup(byte[] bytes) {
        NotificationManager nm = manager();
        if (nm == null) return false;
        ByteBuffer b = wrap(bytes);
        NotificationChannelGroup g = new NotificationChannelGroup(str(b), str(b));
        String description = str(b);
        if (!description.isEmpty()) g.setDescription(description);
        nm.createNotificationChannelGroup(g);
        return true;
    }
    static void deleteGroup(String id) { NotificationManager nm = manager(); if (nm != null) nm.deleteNotificationChannelGroup(id); }

    static byte[][] groups() {
        NotificationManager nm = manager();
        List<NotificationChannelGroup> all = nm == null ? new ArrayList<>() : nm.getNotificationChannelGroups();
        byte[][] out = new byte[all.size()][];
        for (int i = 0; i < out.length; i++) {
            NotificationChannelGroup g = all.get(i);
            Out o = new Out();
            o.str(g.getId()).str(g.getName()).str(g.getDescription()).bool(g.isBlocked());
            List<NotificationChannel> channels = g.getChannels();
            o.i32(channels.size());
            for (NotificationChannel c : channels) write(o, c);
            out[i] = o.bytes();
        }
        return out;
    }

    // --- handlers ------------------------------------------------------------------------------

    static native void dispatch(byte[] event);

    /** A tap, action or dismissal for a native handler: its event as ui::detail::DecodeActionEvent reads it. */
    static void handle(Intent intent) {
        String handler = intent.getStringExtra(EXTRA_HANDLER);
        if (handler == null) return;
        Out out = new Out();
        out.i32(intent.getIntExtra(EXTRA_ID, 0)).str(intent.getStringExtra(EXTRA_TAG)).str(handler).str(intent.getStringExtra(EXTRA_DATA));
        Bundle results = RemoteInput.getResultsFromIntent(intent);
        CharSequence reply = results == null ? null : results.getCharSequence(KEY_REPLY);
        out.bool(reply != null).str(reply);
        out.bool(RemoteInput.getResultsSource(intent) == RemoteInput.SOURCE_CHOICE);
        java.util.Map<String, Uri> data = RemoteInput.getDataResultsFromIntent(intent, KEY_REPLY);
        out.i32(data == null ? 0 : data.size());
        if (data != null) for (java.util.Map.Entry<String, Uri> e : data.entrySet()) out.str(e.getKey()).str(e.getValue().toString());
        dispatch(out.bytes());
    }
}
