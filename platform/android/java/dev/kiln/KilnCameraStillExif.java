package dev.kiln;

import android.media.ExifInterface;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.time.Instant;
import java.time.ZoneOffset;
import java.time.format.DateTimeFormatter;
import java.util.Locale;

/** Platform EXIF writer. Native code transplants only this copy's APP1 metadata. */
final class KilnCameraStillExif {
    private KilnCameraStillExif() {}

    private static final DateTimeFormatter GPS_DATE = DateTimeFormatter.ofPattern("uuuu:MM:dd", Locale.ROOT).withZone(ZoneOffset.UTC);
    private static final DateTimeFormatter GPS_TIME = DateTimeFormatter.ofPattern("HH:mm:ss", Locale.ROOT).withZone(ZoneOffset.UTC);
    private static final long MAX_RATIONAL = 0xffff_ffffL;

    private static String degrees(double coordinate) {
        long millionths = Math.round(Math.abs(coordinate) * 3_600_000_000L);
        return (millionths / 3_600_000_000L) + "/1," + (millionths / 60_000_000L % 60) + "/1," + (millionths % 60_000_000L) + "/1000000";
    }

    private static String rational(double value) throws IOException {
        if (!(value >= 0 && value <= MAX_RATIONAL)) throw new IOException("GPS value is out of EXIF range.");
        long scale = Math.min(1_000_000, (long) (MAX_RATIONAL / Math.max(1.0, value)));
        return Math.round(value * scale) + "/" + scale;
    }

    private static void gps(ExifInterface exif, String provider, double latitude, double longitude,
                            double altitude, double speed, long timeMillis) throws IOException {
        // The framework writer exposes the EXIF fields, not AndroidX's setGpsInfo helper.
        exif.setAttribute(ExifInterface.TAG_GPS_PROCESSING_METHOD, provider.isEmpty() ? null : provider);
        exif.setAttribute(ExifInterface.TAG_GPS_LATITUDE_REF, latitude >= 0 ? "N" : "S");
        exif.setAttribute(ExifInterface.TAG_GPS_LATITUDE, degrees(latitude));
        exif.setAttribute(ExifInterface.TAG_GPS_LONGITUDE_REF, longitude >= 0 ? "E" : "W");
        exif.setAttribute(ExifInterface.TAG_GPS_LONGITUDE, degrees(longitude));
        boolean hasAltitude = Double.isFinite(altitude), hasSpeed = Double.isFinite(speed);
        exif.setAttribute(ExifInterface.TAG_GPS_ALTITUDE_REF, !hasAltitude ? null : altitude >= 0 ? "0" : "1");
        exif.setAttribute(ExifInterface.TAG_GPS_ALTITUDE, hasAltitude ? rational(Math.abs(altitude)) : null);
        exif.setAttribute(ExifInterface.TAG_GPS_SPEED_REF, hasSpeed ? "K" : null);
        exif.setAttribute(ExifInterface.TAG_GPS_SPEED, hasSpeed ? rational(speed * 3.6) : null);
        var time = timeMillis < 0 ? null : Instant.ofEpochMilli(timeMillis);
        exif.setAttribute(ExifInterface.TAG_GPS_DATESTAMP, time == null ? null : GPS_DATE.format(time));
        exif.setAttribute(ExifInterface.TAG_GPS_TIMESTAMP, time == null ? null : GPS_TIME.format(time));
    }

    static byte[] rewrite(byte[] jpeg, int orientation, String provider, boolean hasLocation,
                          double latitude, double longitude, double altitude, double speed, long timeMillis) throws IOException {
        var context = KilnContent.context();
        if (context == null) throw new IOException("No application context for a still.");
        File scratch = File.createTempFile("kiln-still-exif-", ".jpg", context.getCacheDir());
        try {
            Files.write(scratch.toPath(), jpeg);
            ExifInterface exif = new ExifInterface(scratch);
            if (orientation != ExifInterface.ORIENTATION_UNDEFINED)
                exif.setAttribute(ExifInterface.TAG_ORIENTATION, Integer.toString(orientation));
            if (hasLocation) gps(exif, provider, latitude, longitude, altitude, speed, timeMillis);
            exif.saveAttributes();
            return Files.readAllBytes(scratch.toPath());
        } finally {
            Files.deleteIfExists(scratch.toPath());
        }
    }
}
