package dev.kiln;

import android.graphics.SurfaceTexture;
import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLExt;
import android.opengl.EGLSurface;
import android.opengl.GLES11Ext;
import android.opengl.GLES20;
import android.opengl.Matrix;
import android.os.Build;
import android.view.Surface;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;

/** EGL and shader state belonging to the camera processor's GL thread. */
final class KilnCameraCompositorGl implements AutoCloseable {
    private static final int EXTERNAL = GLES11Ext.GL_TEXTURE_EXTERNAL_OES;
    private static final int RECORDABLE_ANDROID = 0x3142;
    private static final int[] END = {EGL14.EGL_NONE};
    private static final String VERTEX =
            "attribute vec2 aPosition;\n"
            + "uniform vec4 uPlacement;\n"
            + "uniform mat4 uTexture;\n"
            + "varying mediump vec2 vLocal;\n"
            + "varying mediump vec2 vUv;\n"
            + "void main() {\n"
            + "  gl_Position = vec4(aPosition * uPlacement.xy + uPlacement.zw, 0.0, 1.0);\n"
            + "  vLocal = aPosition;\n"
            + "  vUv = (uTexture * vec4(aPosition * 0.5 + 0.5, 0.0, 1.0)).xy;\n"
            + "}\n";
    private static final String FRAGMENT =
            "#extension GL_OES_EGL_image_external : require\n"
            + "precision mediump float;\n"
            + "uniform samplerExternalOES uImage;\n"
            + "uniform vec2 uHalfSize;\n"
            + "uniform vec3 uStyle;\n" // opacity, radius, border width in normalized frame units
            + "uniform vec4 uBorder;\n"
            + "varying mediump vec2 vLocal;\n"
            + "varying mediump vec2 vUv;\n"
            + "void main() {\n"
            + "  vec2 q = abs(vLocal) * uHalfSize - uHalfSize + uStyle.y;\n"
            + "  float edge = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - uStyle.y;\n"
            + "  if (edge > 0.0) discard;\n"
            + "  vec3 rgb = texture2D(uImage, vUv).rgb;\n"
            + "  if (edge > -uStyle.z) rgb = mix(rgb, uBorder.rgb, uBorder.a);\n"
            + "  gl_FragColor = vec4(rgb * uStyle.x, uStyle.x);\n"
            + "}\n";

    static final class Input implements AutoCloseable {
        final int width, height, texture;
        final SurfaceTexture source;
        final Surface surface;
        final float[] matrix = new float[16];

        Input(int width, int height) {
            this.width = width;
            this.height = height;
            int[] name = new int[1];
            GLES20.glGenTextures(1, name, 0);
            texture = name[0];
            GLES20.glBindTexture(EXTERNAL, texture);
            GLES20.glTexParameteri(EXTERNAL, GLES20.GL_TEXTURE_MIN_FILTER, GLES20.GL_LINEAR);
            GLES20.glTexParameteri(EXTERNAL, GLES20.GL_TEXTURE_MAG_FILTER, GLES20.GL_LINEAR);
            GLES20.glTexParameteri(EXTERNAL, GLES20.GL_TEXTURE_WRAP_S, GLES20.GL_CLAMP_TO_EDGE);
            GLES20.glTexParameteri(EXTERNAL, GLES20.GL_TEXTURE_WRAP_T, GLES20.GL_CLAMP_TO_EDGE);
            SurfaceTexture created = null;
            try {
                created = new SurfaceTexture(texture);
                created.setDefaultBufferSize(width, height);
                surface = new Surface(created);
                source = created;
            } catch (RuntimeException e) {
                if (created != null) created.release();
                GLES20.glDeleteTextures(1, name, 0);
                throw e;
            }
        }

        long Update() {
            source.updateTexImage();
            source.getTransformMatrix(matrix);
            keepCropAndGlFlip(matrix);
            return source.getTimestamp();
        }

        @Override public void close() {
            source.setOnFrameAvailableListener(null);
            surface.release();
            source.release();
            GLES20.glDeleteTextures(1, new int[]{texture}, 0);
        }
    }

    static void keepCropAndGlFlip(float[] matrix) {
        // GLConsumer's matrix combines a native-window quarter-turn and mirror with the
        // actual buffer crop and the final Y flip for GL. Keep the latter two; each output
        // then applies its own sensor-relative rotation and mirroring exactly once.
        final float x = matrix[12] + Math.min(0f, matrix[0]) + Math.min(0f, matrix[4]);
        final float y = matrix[13] + Math.max(0f, matrix[1]) + Math.max(0f, matrix[5]);
        matrix[0] = Math.abs(matrix[0]) + Math.abs(matrix[4]);
        matrix[5] = -(Math.abs(matrix[1]) + Math.abs(matrix[5]));
        matrix[1] = 0f;
        matrix[4] = 0f;
        matrix[12] = x;
        matrix[13] = y;
    }

    /** The placement is in NDC (positive y is up), and rotation/mirror are per output. */
    static final class Layer {
        float sx = 1, sy = 1, x, y, opacity = 1, radius, border;
        int color = 0xffffffff, z;
    }

    // Android's last eglTerminate can race a concurrent eglInitialize while libEGL
    // is still tearing down the driver. Vulkan doesn't hold a default EGL display reference.
    private static EGLDisplay processDisplay = EGL14.EGL_NO_DISPLAY;

    private static synchronized EGLDisplay acquireDisplay() {
        if (processDisplay.equals(EGL14.EGL_NO_DISPLAY)) {
            EGLDisplay candidate = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
            int[] version = new int[2];
            check(!candidate.equals(EGL14.EGL_NO_DISPLAY) && EGL14.eglInitialize(candidate, version, 0, version, 1), "pin EGL display");
            processDisplay = candidate; // One intentional process-lifetime reference.
        }
        int[] version = new int[2];
        check(EGL14.eglInitialize(processDisplay, version, 0, version, 1), "initialize EGL");
        return processDisplay;
    }

    private EGLDisplay display = EGL14.EGL_NO_DISPLAY;
    private EGLConfig config;
    private EGLContext context = EGL14.EGL_NO_CONTEXT;
    private EGLSurface idle = EGL14.EGL_NO_SURFACE;
    private int program, position, placement, textureMatrix, image, halfSize, style, borderColor;
    private final float[] outputToInput = new float[16];
    private final float[] combined = new float[16];
    private final FloatBuffer vertices = ByteBuffer.allocateDirect(8 * Float.BYTES)
            .order(ByteOrder.nativeOrder()).asFloatBuffer();
    private final int[] extent = new int[2];

    private final long tenBitProfile;
    private int fullRange = -1;

    KilnCameraCompositorGl(long tenBitProfile) {
        this.tenBitProfile = tenBitProfile;
        final boolean hdr = tenBitProfile != 0;
        try {
            // Publish the instance handle only after acquiring its own reference. A failed
            // initialize must not make close() terminate a reference held by another owner.
            display = acquireDisplay();
            final int[] attributes;
            if (hdr) {
                if (Build.VERSION.SDK_INT < 33) throw new IllegalStateException("HDR recording requires API 33");
                attributes = KilnCameraHdrProcessor.config();
            } else attributes = new int[]{
                EGL14.EGL_RED_SIZE, 8, EGL14.EGL_GREEN_SIZE, 8, EGL14.EGL_BLUE_SIZE, 8,
                EGL14.EGL_SURFACE_TYPE, EGL14.EGL_WINDOW_BIT | EGL14.EGL_PBUFFER_BIT,
                EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT,
                RECORDABLE_ANDROID, 1, EGL14.EGL_NONE
            };
            EGLConfig[] configs = new EGLConfig[1];
            int[] count = new int[1];
            check(EGL14.eglChooseConfig(display, attributes, 0, configs, 0, 1, count, 0) && count[0] != 0,
                    "select a recordable EGL configuration");
            config = configs[0];
            context = EGL14.eglCreateContext(display, config, EGL14.EGL_NO_CONTEXT,
                    new int[]{EGL14.EGL_CONTEXT_CLIENT_VERSION, hdr ? 3 : 2, EGL14.EGL_NONE}, 0);
            check(context != EGL14.EGL_NO_CONTEXT, "create EGL context");
            idle = EGL14.eglCreatePbufferSurface(display, config,
                    new int[]{EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE}, 0);
            check(idle != EGL14.EGL_NO_SURFACE, "create EGL pbuffer");
            Idle();
            program = GLES20.glCreateProgram();
            // The HDR program requires GL_EXT_YUV_target. Never use the eight-bit
            // RGB program if the driver cannot compile or link the YUV shader.
            addShader(GLES20.GL_VERTEX_SHADER, hdr ? KilnCameraHdrProcessor.VERTEX : VERTEX);
            addShader(GLES20.GL_FRAGMENT_SHADER, hdr ? KilnCameraHdrProcessor.FRAGMENT : FRAGMENT);
            GLES20.glLinkProgram(program);
            GLES20.glGetProgramiv(program, GLES20.GL_LINK_STATUS, count, 0);
            if (count[0] == 0) throw new IllegalStateException(GLES20.glGetProgramInfoLog(program));
            if (hdr) {
                fullRange = GLES20.glGetUniformLocation(program, "uFullRange");
                check(fullRange >= 0, "locate HDR color range uniform");
            }
            position = GLES20.glGetAttribLocation(program, "aPosition");
            placement = GLES20.glGetUniformLocation(program, "uPlacement");
            textureMatrix = GLES20.glGetUniformLocation(program, "uTexture");
            image = GLES20.glGetUniformLocation(program, "uImage");
            halfSize = GLES20.glGetUniformLocation(program, "uHalfSize");
            style = GLES20.glGetUniformLocation(program, "uStyle");
            borderColor = GLES20.glGetUniformLocation(program, "uBorder");
            vertices.put(new float[]{-1, -1, 1, -1, -1, 1, 1, 1}).position(0);
        } catch (RuntimeException e) {
            close();
            throw e;
        }
    }

    private void addShader(int type, String source) {
        int shader = GLES20.glCreateShader(type);
        try {
            GLES20.glShaderSource(shader, source);
            GLES20.glCompileShader(shader);
            int[] status = new int[1];
            GLES20.glGetShaderiv(shader, GLES20.GL_COMPILE_STATUS, status, 0);
            if (status[0] == 0) throw new IllegalStateException(GLES20.glGetShaderInfoLog(shader));
            GLES20.glAttachShader(program, shader);
        } finally {
            GLES20.glDeleteShader(shader);
        }
    }

    private static void check(boolean success, String operation) {
        if (!success) throw new IllegalStateException("Cannot " + operation + ": EGL 0x" + Integer.toHexString(EGL14.eglGetError()));
    }

    void Idle() { makeCurrent(idle); }

    private void makeCurrent(EGLSurface target) {
        check(EGL14.eglMakeCurrent(display, target, target, context), "make EGL target current");
    }

    EGLSurface Attach(Surface window, boolean encoder) {
        // A tagged EGL window would override MediaCodec's limited YUV range with full range.
        final int[] windowAttributes = encoder || tenBitProfile == 0 ? END :
            KilnCameraHdrProcessor.window(tenBitProfile, EGL14.eglQueryString(display, EGL14.EGL_EXTENSIONS));
        EGLSurface target = EGL14.eglCreateWindowSurface(display, config, window, windowAttributes, 0);
        check(target != EGL14.EGL_NO_SURFACE, "create EGL output surface");
        return target;
    }

    void Detach(EGLSurface target) {
        Idle();
        EGL14.eglDestroySurface(display, target);
    }

    void draw(EGLSurface target, Input[] inputs, Layer[] layers, int[] transforms, long stamp, boolean encoder) {
        makeCurrent(target);
        check(EGL14.eglQuerySurface(display, target, EGL14.EGL_WIDTH, extent, 0)
                && EGL14.eglQuerySurface(display, target, EGL14.EGL_HEIGHT, extent, 1), "query EGL output size");
        if (extent[0] <= 0 || extent[1] <= 0) return;
        drawLayers(inputs, layers, transforms);
        if (encoder) check(EGLExt.eglPresentationTimeANDROID(display, target, stamp), "set camera frame timestamp");
        check(EGL14.eglSwapBuffers(display, target), "publish camera frame");
    }

    /** The current frame as RGBA rows from the bottom up. */
    ByteBuffer read(Input[] inputs, Layer[] layers, int transform, int width, int height) {
        Idle();
        final int[] names = new int[2];
        GLES20.glGenTextures(1, names, 0);
        GLES20.glGenFramebuffers(1, names, 1);
        try {
            GLES20.glActiveTexture(GLES20.GL_TEXTURE0);
            GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, names[0]);
            GLES20.glTexImage2D(GLES20.GL_TEXTURE_2D, 0, GLES20.GL_RGBA, width, height, 0, GLES20.GL_RGBA, GLES20.GL_UNSIGNED_BYTE, null);
            GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MIN_FILTER, GLES20.GL_LINEAR);
            GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, 0);
            GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, names[1]);
            GLES20.glFramebufferTexture2D(GLES20.GL_FRAMEBUFFER, GLES20.GL_COLOR_ATTACHMENT0, GLES20.GL_TEXTURE_2D, names[0], 0);
            if (GLES20.glCheckFramebufferStatus(GLES20.GL_FRAMEBUFFER) != GLES20.GL_FRAMEBUFFER_COMPLETE)
                throw new IllegalStateException("Cannot draw a camera picture of " + width + "x" + height);
            extent[0] = width;
            extent[1] = height;
            final int[] transforms = inputs.length == 1 ? new int[]{transform} : new int[]{transform, transform};
            drawLayers(inputs, layers, transforms);
            final ByteBuffer pixels = ByteBuffer.allocateDirect(width * height * 4);
            GLES20.glReadPixels(0, 0, width, height, GLES20.GL_RGBA, GLES20.GL_UNSIGNED_BYTE, pixels);
            final int error = GLES20.glGetError();
            if (error != GLES20.GL_NO_ERROR) throw new IllegalStateException("Cannot read a camera picture: GL 0x" + Integer.toHexString(error));
            return pixels;
        } finally {
            GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, 0);
            GLES20.glDeleteFramebuffers(1, names, 1);
            GLES20.glDeleteTextures(1, names, 0);
        }
    }

    /** One input filling a framebuffer, as the camera made it. */
    void copy(Input input, int framebuffer, int width, int height) {
        GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, framebuffer);
        extent[0] = width;
        extent[1] = height;
        drawLayers(new Input[]{input}, new Layer[]{new Layer()}, new int[]{0});
        GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, 0);
    }

    void Begin(EGLSurface target) { makeCurrent(target); }

    void Publish(EGLSurface target, long stamp) {
        check(EGLExt.eglPresentationTimeANDROID(display, target, stamp), "set camera frame timestamp");
        check(EGL14.eglSwapBuffers(display, target), "publish camera frame");
    }

    private void drawLayers(Input[] inputs, Layer[] layers, int[] transforms) {
        GLES20.glViewport(0, 0, extent[0], extent[1]);
        GLES20.glClearColor(0, 0, 0, 1);
        GLES20.glClear(GLES20.GL_COLOR_BUFFER_BIT);
        GLES20.glEnable(GLES20.GL_BLEND);
        GLES20.glBlendFunc(GLES20.GL_ONE, GLES20.GL_ONE_MINUS_SRC_ALPHA);
        GLES20.glUseProgram(program);
        GLES20.glVertexAttribPointer(position, 2, GLES20.GL_FLOAT, false, 0, vertices);
        GLES20.glEnableVertexAttribArray(position);
        GLES20.glActiveTexture(GLES20.GL_TEXTURE0);
        GLES20.glUniform1i(image, 0);
        final int first = inputs.length == 2 && layers[1].z < layers[0].z ? 1 : 0;
        final int stride = transforms.length == inputs.length ? 1 : 5;
        drawLayer(inputs[first], layers[first], transforms, first * stride, stride);
        if (inputs.length == 2) drawLayer(inputs[1 - first], layers[1 - first], transforms, (1 - first) * stride, stride);
    }

    private void drawLayer(Input input, Layer layer, int[] transforms, int take, int stride) {
        final int rotation = Math.floorMod(transforms[take], 360);
        final int mirrorFlags = transforms[take] / 360;
        final float mirrorX = (mirrorFlags & 1) == 0 ? 1 : -1;
        final float mirrorY = (mirrorFlags & 2) == 0 ? 1 : -1;
        int left = 0, bottom = input.height, width = input.width, height = input.height;
        if (stride == 5 && transforms[take + 3] > transforms[take + 1] && transforms[take + 4] > transforms[take + 2]) {
            left = transforms[take + 1];
            bottom = transforms[take + 4];
            width = transforms[take + 3] - left;
            height = bottom - transforms[take + 2];
        }
        final float w = extent[0] * Math.abs(layer.sx), h = extent[1] * Math.abs(layer.sy);
        if (w <= 0 || h <= 0 || layer.opacity <= 0) return;
        final float shortSide = Math.min(w, h);
        // Crop in the rotated input's axes, then map back to the source buffer.
        boolean quarterTurn = rotation % 180 != 0;
        float sourceAspect = quarterTurn ? (float)height / width : (float)width / height;
        float destAspect = w / h;
        Matrix.setIdentityM(outputToInput, 0);
        // Shader positions are bottom-left, Camera2 crop rectangles are top-left. The
        // SurfaceTexture matrix subsequently applies its own GL Y flip and HAL buffer crop.
        if (left != 0 || bottom != input.height || width != input.width || height != input.height) {
            Matrix.translateM(outputToInput, 0, (float)left / input.width, 1f - (float)bottom / input.height, 0);
            Matrix.scaleM(outputToInput, 0, (float)width / input.width, (float)height / input.height, 1);
        }
        Matrix.translateM(outputToInput, 0, .5f, .5f, 0);
        Matrix.rotateM(outputToInput, 0, rotation, 0, 0, 1);
        Matrix.scaleM(outputToInput, 0, Math.min(1, destAspect / sourceAspect) * mirrorX,
                Math.min(1, sourceAspect / destAspect) * mirrorY, 1);
        Matrix.translateM(outputToInput, 0, -.5f, -.5f, 0);
        Matrix.multiplyMM(combined, 0, input.matrix, 0, outputToInput, 0);
        if (fullRange >= 0 && Build.VERSION.SDK_INT >= 33)
            GLES20.glUniform1i(fullRange, KilnCameraHdrProcessor.fullRange(input.source) ? 1 : 0);
        GLES20.glBindTexture(EXTERNAL, input.texture);
        GLES20.glUniformMatrix4fv(textureMatrix, 1, false, combined, 0);
        GLES20.glUniform4f(placement, layer.sx, layer.sy, layer.x, layer.y);
        GLES20.glUniform2f(halfSize, w / shortSide, h / shortSide);
        GLES20.glUniform3f(style, layer.opacity, layer.radius, layer.border);
        int color = layer.color;
        GLES20.glUniform4f(borderColor, ((color >>> 16) & 255) / 255f, ((color >>> 8) & 255) / 255f,
                (color & 255) / 255f, (color >>> 24) / 255f);
        GLES20.glDrawArrays(GLES20.GL_TRIANGLE_STRIP, 0, 4);
        if (fullRange >= 0 && GLES20.glGetError() != GLES20.GL_NO_ERROR)
            throw new IllegalStateException("Cannot sample HDR camera input");
    }

    @Override public void close() {
        if (display.equals(EGL14.EGL_NO_DISPLAY)) return;
        if (program != 0) GLES20.glDeleteProgram(program);
        EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
        if (idle != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(display, idle);
        if (context != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(display, context);
        EGL14.eglTerminate(display);
        EGL14.eglReleaseThread();
        display = EGL14.EGL_NO_DISPLAY;
    }
}
