package dev.kiln;

import android.content.res.AssetFileDescriptor;
import android.media.AudioAttributes;
import android.media.SoundPool;
import android.net.Uri;
import android.os.SystemClock;
import android.util.SparseArray;
import android.util.SparseBooleanArray;

import java.io.IOException;

/** Short sounds for kiln's ui::LoadSound. Main thread only. */
final class KilnSounds {
    private static final int STREAMS = 8;
    /** How late a sound may start that was asked for while it was loading. */
    private static final long LATE_MS = 150;

    private static final class Waiting {
        final float volume, rate;
        final long since = SystemClock.uptimeMillis();
        Waiting(float volume, float rate) { this.volume = volume; this.rate = rate; }
    }

    private static SoundPool sPool;
    private static final SparseBooleanArray sLoaded = new SparseBooleanArray();
    private static final SparseArray<Waiting> sWaiting = new SparseArray<>();

    private KilnSounds() {}

    private static SoundPool pool() {
        if (sPool != null) return sPool;
        sPool = new SoundPool.Builder().setMaxStreams(STREAMS).setAudioAttributes(new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_GAME).setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build()).build();
        sPool.setOnLoadCompleteListener((pool, sound, status) -> {
            if (sLoaded.indexOfKey(sound) < 0) return;  // unloaded while decoding
            Waiting w = sWaiting.get(sound);
            sWaiting.remove(sound);
            if (status != 0) {
                sLoaded.delete(sound);
                android.util.Log.w("kiln", "sound " + sound + " could not be decoded (" + status + ")");
                return;
            }
            sLoaded.put(sound, true);
            if (w != null && SystemClock.uptimeMillis() - w.since <= LATE_MS) pool.play(sound, w.volume, w.volume, 1, 0, w.rate);
        });
        return sPool;
    }

    static int load(String uri) {
        int sound = decode(uri);
        if (sound > 0) sLoaded.put(sound, false);
        return sound;
    }

    private static int decode(String uri) {
        try {
            if (uri.startsWith("/")) return pool().load(uri, 1);
            // SoundPool keeps a descriptor of its own.
            try (AssetFileDescriptor fd = uri.startsWith("asset:///") ? KilnApp.context().getAssets().openFd(uri.substring(9))
                    : KilnApp.context().getContentResolver().openAssetFileDescriptor(Uri.parse(uri), "r")) {
                return fd != null ? pool().load(fd, 1) : 0;
            }
        } catch (IOException | SecurityException e) {
            android.util.Log.w("kiln", "sound " + uri + ": " + e.getMessage());
            return 0;
        }
    }

    static boolean start(int sound, float volume, float rate) {
        if (sPool == null || sLoaded.indexOfKey(sound) < 0) return false;
        if (sLoaded.get(sound)) return sPool.play(sound, volume, volume, 1, 0, rate) != 0;
        sWaiting.put(sound, new Waiting(volume, rate));
        return true;
    }

    static void unload(int sound) {
        if (sPool == null) return;
        sWaiting.remove(sound);
        sLoaded.delete(sound);
        sPool.unload(sound);
    }
}
