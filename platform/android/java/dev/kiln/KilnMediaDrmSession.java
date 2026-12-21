package dev.kiln;

import android.media.MediaCrypto;
import android.media.MediaCryptoException;
import android.media.MediaDrm;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.media.NotProvisionedException;
import android.media.ResourceBusyException;
import android.media.UnsupportedSchemeException;

import java.nio.ByteBuffer;
import java.util.Arrays;
import java.util.UUID;

/** One application-owned stock DRM session. The native playback thread owns all calls. */
final class KilnMediaDrmSession {
    private static final UUID CLEARKEY = UUID.fromString("e2719d58-a985-b3c9-781a-b030af78d30e");
    private static final UUID WIDEVINE = UUID.fromString("edef8ba9-79d6-4ace-a3c8-27dcd51d21ed");
    private final MediaDrm drm;
    private final UUID scheme;
    private byte[] session;
    private volatile int keyFailure;

    private KilnMediaDrmSession(MediaDrm drm, UUID scheme) { this.drm = drm; this.scheme = scheme; }

    static KilnMediaDrmSession create(byte[] scheme) throws UnsupportedSchemeException {
        if (scheme.length != 16) throw new IllegalArgumentException("Invalid DRM scheme UUID");
        final var bytes = ByteBuffer.wrap(scheme);
        final var uuid = new UUID(bytes.getLong(), bytes.getLong());
        return new KilnMediaDrmSession(new MediaDrm(uuid), uuid);
    }

    byte[] open() throws NotProvisionedException, ResourceBusyException {
        session = drm.openSession();
        final byte[] opened = session;
        drm.setOnKeyStatusChangeListener((owner, id, keys, usable) -> {
            if (!Arrays.equals(opened, id)) return;
            int failure = 0;
            for (final var key : keys) {
                if (key.getStatusCode() == MediaDrm.KeyStatus.STATUS_EXPIRED) failure = 1;
                else if (key.getStatusCode() == MediaDrm.KeyStatus.STATUS_OUTPUT_NOT_ALLOWED && failure == 0) failure = 2;
            }
            keyFailure = failure;
        }, new Handler(Looper.getMainLooper()));
        return session;
    }

    // Why a sample could not be decrypted, which the NDK's codec does not say: 1 a license ran
    // out, 2 the output is not protected enough, 0 something else.
    int keyFailure() {
        if (keyFailure != 0) return keyFailure;
        final var left = offlineDurations();
        return left != null && (left[0] == 0 || left[1] == 0) ? 1 : 0;
    }

    Object[] keyRequest(byte[] initData, String mime) throws NotProvisionedException {
        final var request = drm.getKeyRequest(session, initData, mime, MediaDrm.KEY_TYPE_STREAMING, null);
        return new Object[]{ request.getDefaultUrl(), request.getData() };
    }

    // Download and renew use the open session; release uses the opaque key-set as scope.
    Object[] offlineRequest(byte[] initData, String mime, byte[] releaseScope) throws NotProvisionedException {
        final var request = drm.getKeyRequest(releaseScope == null ? session : releaseScope,
            initData, mime, releaseScope == null ? MediaDrm.KEY_TYPE_OFFLINE : MediaDrm.KEY_TYPE_RELEASE, null);
        return new Object[]{ request.getDefaultUrl(), request.getData() };
    }

    byte[] provideOfflineResponse(byte[] response, byte[] releaseScope) throws Exception {
        return drm.provideKeyResponse(releaseScope == null ? session : releaseScope, response);
    }

    long[] offlineDurations() {
        if (!WIDEVINE.equals(scheme)) return null;
        final var status = drm.queryKeyStatus(session);
        return new long[]{ seconds(status.get("LicenseDurationRemaining")), seconds(status.get("PlaybackDurationRemaining")) };
    }

    private static long seconds(String value) {
        if (value == null) return -1;
        try { return Math.max(0, Long.parseLong(value)); }
        catch (NumberFormatException invalid) { return -1; }
    }

    Object[] provisionRequest() {
        final var request = drm.getProvisionRequest();
        return new Object[]{ request.getDefaultUrl(), request.getData() };
    }

    void provideKeys(byte[] response) throws Exception { drm.provideKeyResponse(session, response); }
    void provideProvisioning(byte[] response) throws Exception { drm.provideProvisionResponse(response); }

    // 0 restored, 1 expired, 2 rejected. No streaming request substitutes for a bad ID.
    int restoreOfflineKeys(byte[] keySetId) {
        try {
            drm.restoreKeys(session, keySetId);
            return 0;
        } catch (MediaDrm.MediaDrmStateException failure) {
            return failure.getErrorCode() == MediaDrm.ErrorCodes.ERROR_KEY_EXPIRED ? 1 : 2;
        }
    }

    boolean requiresSecureDecoder(String mime) throws MediaCryptoException {
        if (CLEARKEY.equals(scheme) || hasWidevineSecureQuery())
            return drm.requiresSecureDecoder(mime, drm.getSecurityLevel(session));
        // Not all vendor plugins implement MediaDrm's query. Ask MediaCrypto about
        // the same session instead; if it fails, native playback remains closed.
        final var crypto = new MediaCrypto(scheme, session);
        try { return crypto.requiresSecureDecoderComponent(mime); }
        finally { crypto.release(); }
    }

    private boolean hasWidevineSecureQuery() {
        if (!WIDEVINE.equals(scheme)) return false;
        if (Build.VERSION.SDK_INT >= 37) return true;
        final String version = drm.getPropertyString(MediaDrm.PROPERTY_VERSION);
        return version != null && !version.isEmpty() && !version.startsWith("v5.") && !version.startsWith("14.") &&
            !version.startsWith("15.") && !version.startsWith("16.0");
    }

    void listenForKeys(long token) {
        final byte[] scope = session;
        drm.setOnEventListener((owner, id, event, extra, data) -> {
            if (event == MediaDrm.EVENT_KEY_REQUIRED && scope != null && Arrays.equals(scope, id))
                nativeKeyRequired(token);
        }, new Handler(Looper.getMainLooper()));
    }

    private static native void nativeKeyRequired(long token);

    void closeOpenSession() {
        final var id = session;
        session = null;
        if (id != null) drm.closeSession(id);
    }

    void close() {
        try { closeOpenSession(); }
        finally { drm.close(); }
    }
}
