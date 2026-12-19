package dev.kiln;

import android.annotation.SuppressLint;
import android.annotation.TargetApi;
import android.graphics.SurfaceTexture;
import android.hardware.DataSpace;
import android.hardware.camera2.params.DynamicRangeProfiles;
import android.opengl.EGL14;
import android.opengl.EGLExt;
import java.util.Arrays;

/** Ten-bit Camera2 input for a single encoder. Keep the transfer function encoded throughout. */
@TargetApi(33)
final class KilnCameraHdrProcessor {
    private KilnCameraHdrProcessor() { }

    // CameraX OpenGlRenderer: EGL_RECORDABLE_ANDROID must not be required for the
    // ten-bit configuration on older Samsung drivers. The codec window is tested at attach.
    static int[] config() {
        return new int[]{
            EGL14.EGL_RED_SIZE, 10, EGL14.EGL_GREEN_SIZE, 10, EGL14.EGL_BLUE_SIZE, 10, EGL14.EGL_ALPHA_SIZE, 2,
            EGL14.EGL_SURFACE_TYPE, EGL14.EGL_WINDOW_BIT | EGL14.EGL_PBUFFER_BIT,
            EGL14.EGL_RENDERABLE_TYPE, EGLExt.EGL_OPENGL_ES3_BIT_KHR, EGL14.EGL_NONE
        };
    }

    static int[] window(long profile, String extensions) {
        boolean pq = profile == DynamicRangeProfiles.HDR10 || profile == DynamicRangeProfiles.HDR10_PLUS;
        String extension = pq ? "EGL_EXT_gl_colorspace_bt2020_pq" : "EGL_EXT_gl_colorspace_bt2020_hlg";
        if (extensions == null || !Arrays.asList(extensions.split(" ")).contains(extension))
            throw new IllegalStateException("Missing HDR window colorspace: " + extension);
        // EGL_GL_COLORSPACE_KHR and EGL_GL_COLORSPACE_BT2020_{PQ,HLG}_EXT.
        return new int[]{0x309D, pq ? 0x3340 : 0x3540, EGL14.EGL_NONE};
    }

    @SuppressLint("WrongConstant")   // a camera's dataspace need not be one of the named combinations
    static boolean fullRange(SurfaceTexture input) {
        return DataSpace.getRange(input.getDataSpace()) == DataSpace.RANGE_FULL;
    }

    static final String VERTEX =
        "#version 300 es\n"
        + "in vec2 aPosition;\n"
        + "uniform mat4 uTexture;\n"
        + "out vec2 vUv;\n"
        + "void main() {\n"
        + "  gl_Position = vec4(aPosition, 0.0, 1.0);\n"
        + "  vUv = (uTexture * vec4(aPosition * 0.5 + 0.5, 0.0, 1.0)).xy;\n"
        + "}\n";

    // CameraX ShaderProviders: external OES RGB conversion is not guaranteed to use
    // BT.2020. Sample raw YUV instead and apply the full/limited matrix for this frame.
    static final String FRAGMENT =
        "#version 300 es\n"
        + "#extension GL_EXT_YUV_target : require\n"
        + "precision highp float;\n"
        + "uniform highp __samplerExternal2DY2YEXT uImage;\n"
        + "uniform bool uFullRange;\n"
        + "in vec2 vUv;\n"
        + "out vec4 outColor;\n"
        + "void main() {\n"
        + "  vec3 yuv = texture(uImage, vUv).xyz - vec3(uFullRange ? 0.0 : 0.0625, 0.5, 0.5);\n"
        + "  mat3 conversion = uFullRange\n"
        + "      ? mat3(1.0, 1.0, 1.0, 0.0, -0.1646, 1.8814, 1.4746, -0.5714, 0.0)\n"
        + "      : mat3(1.1689, 1.1689, 1.1689, 0.0, -0.1881, 2.1502, 1.6853, -0.6530, 0.0);\n"
        + "  outColor = vec4(clamp(conversion * yuv, 0.0, 1.0), 1.0);\n"
        + "}\n";
}
