package dev.kiln;

import android.annotation.TargetApi;
import android.content.Context;
import android.graphics.ImageFormat;
import android.graphics.SurfaceTexture;
import android.hardware.HardwareBuffer;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.params.DynamicRangeProfiles;
import android.hardware.camera2.params.OutputConfiguration;
import android.hardware.camera2.params.SessionConfiguration;
import android.media.MediaCodec;
import android.os.Build;
import android.util.Range;
import android.util.Size;
import android.view.SurfaceHolder;
import java.util.ArrayList;

/** Camera2 feature-combination query, with descriptors only: it never opens a camera or creates an output. */
final class KilnCameraSessionQuery {
    private KilnCameraSessionQuery() {}

    static int[] meteringSizes(String id, int fps) {
        final Context context = KilnContent.context();
        final CameraManager manager = context == null ? null : context.getSystemService(CameraManager.class);
        if (manager == null) return null;
        try {
            var camera = manager.getCameraCharacteristics(id);
            var map = camera.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            var sizes = map == null ? null : map.getOutputSizes(ImageFormat.PRIVATE);
            if (sizes == null || sizes.length == 0) return null;
            var dm = context.getResources().getDisplayMetrics();
            long cap = Math.min(640L * 480L, (long) dm.widthPixels * dm.heightPixels);
            Size preferred = null, fallback = null;
            for (Size size : sizes) {
                if (size.getWidth() <= 0 || size.getHeight() <= 0) continue;
                if (moreSuitable(size, fallback, cap)) fallback = size;
                if (fps <= 0) continue;
                long duration = map.getOutputMinFrameDuration(ImageFormat.PRIVATE, size);
                if (duration > 0 && duration <= (1_000_000_000L + fps - 1) / fps && moreSuitable(size, preferred, cap))
                    preferred = size;
            }
            if (fallback == null) return null;
            if (preferred == null || preferred.equals(fallback)) return new int[] { fallback.getWidth(), fallback.getHeight() };
            return new int[] { preferred.getWidth(), preferred.getHeight(), fallback.getWidth(), fallback.getHeight() };
        } catch (CameraAccessException | RuntimeException unavailable) { return null; }
    }

    private static boolean moreSuitable(Size size, Size current, long cap) {
        if (current == null) return true;
        final long next = (long) size.getWidth() * size.getHeight();
        final long old = (long) current.getWidth() * current.getHeight();
        return next <= cap ? old > cap || next > old : old > cap && next < old;
    }

    static int query(String id, long[] streams, String[] physical, boolean highSpeed, int stabilization, int minFps, int maxFps) {
        if (Build.VERSION.SDK_INT < 35) return -1;
        final Context context = KilnContent.context();
        final CameraManager manager = context == null ? null : context.getSystemService(CameraManager.class);
        if (manager == null) return -1;
        try {
            return Api35.query(manager, id, streams, physical, highSpeed, stabilization, minFps, maxFps);
        } catch (CameraAccessException | RuntimeException unavailable) {
            return -1;
        }
    }

    @TargetApi(35)
    private static final class Api35 {
        private static final int FIELDS = 5; // kind, width, height, profile, stream use case

        static int query(CameraManager manager, String id, long[] streams, String[] physical, boolean highSpeed,
                         int stabilization, int minFps, int maxFps) throws CameraAccessException {
            if (physical.length == 0 || streams.length / FIELDS != physical.length || streams.length % FIELDS != 0) return -1;
            if (!manager.isCameraDeviceSetupSupported(id)) return -1;
            final var camera = manager.getCameraCharacteristics(id);
            // Some HALs report the geometry as supported even if they cannot apply this mode.
            if (stabilization > 0 && !contains(camera.get(CameraCharacteristics.CONTROL_AVAILABLE_VIDEO_STABILIZATION_MODES), stabilization))
                return 0;
            if (maxFps > 0 && !highSpeed) {
                var ranges = camera.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES);
                final var wanted = new Range<>(minFps, maxFps);
                if (ranges == null || !java.util.Arrays.asList(ranges).contains(wanted)) return 0;
            }
            final var profiles = camera.get(CameraCharacteristics.REQUEST_AVAILABLE_DYNAMIC_RANGE_PROFILES);
            final var roles = camera.get(CameraCharacteristics.SCALER_AVAILABLE_STREAM_USE_CASES);
            final var routes = camera.getPhysicalCameraIds();
            final var outputs = new ArrayList<OutputConfiguration>(physical.length);
            boolean recording = false;
            for (int i = 0; i < physical.length; ++i) {
                final int p = FIELDS * i, kind = (int) streams[p];
                final Size size = new Size((int) streams[p + 1], (int) streams[p + 2]);
                final long profile = streams[p + 3], role = streams[p + 4];
                final String sensor = physical[i];
                if (profile != DynamicRangeProfiles.STANDARD && (profiles == null || !profiles.getSupportedProfiles().contains(profile))) return 0;
                if (role != 0 && !contains(roles, role)) return 0;
                if (KilnCameraHlgStabilizationQuirk.rejects(stabilization, profile, size.getWidth(), size.getHeight())) return 0;
                if (sensor != null && !routes.contains(sensor)) return 0;
                boolean copied = false;
                if (kind == 9) {
                    copied = KilnCameraProcessingQuirk.enabled();
                    for (int other = 0; !highSpeed && other < physical.length && !copied; ++other) {
                        final int q = FIELDS * other, with = (int) streams[q];
                        if (with == 0 || with == 2 || with == 3 || with == 8 || with == 10)   // previews and analysis
                            copied = KilnCameraProcessingQuirk.hdrNeedsCopy(profile, size, new Size((int) streams[q + 1], (int) streams[q + 2]));
                    }
                }
                final OutputConfiguration output = output(kind, size, copied);
                if (output == null) return -1;
                if (profile != DynamicRangeProfiles.STANDARD) output.setDynamicRangeProfile(KilnCameraDolbyVisionQuirk.streamProfile(profile, profiles));
                if (role != 0) output.setStreamUseCase(role);
                if (sensor != null) output.setPhysicalCameraId(sensor);
                outputs.add(output);
                recording |= kind == 1 || kind == 9 || kind == 11;
            }
            final var setup = manager.getCameraDeviceSetup(id);
            final var configuration = new SessionConfiguration(highSpeed ? SessionConfiguration.SESSION_HIGH_SPEED
                                                                          : SessionConfiguration.SESSION_REGULAR, outputs);
            if (stabilization >= 0 || maxFps > 0) {
                final var builder = setup.createCaptureRequest(recording ? CameraDevice.TEMPLATE_RECORD : CameraDevice.TEMPLATE_PREVIEW);
                if (stabilization >= 0) builder.set(CaptureRequest.CONTROL_VIDEO_STABILIZATION_MODE, stabilization);
                if (maxFps > 0) builder.set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, new Range<>(minFps, maxFps));
                configuration.setSessionParameters(builder.build());
            }
            return setup.isSessionConfigurationSupported(configuration) ? 1 : 0;
        }

        private static OutputConfiguration output(int kind, Size size, boolean copied) {
            switch (kind) {
                case 0: return new OutputConfiguration(size, SurfaceHolder.class);
                case 1: return new OutputConfiguration(size, MediaCodec.class);
                case 10: // Preview effect.
                case 11: return new OutputConfiguration(size, SurfaceTexture.class); // Video effect.
                case 9: return copied ? new OutputConfiguration(size, SurfaceTexture.class)
                        : new OutputConfiguration(size, MediaCodec.class);
                case 2: return new OutputConfiguration(ImageFormat.YUV_420_888, size);
                case 8: // Embedded preview is backed by a GPU-sampled PRIVATE ImageReader.
                case 3: return new OutputConfiguration(ImageFormat.PRIVATE, size, HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE);
                case 4: return new OutputConfiguration(ImageFormat.JPEG, size);
                case 5: return new OutputConfiguration(ImageFormat.JPEG_R, size);
                case 6: return new OutputConfiguration(ImageFormat.RAW_SENSOR, size);
                case 7: return new OutputConfiguration(ImageFormat.YCBCR_P010, size);
                default: return null;
            }
        }

        private static boolean contains(int[] values, int value) {
            if (values != null) for (int v : values) if (v == value) return true;
            return false;
        }

        private static boolean contains(long[] values, long value) {
            if (values != null) for (long v : values) if (v == value) return true;
            return false;
        }
    }
}
