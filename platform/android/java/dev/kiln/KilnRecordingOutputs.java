package dev.kiln;

import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.net.Uri;
import android.provider.MediaStore;
import android.util.Log;

/** Opens and publishes the MediaStore row owned by one native recording. */
final class KilnRecordingOutputs {
    private KilnRecordingOutputs() {}

    static String insertVideo(String collection, ContentValues options) {
        Context context = KilnContent.context();
        if (context == null) return null;
        ContentValues pending = new ContentValues(options);
        pending.put(MediaStore.MediaColumns.IS_PENDING, 1);
        if (!pending.containsKey(MediaStore.MediaColumns.MIME_TYPE)) pending.put(MediaStore.MediaColumns.MIME_TYPE, "video/mp4");
        try {
            Uri uri = context.getContentResolver().insert(Uri.parse(collection), pending);
            return uri == null ? null : uri.toString();
        } catch (RuntimeException e) {
            Log.w("kiln", "Can't create a MediaStore video", e);
            return null;
        }
    }

    static boolean finishVideo(String item, boolean keep) {
        Context context = KilnContent.context();
        if (context == null) return false;
        ContentResolver resolver = context.getContentResolver();
        Uri uri = Uri.parse(item);
        try {
            if (keep) {
                ContentValues pending = new ContentValues();
                pending.put(MediaStore.MediaColumns.IS_PENDING, 0);
                return resolver.update(uri, pending, null, null) != 0;
            }
            resolver.delete(uri, null, null);
            return true;
        } catch (RuntimeException e) {
            Log.w("kiln", "Can't finish a MediaStore video", e);
            return false;
        }
    }
}
