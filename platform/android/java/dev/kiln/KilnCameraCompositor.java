package dev.kiln;

import android.opengl.EGL14;
import android.opengl.EGLSurface;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.Log;
import android.view.Surface;
import java.nio.ByteBuffer;
import java.util.ArrayDeque;
import java.util.concurrent.Callable;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.FutureTask;

/** One or two camera inputs feeding a shared preview and/or recorder. Control calls are serialized by the owner. */
final class KilnCameraCompositor implements AutoCloseable {
    private static final String TAG = "KilnCameraCompositor";
    private final HandlerThread thread = new HandlerThread("KilnCameraCompositor");
    private final Handler handler;
    private final Runnable onError;
    private final KilnCameraCompositorGl.Input[] inputs;
    private final Surface[] producerWindows;
    private final Output[] outputs = {new Output(), new Output()};
    private KilnCameraCompositorGl gl;
    private KilnCameraCompositorGl.Layer[] layers;
    private long lastInputTime;
    private boolean renderFailed;
    private boolean closed;
    private long handle;
    private final ArrayDeque<Integer> snapshots = new ArrayDeque<>();

    private static final class Output {
        boolean timestamped;
        EGLSurface target = EGL14.EGL_NO_SURFACE;
        Surface window;
        int[] transforms;
    }

    private static native void nativeError(long handle);
    private static native void nativeSnapshot(long handle, ByteBuffer pixels, int width, int height);

    KilnCameraCompositor(int[] sizes, long handle, long profile) {
        this(sizes, () -> nativeError(handle), profile);
        this.handle = handle;
    }

    KilnCameraCompositor(int[] sizes, Runnable onError, long tenBitProfile) {
        if (sizes.length != 2 && sizes.length != 4) throw new IllegalArgumentException("One or two input sizes are required");
        for (int size : sizes) if (size <= 0) throw new IllegalArgumentException("Invalid camera input size");
        this.onError = onError;
        inputs = new KilnCameraCompositorGl.Input[sizes.length / 2];
        producerWindows = new Surface[inputs.length];
        thread.start();
        handler = new Handler(thread.getLooper());
        try {
            invoke(() -> {
                gl = new KilnCameraCompositorGl(tenBitProfile);
                for (int i = 0; i < inputs.length; i++) {
                    inputs[i] = new KilnCameraCompositorGl.Input(sizes[2 * i], sizes[2 * i + 1]);
                    producerWindows[i] = inputs[i].surface;
                }
                // A concurrent composition uses the second camera's cadence and timestamps.
                inputs[inputs.length - 1].source.setOnFrameAvailableListener(source -> render(), handler);
                return null;
            });
        } catch (RuntimeException failure) {
            close();
            throw failure;
        }
    }

    Surface inputSurface(int index) { return producerWindows[index]; }

    void setComposition(float[] values, int[] inks) {
        final KilnCameraCompositorGl.Layer[] updated = new KilnCameraCompositorGl.Layer[inputs.length];
        for (int i = 0; i < updated.length; i++) {
            final KilnCameraCompositorGl.Layer layer = new KilnCameraCompositorGl.Layer();
            final int base = 7 * i;
            layer.sx = values[base];
            layer.sy = values[base + 1];
            layer.x = values[base + 2];
            layer.y = values[base + 3];
            layer.opacity = values[base + 4];
            layer.radius = values[base + 5];
            layer.border = values[base + 6];
            layer.color = inks[2 * i];
            layer.z = inks[2 * i + 1];
            updated[i] = layer;
        }
        invoke(() -> { layers = updated; return null; });
    }

    /** Slot zero is preview; slot one is a MediaCodec input surface. A null window detaches it. */
    void setOutput(int slot, Surface window, int[] transforms) { setOutput(slot, window, transforms, false); }

    void setOutput(int slot, Surface window, int[] transforms, boolean timestamped) {
        if (window != null && (transforms == null || (transforms.length != inputs.length && transforms.length != inputs.length * 5)))
            throw new IllegalArgumentException("Camera output needs one transform per input");
        invoke(() -> {
            if (window != null && transforms.length == inputs.length * 5) {
                for (int i = 0; i < inputs.length; ++i) {
                    int left = transforms[5*i+1], top = transforms[5*i+2], right = transforms[5*i+3], bottom = transforms[5*i+4];
                    boolean unset = left == 0 && top == 0 && right == 0 && bottom == 0;
                    if (!unset && (left < 0 || top < 0 || right <= left || bottom <= top || right > inputs[i].width || bottom > inputs[i].height))
                        throw new IllegalArgumentException("Camera output crop is outside its input");
                }
            }
            if (renderFailed && window != null) throw new IllegalStateException("The camera compositor has failed");
            Output out = outputs[slot];
            if (window != out.window) {
                EGLSurface target = window != null ? gl.Attach(window, slot == 1) : EGL14.EGL_NO_SURFACE;
                if (out.target != EGL14.EGL_NO_SURFACE) gl.Detach(out.target);
                out.target = target;
                out.window = window;
            }
            out.transforms = transforms;
            out.timestamped = timestamped;
            return null;
        });
    }

    /** The next frame, drawn upright into memory and given to nativeSnapshot. */
    void snapshot(int transform) {
        invoke(() -> {
            if (renderFailed) nativeSnapshot(handle, null, 0, 0);
            else snapshots.add(transform);
            return null;
        });
    }

    private void takeSnapshot(int transform) {
        ByteBuffer pixels = null;
        final boolean turned = transform % 180 != 0;
        final KilnCameraCompositorGl.Input input = inputs[0];
        final int width = turned ? input.height : input.width, height = turned ? input.width : input.height;
        try { pixels = gl.read(inputs, layers, transform, width, height); }
        catch (RuntimeException failure) { Log.e(TAG, "Unable to take a picture of the camera frame", failure); }
        nativeSnapshot(handle, pixels, width, height);
    }

    private void render() {
        if (renderFailed) return;
        try {
            gl.Idle();
            boolean ready = true;
            long stamp = 0;
            for (KilnCameraCompositorGl.Input input : inputs) {
                stamp = input.Update();
                ready &= stamp > 0;
            }
            if (!ready || stamp <= lastInputTime) return;
            lastInputTime = stamp;
            for (int i = 0; i < outputs.length; i++) {
                Output out = outputs[i];
                if (out.target != EGL14.EGL_NO_SURFACE) gl.draw(out.target, inputs, layers, out.transforms, stamp, i == 1 || out.timestamped);
            }
            while (!snapshots.isEmpty()) takeSnapshot(snapshots.remove());
        } catch (RuntimeException failure) {
            renderFailed = true;
            Log.e(TAG, "Unable to render a camera frame", failure);
            for (; !snapshots.isEmpty(); snapshots.remove()) nativeSnapshot(handle, null, 0, 0);
            onError.run();
        }
    }

    private <T> T invoke(Callable<T> action) {
        FutureTask<T> task = new FutureTask<>(action);
        if (!handler.post(task)) throw new IllegalStateException("The camera GL thread is closed");
        boolean interrupted = false;
        try {
            for (;;) {
                try { return task.get(); }
                catch (InterruptedException e) { interrupted = true; }
            }
        } catch (ExecutionException e) {
            if (e.getCause() instanceof RuntimeException) throw (RuntimeException)e.getCause();
            throw new IllegalStateException(e.getCause());
        } finally {
            if (interrupted) Thread.currentThread().interrupt();
        }
    }

    /** Both camera producers must have been detached before releasing their input surfaces. */
    @Override public void close() {
        if (closed) return;
        closed = true;
        try {
            invoke(() -> {
                renderFailed = true;
                if (gl != null) {
                    try {
                        for (Output output : outputs) {
                            if (output.target != EGL14.EGL_NO_SURFACE) gl.Detach(output.target);
                            output.window = null;
                        }
                        for (KilnCameraCompositorGl.Input input : inputs) if (input != null) input.close();
                    } finally { gl.close(); }
                }
                return null;
            });
        } finally { thread.quitSafely(); }
    }
}
