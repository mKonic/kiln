package dev.kiln;

import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.os.Environment;
import android.os.ParcelFileDescriptor;
import android.os.StatFs;
import android.provider.MediaStore;
import android.system.ErrnoException;
import android.system.OsConstants;
import android.util.Log;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.util.Collections;
import java.util.IdentityHashMap;
import java.util.Set;

/** Opens and publishes the MediaStore row owned by one native recording. */
final class KilnRecordingOutputs {
    private KilnRecordingOutputs() {}

    static final class StorageFull extends RuntimeException {
        StorageFull(Throwable cause) { super(cause); }
    }

    private static boolean isStorageError(Throwable error) {
        // CameraX StorageUtil checks the cause chain, not just the wrapper exception.
        Set<Throwable> seen = Collections.newSetFromMap(new IdentityHashMap<>());
        for (Throwable cause = error; cause != null && seen.add(cause); cause = cause.getCause()) {
            if (cause instanceof ErrnoException) {
                int errno = ((ErrnoException) cause).errno;
                if (errno == OsConstants.ENOSPC || errno == OsConstants.EDQUOT) return true;
            }
            if (cause.getMessage() != null && cause.getMessage().contains("No space left on device")) return true;
        }
        return false;
    }

    @SuppressWarnings("deprecation") // Same volume roots as CameraX StorageUtil.
    static long availableVideoBytes(String collection) {
        try {
            Uri uri = Uri.parse(collection);
            if (!ContentResolver.SCHEME_CONTENT.equals(uri.getScheme()) || uri.getPathSegments().isEmpty()) return -1;
            final File root;
            switch (uri.getPathSegments().get(0)) {
                case MediaStore.VOLUME_EXTERNAL:
                case MediaStore.VOLUME_EXTERNAL_PRIMARY:
                    root = Environment.getExternalStorageDirectory();
                    break;
                case MediaStore.VOLUME_INTERNAL:
                    root = Environment.getDataDirectory();
                    break;
                default: return -1;
            }
            return new StatFs(root.getPath()).getAvailableBytes();
        } catch (RuntimeException e) {
            return -1;
        }
    }

    static String insertPending(String collection, ContentValues options, String defaultMime) {
        Context context = KilnContent.context();
        if (context == null) return null;
        ContentValues pending = new ContentValues(options);
        pending.put(MediaStore.MediaColumns.IS_PENDING, 1);
        if (!pending.containsKey(MediaStore.MediaColumns.MIME_TYPE)) pending.put(MediaStore.MediaColumns.MIME_TYPE, defaultMime);
        try {
            Uri uri = context.getContentResolver().insert(Uri.parse(collection), pending);
            return uri == null ? null : uri.toString();
        } catch (RuntimeException e) {
            if (isStorageError(e)) throw new StorageFull(e);
            Log.w("kiln", "Cannot create a pending MediaStore row", e);
            return null;
        }
    }

    /** Opens the row's writable descriptor. Native code owns the detached descriptor. */
    static int openVideoFd(String item) {
        Context context = KilnContent.context();
        return context == null ? -1 : openVideoFd(context.getContentResolver(), Uri.parse(item));
    }

    static int openVideoFd(ContentResolver resolver, Uri uri) {
        try (ParcelFileDescriptor fd = openVideoDescriptor(resolver, uri)) {
            return fd == null ? -1 : fd.detachFd();
        } catch (IOException | RuntimeException e) {
            if (isStorageError(e)) throw new StorageFull(e);
            Log.w("kiln", "Can't open the MediaStore video", e);
            return -1;
        }
    }

    private static ParcelFileDescriptor openVideoDescriptor(ContentResolver resolver, Uri uri) throws IOException {
        try {
            return resolver.openFileDescriptor(uri, "rw");
        } catch (FileNotFoundException e) {
            // A full volume isn't a missing parent and should not trigger path recovery.
            if (isStorageError(e)) throw e;
            // CameraX OutputUtil: retry once, only if this row's missing parent was recreated.
            if (!recreateMissingParent(resolver, uri)) throw e;
            try {
                return resolver.openFileDescriptor(uri, "rw");
            } catch (FileNotFoundException retry) {
                retry.addSuppressed(e);
                throw retry;
            }
        }
    }

    @SuppressWarnings("deprecation") // MediaStore's absolute path is needed only for this repair.
    private static boolean recreateMissingParent(ContentResolver resolver, Uri uri) {
        String data = MediaStore.MediaColumns.DATA;
        try (Cursor cursor = resolver.query(uri, new String[] { data }, null, null, null)) {
            if (cursor == null || !cursor.moveToFirst()) return false;
            String path = cursor.getString(cursor.getColumnIndexOrThrow(data));
            if (path == null) return false;
            File file = new File(path);
            File parent = file.getParentFile();
            return file.isAbsolute() && parent != null && !parent.exists() && parent.mkdirs();
        } catch (RuntimeException e) {
            return false;
        }
    }

    static boolean finishPending(String item, boolean keep) {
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
