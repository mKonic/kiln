package dev.kiln;

import android.content.Context;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.media.MediaFormat;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;

/** Window for the platform video decoder. Never embed or sample this surface in Kiln's renderer. */
public final class KilnProtectedVideoView extends SurfaceView implements SurfaceHolder.Callback {
    private long binding, delivered;

    public KilnProtectedVideoView(Context context) {
        super(context);
        setSecure(true); // Before SurfaceView creates its first surface.
        getHolder().addCallback(this);
    }

    public void bindPlayer(long token) {
        if (binding != token) {
            withdraw();
            binding = token;
        }
        offer();
    }

    public void releasePlayer() {
        binding = 0;
        withdraw();
    }

    private void offer() {
        if (binding == 0 || delivered != 0 || !isAttachedToWindow()) return;
        Surface surface = getHolder().getSurface();
        if (surface.isValid() && nativeSurface(binding, surface)) delivered = binding;
    }

    private void withdraw() {
        long token = delivered;
        delivered = 0;
        if (token != 0) nativeSurface(token, null);
    }

    @Override public void surfaceCreated(SurfaceHolder holder) { offer(); }
    @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) { offer(); }
    @Override public void surfaceDestroyed(SurfaceHolder holder) { withdraw(); }
    @Override protected void onDetachedFromWindow() { withdraw(); super.onDetachedFromWindow(); }

    /** The codec name comes from Android with SecurePlayback required, not a suffix guess. */
    private static String secureDecoder(String mime, int width, int height, int profile) {
        if (width <= 0 || height <= 0) return null;
        MediaFormat format = MediaFormat.createVideoFormat(mime, width, height);
        if (profile > 0) format.setInteger(MediaFormat.KEY_PROFILE, profile);
        format.setFeatureEnabled(MediaCodecInfo.CodecCapabilities.FEATURE_SecurePlayback, true);
        return new MediaCodecList(MediaCodecList.ALL_CODECS).findDecoderForFormat(format);
    }

    private static native boolean nativeSurface(long token, Surface surface);
}
