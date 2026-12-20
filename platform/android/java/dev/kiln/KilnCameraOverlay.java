package dev.kiln;

import android.opengl.EGLSurface;
import android.opengl.GLES20;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.Log;
import android.view.Surface;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.concurrent.CountDownLatch;

/** OverlayEffect's frames: kept in textures until they are drawn with the app's overlay on top. */
final class KilnCameraOverlay {
    private static final String TAG = "KilnCameraOverlay";
    // Frames that can wait for the app's drawing besides those in its queue.
    private static final int IN_FLIGHT = 3;
    private static final String VERTEX =
            "attribute vec2 aPosition;\n"
            + "uniform float uFlip;\n"
            + "varying mediump vec2 vUv;\n"
            + "void main() {\n"
            + "  gl_Position = vec4(aPosition, 0.0, 1.0);\n"
            + "  vUv = vec2(aPosition.x, aPosition.y * uFlip) * 0.5 + 0.5;\n"
            + "}\n";
    private static final String FRAGMENT =
            "precision mediump float;\n"
            + "uniform sampler2D uImage;\n"
            + "varying mediump vec2 vUv;\n"
            + "void main() { gl_FragColor = texture2D(uImage, vUv); }\n";

    private static final class Frame {
        int texture, framebuffer, ask;
        long stamp;
    }

    private final HandlerThread thread = new HandlerThread(TAG);
    private final Handler handler;
    private final long handle;
    private final int width, height, queueDepth;
    private final ArrayList<Frame> all = new ArrayList<>();
    private final ArrayDeque<Frame> free = new ArrayDeque<>(), queued = new ArrayDeque<>(), asked = new ArrayDeque<>();
    private final FloatBuffer vertices = ByteBuffer.allocateDirect(8 * Float.BYTES).order(ByteOrder.nativeOrder()).asFloatBuffer();
    private KilnCameraCompositorGl gl;
    private KilnCameraCompositorGl.Input input;
    private Surface inputWindow, outputWindow;
    private EGLSurface target;
    private int program, position, flip, image, overlay, nextAsk;
    private boolean hasOverlay, asks, closed;

    /** On the main thread's behalf; ask 0: no frame for this call. */
    private static native void nativeFrame(long handle, long stamp, int ask, int call);

    KilnCameraOverlay(Surface output, int width, int height, int queueDepth, long handle) {
        this.width = width;
        this.height = height;
        this.queueDepth = queueDepth;
        this.handle = handle;
        outputWindow = output;
        thread.start();
        handler = new Handler(thread.getLooper());
        final RuntimeException[] failure = new RuntimeException[1];
        run(() -> {
            try { create(output); }
            catch (RuntimeException e) { failure[0] = e; }
        });
        if (failure[0] != null) {
            close();
            throw failure[0];
        }
    }

    Surface input() { return inputWindow; }

    private void create(Surface output) {
        gl = new KilnCameraCompositorGl(0);
        input = new KilnCameraCompositorGl.Input(width, height);
        inputWindow = input.surface;
        target = gl.Attach(output, false);
        program = GLES20.glCreateProgram();
        for (int type : new int[]{GLES20.GL_VERTEX_SHADER, GLES20.GL_FRAGMENT_SHADER}) {
            final int shader = GLES20.glCreateShader(type);
            GLES20.glShaderSource(shader, type == GLES20.GL_VERTEX_SHADER ? VERTEX : FRAGMENT);
            GLES20.glCompileShader(shader);
            GLES20.glAttachShader(program, shader);
            GLES20.glDeleteShader(shader);
        }
        GLES20.glLinkProgram(program);
        final int[] linked = new int[1];
        GLES20.glGetProgramiv(program, GLES20.GL_LINK_STATUS, linked, 0);
        if (linked[0] == 0) throw new IllegalStateException(GLES20.glGetProgramInfoLog(program));
        position = GLES20.glGetAttribLocation(program, "aPosition");
        flip = GLES20.glGetUniformLocation(program, "uFlip");
        image = GLES20.glGetUniformLocation(program, "uImage");
        vertices.put(new float[]{-1, -1, 1, -1, -1, 1, 1, 1}).position(0);
        overlay = texture();
        for (int i = 0; i < queueDepth + IN_FLIGHT; i++) {
            final Frame frame = new Frame();
            frame.texture = texture();
            GLES20.glTexImage2D(GLES20.GL_TEXTURE_2D, 0, GLES20.GL_RGBA, width, height, 0, GLES20.GL_RGBA, GLES20.GL_UNSIGNED_BYTE, null);
            final int[] name = new int[1];
            GLES20.glGenFramebuffers(1, name, 0);
            frame.framebuffer = name[0];
            GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, frame.framebuffer);
            GLES20.glFramebufferTexture2D(GLES20.GL_FRAMEBUFFER, GLES20.GL_COLOR_ATTACHMENT0, GLES20.GL_TEXTURE_2D, frame.texture, 0);
            final boolean complete = GLES20.glCheckFramebufferStatus(GLES20.GL_FRAMEBUFFER) == GLES20.GL_FRAMEBUFFER_COMPLETE;
            GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, 0);
            all.add(frame);
            if (!complete) throw new IllegalStateException("Cannot keep camera frames of " + width + "x" + height);
            free.add(frame);
        }
        input.source.setOnFrameAvailableListener(source -> frameAvailable(), handler);
    }

    private static int texture() {
        final int[] name = new int[1];
        GLES20.glGenTextures(1, name, 0);
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, name[0]);
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MIN_FILTER, GLES20.GL_LINEAR);
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MAG_FILTER, GLES20.GL_LINEAR);
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_WRAP_S, GLES20.GL_CLAMP_TO_EDGE);
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_WRAP_T, GLES20.GL_CLAMP_TO_EDGE);
        return name[0];
    }

    void setAsks(boolean value) { handler.post(() -> asks = value); }

    private void frameAvailable() {
        if (closed) return;
        guarded(() -> {
            gl.Idle();
            final long stamp = input.Update();
            if (free.isEmpty()) return;   // the app is behind: this frame is skipped
            final Frame frame = free.remove();
            gl.copy(input, frame.framebuffer, width, height);
            frame.stamp = stamp;
            queued.add(frame);
            while (queued.size() > queueDepth) ask(queued.remove(), 0);
        });
    }

    private void ask(Frame frame, int call) {
        if (!asks && call == 0) {
            draw(frame);
            return;
        }
        frame.ask = ++nextAsk;
        asked.add(frame);
        nativeFrame(handle, frame.stamp, frame.ask, call);
    }

    /** `pixels` is the new overlay, from the top row down, or null to keep the last. */
    void answer(int ask, boolean render, ByteBuffer pixels, int overlayWidth, int overlayHeight) {
        run(() -> guarded(() -> {
            if (closed) return;
            Frame frame = null;
            for (Frame waiting : asked) if (waiting.ask == ask) frame = waiting;
            if (frame == null) return;
            asked.remove(frame);
            if (pixels != null) {
                gl.Idle();
                GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, overlay);
                GLES20.glTexImage2D(GLES20.GL_TEXTURE_2D, 0, GLES20.GL_RGBA, overlayWidth, overlayHeight, 0,
                        GLES20.GL_RGBA, GLES20.GL_UNSIGNED_BYTE, pixels);
                hasOverlay = true;
            }
            if (render) draw(frame);
            else free.add(frame);
        }));
    }

    void drawFrame(long stamp, int call) {
        handler.post(() -> guarded(() -> {
            if (closed) return;
            while (!queued.isEmpty() && queued.peek().stamp < stamp) free.add(queued.remove());
            if (!queued.isEmpty() && queued.peek().stamp == stamp) ask(queued.remove(), call);
            else nativeFrame(handle, stamp, 0, call);
        }));
    }

    private void draw(Frame frame) {
        free.add(frame);   // reused only after this, on the same thread
        gl.Begin(target);
        GLES20.glViewport(0, 0, width, height);
        GLES20.glUseProgram(program);
        GLES20.glVertexAttribPointer(position, 2, GLES20.GL_FLOAT, false, 0, vertices);
        GLES20.glEnableVertexAttribArray(position);
        GLES20.glActiveTexture(GLES20.GL_TEXTURE0);
        GLES20.glUniform1i(image, 0);
        GLES20.glDisable(GLES20.GL_BLEND);
        layer(frame.texture, 1);
        if (hasOverlay) {
            GLES20.glEnable(GLES20.GL_BLEND);
            GLES20.glBlendFunc(GLES20.GL_ONE, GLES20.GL_ONE_MINUS_SRC_ALPHA);
            layer(overlay, -1);
        }
        gl.Publish(target, frame.stamp);
        gl.Idle();
    }

    private void layer(int texture, float direction) {
        GLES20.glUniform1f(flip, direction);
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, texture);
        GLES20.glDrawArrays(GLES20.GL_TRIANGLE_STRIP, 0, 4);
    }

    private void guarded(Runnable work) {
        try { work.run(); }
        catch (RuntimeException failure) { Log.e(TAG, "Unable to draw over a camera frame", failure); }
    }

    // On the GL thread, finished when this returns.
    private void run(Runnable work) {
        final CountDownLatch done = new CountDownLatch(1);
        if (!handler.post(() -> { try { work.run(); } finally { done.countDown(); } })) return;
        boolean interrupted = false;
        for (;;) {
            try { done.await(); break; }
            catch (InterruptedException e) { interrupted = true; }
        }
        if (interrupted) Thread.currentThread().interrupt();
    }

    void close() {
        run(() -> {
            if (closed) return;
            closed = true;
            guarded(() -> {
                if (gl == null) return;
                gl.Idle();
                for (Frame frame : all) {
                    GLES20.glDeleteFramebuffers(1, new int[]{frame.framebuffer}, 0);
                    GLES20.glDeleteTextures(1, new int[]{frame.texture}, 0);
                }
                GLES20.glDeleteTextures(1, new int[]{overlay}, 0);
                GLES20.glDeleteProgram(program);
                if (target != null) gl.Detach(target);
                if (input != null) input.close();
            });
            if (gl != null) guarded(gl::close);
            outputWindow.release();
        });
        thread.quitSafely();
    }
}
