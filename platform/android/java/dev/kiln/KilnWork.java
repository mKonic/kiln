package dev.kiln;

import android.Manifest;
import android.app.job.JobInfo;
import android.app.job.JobScheduler;
import android.content.BroadcastReceiver;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.UserManager;
import android.content.ComponentName;
import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.NetworkCapabilities;
import android.net.NetworkRequest;
import android.net.Uri;
import android.os.PersistableBundle;
import android.util.Base64;
import android.util.Log;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.Map;

/**
 * kiln::work's JobScheduler (WorkManager's SystemJobScheduler and SystemJobInfoConverter): each
 * run is a job of {@link KilnJobService} carrying its work's id; native code keeps the works.
 */
final class KilnWork {
    private KilnWork() {}

    static final String EXTRA_ID = "dev.kiln.work.id";
    // Each scheduled job's arguments, kept until it is done: a force stop cancels the app's
    // jobs, and a job not persisted does not outlive a reboot (WorkManager keeps its database
    // and reschedules from it, ForceStopRunnable).
    private static final String PREFS = "kiln_work_jobs";

    static native void startJob(int jobId, String id, String[] triggeredUris, String[] triggeredAuthorities);
    static native boolean stopJob(int jobId, int stopReason);

    /** The part is in the process (native code). */
    static void start() { KilnApp.whenAttached(KilnWork::restore); }

    private static void restore() {
        Context context = KilnApp.context();
        if (!storageLocked()) { restoreLost(); return; }
        // Direct Boot (a directBootAware component started this process): the jobs are kept where
        // only the user's unlock lets them be read.
        BroadcastReceiver unlocked = new BroadcastReceiver() {
            private boolean done;
            @Override public void onReceive(Context app, Intent intent) {
                if (done) return;
                done = true;
                context.unregisterReceiver(this);
                restoreLost();
            }
        };
        context.registerReceiver(unlocked, new IntentFilter(Intent.ACTION_USER_UNLOCKED));
        if (!storageLocked()) unlocked.onReceive(context, null);   // unlocked in between
    }

    /** Before the first unlock since the phone started. */
    static boolean storageLocked() {
        UserManager users = KilnApp.context() == null ? null : KilnApp.context().getSystemService(UserManager.class);
        return users != null && !users.isUserUnlocked();
    }

    private static SharedPreferences prefs() { return KilnApp.context().getSharedPreferences(PREFS, Context.MODE_PRIVATE); }

    /** Kept jobs the scheduler no longer has, scheduled again (at once when they are due). */
    private static void restoreLost() {
        JobScheduler s = KilnApp.context().getSystemService(JobScheduler.class);
        if (s == null) return;
        for (Map.Entry<String, ?> e : prefs().getAll().entrySet()) {
            try {
                int jobId = Integer.parseInt(e.getKey());
                if (s.getPendingJob(jobId) != null) continue;
                String[] f = ((String) e.getValue()).split("\\|");
                if (f.length != 2) continue;
                long delay = Math.max(0, Long.parseLong(f[1]) - System.currentTimeMillis());
                schedule(jobId, Base64.decode(f[0], Base64.NO_WRAP), delay);
            } catch (RuntimeException ex) {
                // Unreadable (an older kiln's format): forgotten.
                Log.w("kiln", "work: cannot restore job " + e.getKey(), ex);
                prefs().edit().remove(e.getKey()).apply();
            }
        }
    }

    private static JobScheduler scheduler() {
        if (KilnApp.context() == null) {
            Log.e("kiln", "work: no Context yet (KilnActivity or KilnJobService attaches it)");
            return null;
        }
        return KilnApp.context().getSystemService(JobScheduler.class);
    }

    private static String string(ByteBuffer b) {
        byte[] bytes = new byte[b.getInt()];
        b.get(bytes);
        return new String(bytes, StandardCharsets.UTF_8);
    }

    private static boolean bool(ByteBuffer b) { return b.get() != 0; }

    /**
     * Schedules a work's run. args, little-endian (kiln/jvm/Codec.h's format): the work's id, the
     * network (kiln::work::NetworkType's order), charging, idle, battery not low, storage not low,
     * linear backoff, the backoff delay, expedited, a retry, dropped when out of quota, the
     * content URI triggers (a count, then each URI and whether descendants count), and the
     * trigger update and max delays.
     */
    static boolean schedule(int jobId, byte[] args, long delay) {
        JobScheduler s = scheduler();
        if (s == null) return false;
        ByteBuffer b = ByteBuffer.wrap(args).order(ByteOrder.LITTLE_ENDIAN);
        String id = string(b);
        int network = b.getInt();
        boolean charging = bool(b), idle = bool(b), batteryNotLow = bool(b), storageNotLow = bool(b), linear = bool(b);
        long backoffDelay = b.getLong();
        boolean expedited = bool(b), retry = bool(b), drop = bool(b);
        PersistableBundle extras = new PersistableBundle();
        extras.putString(EXTRA_ID, id);
        JobInfo.Builder j = new JobInfo.Builder(jobId, new ComponentName(KilnApp.context(), KilnJobService.class))
                .setRequiresCharging(charging)
                .setRequiresDeviceIdle(idle)
                .setRequiresBatteryNotLow(batteryNotLow)
                .setRequiresStorageNotLow(storageNotLow)
                .setExtras(extras);
        switch (network) {
            case 1: j.setRequiredNetworkType(JobInfo.NETWORK_TYPE_ANY); break;
            case 2: j.setRequiredNetworkType(JobInfo.NETWORK_TYPE_UNMETERED); break;
            case 3: j.setRequiredNetworkType(JobInfo.NETWORK_TYPE_NOT_ROAMING); break;
            case 4: j.setRequiredNetworkType(JobInfo.NETWORK_TYPE_CELLULAR); break;   // METERED, by its current name
            case 5:
                j.setRequiredNetwork(new NetworkRequest.Builder()
                        .addCapability(NetworkCapabilities.NET_CAPABILITY_TEMPORARILY_NOT_METERED).build());
                break;
            default: j.setRequiredNetworkType(JobInfo.NETWORK_TYPE_NONE); break;
        }
        // Device idle and backoff criteria cannot be set together.
        if (!idle) j.setBackoffCriteria(backoffDelay, linear ? JobInfo.BACKOFF_POLICY_LINEAR : JobInfo.BACKOFF_POLICY_EXPONENTIAL);
        if (delay > 0) j.setMinimumLatency(delay);
        int triggers = b.getInt();
        for (int i = 0; i < triggers; i++) {
            Uri uri = Uri.parse(string(b));
            j.addTriggerContentUri(new JobInfo.TriggerContentUri(uri, bool(b) ? JobInfo.TriggerContentUri.FLAG_NOTIFY_FOR_DESCENDANTS : 0));
        }
        long updateDelay = b.getLong(), maxDelay = b.getLong();
        if (triggers > 0) {
            j.setTriggerContentUpdateDelay(updateDelay);
            j.setTriggerContentMaxDelay(maxDelay);
        }
        // Jobs outlive a reboot when the app may hear of it (WorkManager's
        // isJobSchedulerPersistenceEffective), unless content changes trigger them.
        j.setPersisted(triggers == 0
                && KilnApp.context().checkSelfPermission(Manifest.permission.RECEIVE_BOOT_COMPLETED) == PackageManager.PERMISSION_GRANTED);
        // Retries and delayed runs cannot be expedited.
        boolean asExpedited = expedited && !retry && delay <= 0;
        if (asExpedited) j.setExpedited(true);
        prefs().edit().putString(Integer.toString(jobId),
                Base64.encodeToString(args, Base64.NO_WRAP) + "|" + (System.currentTimeMillis() + Math.max(0, delay))).apply();
        try {
            if (s.schedule(j.build()) == JobScheduler.RESULT_SUCCESS) return true;
            // Out of expedited quota: as an ordinary job, or not at all (OutOfQuotaPolicy).
            if (asExpedited && !drop) {
                j.setExpedited(false);
                return s.schedule(j.build()) == JobScheduler.RESULT_SUCCESS;
            }
            return false;
        } catch (RuntimeException e) {
            Log.e("kiln", "work: cannot schedule job " + jobId, e);
            return false;
        }
    }

    static void cancel(int jobId) {
        JobScheduler s = scheduler();
        if (s == null) return;
        prefs().edit().remove(Integer.toString(jobId)).apply();
        s.cancel(jobId);
    }

    static void finished(int jobId, boolean reschedule) {
        // Done, unless the system runs it again; a next run (retry, period) is scheduled after.
        if (!reschedule && KilnApp.context() != null) prefs().edit().remove(Integer.toString(jobId)).apply();
        KilnJobService.finished(jobId, reschedule);
    }
}
