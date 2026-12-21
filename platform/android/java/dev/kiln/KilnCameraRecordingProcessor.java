package dev.kiln;

import android.view.Surface;

/** One processed encoder attachment. Retiring camera sessions may outlive the codec producer. */
final class KilnCameraRecordingProcessor implements AutoCloseable {
    private final KilnCameraCompositor compositor;
    private Surface codec;
    private int[] transforms;

    KilnCameraRecordingProcessor(Surface output, int width, int height, long profile, int[] transforms, Runnable failed) {
        // Camera2's 0x100..0x800 Dolby Vision profiles use an eight-bit base layer.
        long tenBit = profile >= 2 && profile <= 0x80 ? profile : 0;
        compositor = new KilnCameraCompositor(new int[]{width, height}, failed, tenBit);
        try {
            // Rotation/mirror is in the encoder's axes. The muxer may apply a later turn.
            compositor.setComposition(new float[]{1, 1, 0, 0, 1, 0, 0}, new int[]{0, 0});
            compositor.setOutput(1, output, transforms);
            this.transforms = transforms;
            codec = output;
        } catch (RuntimeException failure) {
            compositor.close();
            throw failure;
        }
    }

    Surface input() { return compositor.inputSurface(0); }

    boolean setTransform(int transform) {
        if (codec == null) return false;
        // Rotation/mirroring changes must not discard the negotiated sensor aperture.
        int[] next = transforms.clone();
        next[0] = transform;
        compositor.setOutput(1, codec, next);
        transforms = next;
        return true;
    }

    // Drain the last draw synchronously before rebind or MediaCodec EOS. Keep consuming
    // the old camera input until every referencing session has delivered onClosed.
    void detach() {
        if (codec == null) return;
        try {
            compositor.setOutput(1, null, null);
        } catch (RuntimeException failure) {
            // A lost EGL context can also prevent switching back to the idle surface.
            // Tear down the producer before the codec is signalled or rebound.
            close();
            return;
        }
        codec.release();
        codec = null;
    }

    @Override public void close() {
        try { compositor.close(); }
        catch (RuntimeException failure) {
            android.util.Log.w("KilnCameraProcessor", "Failed to release camera EGL resources", failure);
        } finally {
            if (codec != null) codec.release();
            codec = null;
        }
    }
}
