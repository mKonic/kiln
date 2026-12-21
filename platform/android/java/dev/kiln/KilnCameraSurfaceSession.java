package dev.kiln;

import android.annotation.SuppressLint;
import android.annotation.TargetApi;
import android.content.Context;
import android.hardware.camera2.CameraAccessException;
import android.hardware.display.DisplayManager;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraConstrainedHighSpeedCaptureSession;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureFailure;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.CaptureResult;
import android.hardware.camera2.TotalCaptureResult;
import android.hardware.camera2.params.DynamicRangeProfiles;
import android.hardware.camera2.params.OutputConfiguration;
import android.hardware.camera2.params.InputConfiguration;
import android.graphics.ImageFormat;
import android.hardware.camera2.params.SessionConfiguration;
import android.media.CamcorderProfile;
import android.media.MediaRecorder;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.util.Range;
import android.util.Size;
import android.view.Surface;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.IdentityHashMap;
import java.util.List;
import java.util.Set;
import java.util.concurrent.Executor;

/** Owns Camera2 surface sessions: regular Preview, constrained capture, or HDR recording. */
final class KilnCameraSurfaceSession {
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Executor executor = main::post;
    private final long handle;
    private final String id;
    private final Size size;
    private final Range<Integer> rate;
    private final boolean withPreview, hlgPreview, sharedHlg, wantsZsl;
    private Size zslSize;
    private enum Kind { REGULAR_PREVIEW, HIGH_SPEED, HDR }
    private final Kind kind;
    private final long hdrProfile;
    private long streamProfile;   // hdrProfile, or what this device records it from
    private long[] streamUseCases;
    private boolean preferPreview;
    private long previewAreaLimit;
    private long previewRole, recordRole, encoderToken, sensorRecording, recordAreaLimit;
    private long meteringProfile; // Nonzero only for a hidden PRIVATE reader.
    private boolean realtimeSensor, awaitingFrame, withinRecordBound;
    private Range<Integer> boostRate;
    private Range<Integer> hdrRate;
    private Range<Integer> previewRate;
    private Set<CaptureRequest.Key<?>> keys = Set.of();
    private CameraDevice camera;
    private Surface preview, encoder;
    private boolean displayMirrored;
    private AnalysisTarget analysis;
    private final Size jpegSize;
    private final boolean regularRecording;
    private final boolean alwaysProcessRecording;
    private Size previewSize, recordingSize;
    private boolean waitingForEncoderRelease, externalEncoderProcessor;
    private int encoderTransform;
    private final IdentityHashMap<Surface, KilnCameraRecordingProcessor> processors = new IdentityHashMap<>();
    private final IdentityHashMap<Surface, Long> inputLeases = new IdentityHashMap<>();
    private KilnCameraSessionJpeg jpeg;
    private boolean legacyStills, snapshotIntentWorkaround, recordingIntentWorkaround;
    private Outputs current;
    private final Set<Outputs> allocated = new HashSet<>();
    private KilnCameraExtensionRequest controls;
    private boolean closed;

    static native long nativeHlgSurface(long handle, long generation, Surface surface, int width, int height, int rotation, boolean processed);
    private static native void nativeReleasePreview(long lease);
    private static native void nativeOpened(long handle, boolean sensorClock, boolean realtimeSensor);
    private static native void nativeReleaseAnalysis(long lease);
    private static native void nativeAnalysisResult(long lease, long timestamp, int flashState);
    private static native void nativeJpegStarted(long handle, long token);
    private static native boolean nativeEncoderStarted(long handle, long token, long timestamp, boolean realtime);
    private static native void nativeEncoderFailed(long handle, long token);
    private static native void nativeJpegFinished(long handle, long token, byte[] data, String error, int flashState);
    private static native void nativeError(long handle, int error, String message, boolean deviceFailure);
    private static native void nativeFrame(long handle, long revision, int af, int ae, int awb, int strength, int requestAe, int resultAe, int boost, int stabilization, int exposure, int nightIndicator, String physicalCameraId);
    private static native void nativeRequestError(long handle, long revision, String message);

    private static final class AnalysisTarget {
        final Surface surface;
        final long lease;
        AnalysisTarget(Surface surface, long lease) { this.surface = surface; this.lease = lease; }
        void release() {
            surface.release();
            nativeReleaseAnalysis(lease);
        }
    }

    private static final class Outputs {
        final Surface preview, encoder;
        final AnalysisTarget analysis;
        final long role, sensorRecording;
        final KilnCameraZsl zsl;
        CameraCaptureSession session;
        long repeatingId;
        Outputs(Surface preview, Surface encoder, AnalysisTarget analysis, long role, long sensorRecording, KilnCameraZsl zsl) {
            this.preview = preview;
            this.encoder = encoder;
            this.analysis = analysis;
            this.role = role;
            this.sensorRecording = sensorRecording;
            this.zsl = zsl;
        }
    }

    private KilnCameraSurfaceSession(long handle, String id, int width, int height, int min, int max, boolean withPreview,
                                     long hdrProfile, boolean regularPreview, int jpegWidth, int jpegHeight, boolean regularRecording, boolean hlgPreview, boolean sharedHlg, boolean wantsZsl) {
        this.hlgPreview = hlgPreview;
        this.sharedHlg = sharedHlg;
        this.wantsZsl = wantsZsl;
        this.regularRecording = regularRecording;
        alwaysProcessRecording = (regularRecording || hdrProfile > 1) && KilnCameraProcessingQuirk.enabled();
        jpegSize = jpegWidth > 0 ? new Size(jpegWidth, jpegHeight) : null;
        this.handle = handle;
        this.id = id;
        size = new Size(width, height);
        rate = new Range<>(min, max);
        this.withPreview = withPreview;
        this.hdrProfile = hdrProfile;
        kind = regularPreview ? Kind.REGULAR_PREVIEW : hdrProfile == 0 ? Kind.HIGH_SPEED : Kind.HDR;
    }

    static KilnCameraSurfaceSession open(long handle, String id, int width, int height, int min, int max, boolean withPreview,
                                         long hdrProfile, boolean regularPreview, int analysisWidth, int analysisHeight, int jpegWidth, int jpegHeight,
                                         int encoderWidth, int encoderHeight, boolean hlgPreview, boolean sharedHlg, boolean wantsZsl) {
        KilnCameraSurfaceSession owner = new KilnCameraSurfaceSession(handle, id, width, height, min, max, withPreview, hdrProfile, regularPreview,
            jpegWidth, jpegHeight, regularPreview && encoderWidth > 0, hlgPreview, sharedHlg, wantsZsl);
        // Surface processing is independent of the API 33 stream-use-case capability.
        if (regularPreview && !wantsZsl && !owner.alwaysProcessRecording && (Build.VERSION.SDK_INT < 33 ||
                !Api33.canAssignPreviewRole(id, width, height, analysisWidth, analysisHeight,
                    jpegWidth, jpegHeight, encoderWidth, encoderHeight))) return null;
        return owner.main.post(owner::openNow) ? owner : null;
    }

    @SuppressLint("MissingPermission")
    private void openNow() {
        if (closed) return;
        Context context = KilnContent.context();
        CameraManager manager = context == null ? null : context.getSystemService(CameraManager.class);
        if (manager == null) { fail(6, "Camera service is unavailable.", true); return; }
        try {
            CameraCharacteristics info = manager.getCameraCharacteristics(id);
            var map = info.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            if (kind != Kind.HIGH_SPEED) {
                final var facing = info.get(CameraCharacteristics.LENS_FACING);
                recordingIntentWorkaround = KilnCameraRecordingIntentQuirk.matches(Build.MODEL, Build.DEVICE, Build.BRAND,
                    Build.MANUFACTURER, facing != null && facing == CameraCharacteristics.LENS_FACING_FRONT);
            }
            if (kind == Kind.HIGH_SPEED) {
                int[] capabilities = info.get(CameraCharacteristics.REQUEST_AVAILABLE_CAPABILITIES);
                if (capabilities == null || Arrays.stream(capabilities).noneMatch(c ->
                        c == CameraCharacteristics.REQUEST_AVAILABLE_CAPABILITIES_CONSTRAINED_HIGH_SPEED_VIDEO) || map == null) {
                    fail(4, "The camera does not declare constrained high-speed capture.");
                    return;
                }
                var ranges = Arrays.asList(map.getHighSpeedVideoFpsRangesFor(size));
                if (!ranges.contains(rate) || (withPreview && !rate.getLower().equals(rate.getUpper()))) {
                    fail(4, "The constrained camera does not declare the requested size and rate.");
                    return;
                }
                var idle = new Range<>(30, rate.getUpper());
                previewRate = ranges.contains(idle) ? idle : rate;
            } else if (kind == Kind.REGULAR_PREVIEW) {
                if (Build.VERSION.SDK_INT >= 33) {
                    streamUseCases = Api33.roles(info);
                    if (regularRecording) recordAreaLimit = Api33.recordArea(id, info);
                }
                if (wantsZsl) zslSize = KilnCameraZsl.inputSize(info);
                var source = info.get(CameraCharacteristics.SENSOR_INFO_TIMESTAMP_SOURCE);
                realtimeSensor = source != null && source == CameraCharacteristics.SENSOR_INFO_TIMESTAMP_SOURCE_REALTIME;
                preferPreview = samsungWithLowLightBoost(info);
                previewAreaLimit = previewAreaLimit(context);
                if (jpegSize != null) {
                    final var level = info.get(CameraCharacteristics.INFO_SUPPORTED_HARDWARE_LEVEL);
                    legacyStills = level != null && level == CameraCharacteristics.INFO_SUPPORTED_HARDWARE_LEVEL_LEGACY;
                    snapshotIntentWorkaround = regularRecording && KilnCameraVideoSnapshotQuirk.matches(Build.MODEL,
                        Build.BRAND, Build.MANUFACTURER, Build.HARDWARE, Build.SOC_MANUFACTURER);
                    jpeg = new KilnCameraSessionJpeg(jpegSize.getWidth(), jpegSize.getHeight(), main,
                        new KilnCameraSessionJpeg.Callbacks() {
                            @Override public void started(long token) { nativeJpegStarted(handle, token); }
                            @Override public void finished(long token, byte[] data, String error, int flashState) {
                                nativeJpegFinished(handle, token, data, error, flashState);
                            }
                        });
                }
                final var ranges = info.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES);
                if (ranges != null) for (var candidate : ranges) {
                    if (candidate.getUpper() <= 30 && (boostRate == null || candidate.getUpper() > boostRate.getUpper() ||
                            (candidate.getUpper().equals(boostRate.getUpper()) && candidate.getLower() < boostRate.getLower())))
                        boostRate = candidate;
                }
            } else {
                if (Build.VERSION.SDK_INT < 33 || !Api33.supports(info, hdrProfile, withPreview && !hlgPreview) || map == null) {
                    fail(4, "The camera does not declare the requested HDR output combination.");
                    return;
                }
                streamProfile = Api33.streamProfile(info, hdrProfile);
                final var sizes = map.getOutputSizes(android.graphics.ImageFormat.PRIVATE);
                if (sizes == null || !Arrays.asList(sizes).contains(size)) {
                    fail(4, "The camera does not declare the requested HDR recording size.");
                    return;
                }
                final var ranges = info.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES);
                if (ranges != null) for (var candidate : ranges) {
                    if (candidate.contains(rate.getUpper()) && (hdrRate == null ||
                            candidate.getUpper() - candidate.getLower() < hdrRate.getUpper() - hdrRate.getLower())) hdrRate = candidate;
                }
            }
            keys = new HashSet<>(info.getAvailableCaptureRequestKeys());
            manager.openCamera(id, executor, new CameraDevice.StateCallback() {
                @Override public void onOpened(CameraDevice value) {
                    if (closed) { value.close(); return; }
                    camera = value;
                    // HDR Camera2 outputs already use MONOTONIC, including SurfaceTexture.
                    nativeOpened(handle, regularRecording && alwaysProcessRecording, realtimeSensor);
                }
                @Override public void onDisconnected(CameraDevice value) {
                    value.close();
                    fail(2, "The video camera disconnected.");
                }
                @Override public void onError(CameraDevice value, int reason) {
                    value.close();
                    fail(reason == ERROR_CAMERA_IN_USE ? 2 : reason == ERROR_MAX_CAMERAS_IN_USE ? 1
                         : reason == ERROR_CAMERA_DISABLED ? 5 : 6, "The video camera failed (" + reason + ").",
                         reason == ERROR_CAMERA_DEVICE || reason == ERROR_CAMERA_SERVICE);
                }
                @Override public void onClosed(CameraDevice value) {
                    if (!closed) fail(6, "The video camera closed.");
                    for (Outputs out : new ArrayList<>(allocated)) release(out);
                    if (jpeg != null) jpeg.close();
                }
            });
        } catch (SecurityException e) { fail(5, "Camera permission is not granted.");
        } catch (CameraAccessException e) {
            final int reason = e.getReason();
            fail(reason == CameraAccessException.CAMERA_IN_USE || reason == CameraAccessException.CAMERA_DISCONNECTED ? 2
                : reason == CameraAccessException.MAX_CAMERAS_IN_USE ? 1
                : reason == CameraAccessException.CAMERA_DISABLED ? 5 : 6, "Cannot open the video camera: " + e.getMessage(),
                reason == CameraAccessException.CAMERA_ERROR);
        } catch (RuntimeException e) { fail(4, "Cannot open the video camera: " + e.getMessage()); }
    }

    /** All JNI control calls run on the camera's dispatcher, Android's main looper. */
    boolean setOutputs(Surface next, int width, int height, boolean embedded, boolean mirror, long previewLease, long hiddenProfile, Surface analysisSurface, long lease,
                       int analysisWidth, int analysisHeight, long revision, float zoom, int[] values) {
        var nextAnalysis = analysisSurface == null ? null : new AnalysisTarget(analysisSurface, lease);
        var snapshot = new KilnCameraExtensionRequest(revision, zoom, values);
        if (!active() || (!withPreview && next != null && hiddenProfile == 0) ||
            (hiddenProfile != 0 && (kind == Kind.HIGH_SPEED || (kind == Kind.HDR && hiddenProfile != hdrProfile))) ||
            (encoder != null && rejectsStabilizedHdr(snapshot)) ||
            (nextAnalysis != null && kind != Kind.REGULAR_PREVIEW)) {
            if (next != null) next.release();
            if (previewLease != 0) nativeReleasePreview(previewLease);
            if (nextAnalysis != null) nextAnalysis.release();
            return false;
        }
        Surface old = preview;
        AnalysisTarget oldAnalysis = analysis;
        preview = next;
        meteringProfile = next == null ? 0 : hiddenProfile;
        displayMirrored = mirror;
        if (next != null && previewLease != 0) inputLeases.put(next, previewLease);
        previewSize = next != null ? new Size(width, height) : null;
        analysis = nextAnalysis;
        if (meteringProfile != 0) previewRole = 0;
        else if (jpeg != null) previewRole = KilnCameraPreviewRole.still(streamUseCases, previewAreaLimit, next != null, embedded,
            width, height, analysisWidth, analysisHeight);
        else if (kind == Kind.REGULAR_PREVIEW && next != null && embedded)
            previewRole = KilnCameraPreviewRole.select(streamUseCases, preferPreview, previewAreaLimit, width, height, analysisWidth, analysisHeight);
        else if (kind == Kind.REGULAR_PREVIEW && next == null && analysis != null)
            previewRole = KilnCameraPreviewRole.analysisOnly(streamUseCases, analysisWidth, analysisHeight);
        else previewRole = 0;
        boolean recordStill = jpeg == null || (next != null && previewRole != 0 &&
            (long) jpegSize.getWidth() * jpegSize.getHeight() <= recordAreaLimit);
        recordRole = regularRecording && recordStill ?
            KilnCameraPreviewRole.record(streamUseCases, previewAreaLimit, next != null, embedded, width, height) : 0;
        controls = snapshot;
        boolean accepted = configure();
        releaseIfUnused(old);
        releaseAnalysisIfUnused(oldAnalysis);
        return accepted;
    }

    boolean captureJpeg(long token, int quality, int orientation, long revision, float zoom, int[] values) {
        if (!active() || jpeg == null || current == null ||
            !jpeg.prepare(token, quality, orientation, new KilnCameraExtensionRequest(revision, zoom, values))) return false;
        if (current.session != null) submitJpeg(current);
        return true;
    }

    private void submitJpeg(Outputs out) {
        final int template = out.encoder != null && !legacyStills ? CameraDevice.TEMPLATE_VIDEO_SNAPSHOT : CameraDevice.TEMPLATE_STILL_CAPTURE;
        jpeg.submit(camera, out.session, out.preview, keys, template, snapshotIntentWorkaround, out.zsl);
    }

    // Called on the camera looper. A detached Surface may still be referenced by several
    // retiring sessions (including a rejected role attempt). Never wait here for onClosed.
    boolean encoderReleased(long recording) {
        if (sensorRecording == recording) return false;
        for (Outputs out : allocated) if (out.sensorRecording == recording) return false;
        return true;
    }

    boolean setEncoder(Surface next, long token, long recording, int width, int height, boolean processedTarget, long inputLease,
                       int transform, int left, int top, int right, int bottom) {
        if (!active() || (next != null && ((kind == Kind.REGULAR_PREVIEW && !regularRecording) || encoder != null || rejectsStabilizedHdr(controls)))) {
            if (next != null) next.release();
            if (inputLease != 0) nativeReleasePreview(inputLease);
            return next == null;
        }
        Surface old = encoder;
        if (next == null && old == null) return true;
        final Size nextSize = next != null ? new Size(width, height) : null;
        boolean crop = right > left && bottom > top;
        if (next != null && !processedTarget && (crop || transform != 0 || alwaysProcessRecording || needsHdrCopy(nextSize))) {
            try {
                var transforms = crop ? new int[]{transform, left, top, right, bottom} : new int[]{transform};
                next = processedEncoder(next, nextSize, token, transforms);
            } catch (RuntimeException failure) {
                next.release();
                if (inputLease != 0) nativeReleasePreview(inputLease);
                return false;
            }
        }
        if (next != null && inputLease != 0) inputLeases.put(next, inputLease);
        // A nonpersistent quality fallback can have different geometry from the preferred
        // size checked at open. Keep the encoder but not its role above the RECORD bound.
        withinRecordBound = (long) width * height <= recordAreaLimit;
        long role = regularRecording && next != null ? (withinRecordBound ? recordRole : 0) : previewRole;
        sensorRecording = recording;
        awaitingFrame = recording != 0;
        if (next != null && (regularRecording || processedTarget || processors.containsKey(next)) && !feasibleEncoder(next, role)) {
            if (role == 0 || !feasibleEncoder(next, 0)) {
                sensorRecording = 0;
                awaitingFrame = false;
                releaseIfUnused(next);
                return false;
            }
            role = 0;
        }
        detachProcessor(old);
        encoder = next;
        encoderToken = token;
        encoderTransform = next != null ? transform : 0;
        recordingSize = nextSize;
        externalEncoderProcessor = next != null && processedTarget;
        boolean accepted = configure(role);
        releaseIfUnused(old);
        return accepted;
    }

    int setEncoderTransform(long token, long recording, int transform) {
        if (!active() || encoder == null || encoderToken != token || externalEncoderProcessor || kind == Kind.HIGH_SPEED)
            return 0;
        if (encoderTransform == transform) return 1;
        final var processor = processors.get(encoder);
        if (processor != null) {
            // The same EGLSurface stays connected to the codec until the clip ends.
            try { if (!processor.setTransform(transform)) return 0; }
            catch (RuntimeException e) { return 0; }
            encoderTransform = transform;
            return 1;
        }
        // Reconfigure only once, on the first switch from a direct encoder to processing.
        // configure waits for all old sessions to release the codec before EGL attaches.
        encoderTransform = transform;
        sensorRecording = recording;
        awaitingFrame = recording != 0;
        return configure() ? 2 : 0;
    }

    private boolean needsHdrCopy(Size video) {
        // HDR sessions do not accept analysis; the support query also checks it for proposed graphs.
        return video != null && KilnCameraProcessingQuirk.hdrNeedsCopy(hdrProfile, video, previewSize);
    }

    private Surface processedEncoder(Surface codec, Size video, long token, int[] transforms) {
        final var processor = new KilnCameraRecordingProcessor(codec, video.getWidth(), video.getHeight(), hdrProfile, transforms,
            () -> main.post(() -> {
                if (!closed && encoderToken == token && encoder != null) rejectEncoder(encoder);
            }));
        Surface input = processor.input();
        processors.put(input, processor);
        return input;
    }

    private boolean active() { return !closed && camera != null && Looper.myLooper() == main.getLooper(); }

    private boolean rejectsStabilizedHdr(KilnCameraExtensionRequest snapshot) {
        return snapshot != null && KilnCameraHlgStabilizationQuirk.rejects(snapshot.stabilization(), hdrProfile,
                size.getWidth(), size.getHeight());
    }

    // A definitive refusal can be handled without retiring Preview. Older services may
    // not implement the exact-surface query, in which case actual session creation decides.
    private boolean feasibleEncoder(Surface proposed, long role) {
        try {
            var configuration = new SessionConfiguration(SessionConfiguration.SESSION_REGULAR,
                outputConfigurations(preview, proposed, analysis, role), executor, new CameraCaptureSession.StateCallback() {
                    @Override public void onConfigured(CameraCaptureSession unused) { }
                    @Override public void onConfigureFailed(CameraCaptureSession unused) { }
                });
            setParameters(configuration, true, false);
            return camera.isSessionConfigurationSupported(configuration);
        } catch (CameraAccessException | RuntimeException unavailable) { return true; }
    }

    private List<OutputConfiguration> outputConfigurations(Surface p, Surface e, AnalysisTarget a, long role) {
        List<OutputConfiguration> surfaces = new ArrayList<>(3);
        if (p != null) {
            var previewConfig = new OutputConfiguration(p);
            if (meteringProfile > 1 && Build.VERSION.SDK_INT >= 33) {
                Api33.setProfile(previewConfig, streamProfile, false);
            } else if (hlgPreview && Build.VERSION.SDK_INT >= 33) {
                previewConfig.setDynamicRangeProfile(DynamicRangeProfiles.HLG10);
                if (sharedHlg) previewConfig.setTimestampBase(OutputConfiguration.TIMESTAMP_BASE_SENSOR);
                // Only the direct display target may be mirrored by Camera2. A processor
                // applies its own output mirror and must see a sensor-oriented input.
                previewConfig.setMirrorMode(displayMirrored ? OutputConfiguration.MIRROR_MODE_H : OutputConfiguration.MIRROR_MODE_NONE);
            }
            if (role != 0 && Build.VERSION.SDK_INT >= 33) Api33.setRole(previewConfig, role);
            surfaces.add(previewConfig);
        }
        if (a != null) {
            var analysisConfig = new OutputConfiguration(a.surface);
            if (role != 0 && Build.VERSION.SDK_INT >= 33) Api33.setRole(analysisConfig, role);
            surfaces.add(analysisConfig);
        }
        if (jpeg != null) {
            var stillConfig = new OutputConfiguration(jpeg.surface());
            if (role != 0 && Build.VERSION.SDK_INT >= 33) Api33.setJpegRole(stillConfig);
            surfaces.add(stillConfig);
        }
        if (e != null) {
            var target = new OutputConfiguration(e);
            if (kind != Kind.HIGH_SPEED && Build.VERSION.SDK_INT >= 33) {
                if (kind == Kind.HDR) Api33.setProfile(target, streamProfile, sensorRecording != 0);
                else Api33.setRecordRole(target, role != 0, sensorRecording != 0);
            }
            surfaces.add(target);
        }
        return surfaces;
    }

    private CaptureRequest.Builder repeatingRequest(boolean recording, boolean zsl) throws CameraAccessException {
        final var request = camera.createCaptureRequest(recording ? CameraDevice.TEMPLATE_RECORD :
            zsl ? CameraDevice.TEMPLATE_ZERO_SHUTTER_LAG : CameraDevice.TEMPLATE_PREVIEW);
        if (recording && recordingIntentWorkaround)
            request.set(CaptureRequest.CONTROL_CAPTURE_INTENT, CaptureRequest.CONTROL_CAPTURE_INTENT_PREVIEW);
        return request;
    }

    private void setParameters(SessionConfiguration configuration, boolean recording, boolean zsl) throws CameraAccessException {
        if (kind == Kind.HIGH_SPEED || controls == null || (controls.stabilization() < 0 && controls.targetFrameRate() == null)) return;
        var parameters = repeatingRequest(recording, zsl);
        controls.setStabilization(parameters);
        var requestedRate = controls.targetFrameRate();
        if (requestedRate != null)
            parameters.set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, requestedRate);
        configuration.setSessionParameters(parameters.build());
    }

    private boolean configure() { return configure(encoder != null && regularRecording ? (withinRecordBound ? recordRole : 0) : previewRole); }

    private boolean configure(long role) {
        retire();
        waitingForEncoderRelease = false;
        if (encoder != null && !externalEncoderProcessor && !processors.containsKey(encoder) &&
                (encoderTransform != 0 || needsHdrCopy(recordingSize))) {
            // A preview can attach or change size after recording starts. Wait for every direct
            // Camera2 session to disconnect before the EGL compositor connects to the codec surface.
            for (Outputs old : allocated) if (old.encoder == encoder) {
                waitingForEncoderRelease = true;
                return true;
            }
            try {
                encoder = processedEncoder(encoder, recordingSize, encoderToken, new int[]{encoderTransform});
            } catch (RuntimeException failure) {
                rejectEncoder(encoder);
                return true; // the recording failed, not the newly attached preview
            }
        }
        if (preview == null && encoder == null && analysis == null && jpeg == null) {
            if (controls != null && controls.revision != 0)
                nativeRequestError(handle, controls.revision, "The video camera has no repeating output.");
            return true;
        }
        KilnCameraZsl reprocess = null;
        if (zslSize != null && encoder == null) {
            try { reprocess = new KilnCameraZsl(zslSize, main); }
            catch (RuntimeException unavailable) { zslSize = null; }
        }
        // Keep the fallback Surface owned but do not attach it beside the ZSL reader.
        // If ZSL fails, configure(0) uses this same still graph and PRIVATE fallback.
        Surface repeatingPreview = reprocess != null && meteringProfile != 0 ? null : preview;
        final Outputs out = new Outputs(repeatingPreview, encoder, analysis, reprocess != null ? 0 : role, sensorRecording, reprocess);
        try {
            current = out;
            allocated.add(out);
            var surfaces = outputConfigurations(out.preview, out.encoder, out.analysis, out.role);
            if (out.zsl != null) surfaces.add(new OutputConfiguration(out.zsl.surface()));
            var config = new SessionConfiguration(kind == Kind.HIGH_SPEED ? SessionConfiguration.SESSION_HIGH_SPEED
                    : SessionConfiguration.SESSION_REGULAR, surfaces, executor,
                new CameraCaptureSession.StateCallback() {
                    @Override public void onConfigured(CameraCaptureSession session) {
                        if ((session instanceof CameraConstrainedHighSpeedCaptureSession) != (kind == Kind.HIGH_SPEED)) {
                            session.close();
                            if (current == out) fail(4, "The camera did not create the requested session type.");
                            return;
                        }
                        out.session = session;
                        if (closed || current != out) { session.close(); return; }
                        if (out.zsl != null && !out.zsl.connect(session)) {
                            configurationFailed(out, "Could not connect the camera reprocessing input.");
                            return;
                        }
                        if (hasRepeatingOutput(out)) submit(out, controls, -1, true);
                        if (jpeg != null && current == out) submitJpeg(out);
                    }
                    @Override public void onConfigureFailed(CameraCaptureSession session) {
                        session.close();
                        release(out);
                        if (current != out || closed) return;
                        configurationFailed(out, "The camera rejected the requested surfaces.");
                    }
                    @Override public void onClosed(CameraCaptureSession session) {
                        release(out);
                        if (current == out && !closed) fail(4, "The video capture session closed.");
                    }
                });
            if (out.zsl != null) config.setInputConfiguration(new InputConfiguration(out.zsl.size.getWidth(), out.zsl.size.getHeight(), ImageFormat.PRIVATE));
            setParameters(config, sharedHlg || out.encoder != null, out.zsl != null);
            camera.createCaptureSession(config);
            return true;
        } catch (CameraAccessException | RuntimeException e) {
            release(out);
            current = null;
            return configurationFailed(out, "Cannot configure the camera session: " + e.getMessage());
        }
    }

    private static boolean hasRepeatingOutput(Outputs out) {
        return out.preview != null || out.encoder != null || out.analysis != null || out.zsl != null;
    }

    private boolean configurationFailed(Outputs out, String message) {
        if (out.zsl != null && zslSize != null) {
            zslSize = null; // Try once without the reprocessing topology; normal stills remain available.
            return configure(0);
        }
        if (out.role != 0) return configure(0);
        if (out.encoder != null && (regularRecording || externalEncoderProcessor || processors.containsKey(out.encoder))) rejectEncoder(out.encoder);
        else fail(4, message);
        return false;
    }

    private void rejectEncoder(Surface refused) {
        if (encoder != refused) return;
        final long token = encoderToken;
        detachProcessor(refused);
        encoder = null;
        recordingSize = null;
        externalEncoderProcessor = false;
        encoderTransform = 0;
        encoderToken = sensorRecording = 0;
        awaitingFrame = false;
        configure();
        releaseIfUnused(refused);
        nativeEncoderFailed(handle, token);
    }

    private void submit(Outputs out, KilnCameraExtensionRequest snapshot, int trigger, boolean initial) {
        final long revision = snapshot == null ? 0 : snapshot.revision;
        final boolean trackedRepeat = trigger < 0 && revision != 0;
        final int strength = trackedRepeat ? snapshot.torchStrength() : 0;
        final int requestAe = trackedRepeat ? snapshot.aeMode() : -1;
        final long sequence = trigger < 0 ? ++out.repeatingId : out.repeatingId;
        try {
            var request = repeatingRequest(sharedHlg || out.encoder != null, out.zsl != null);
            if (out.zsl != null) {
                if (trigger < 0) out.zsl.setBuffering(snapshot != null && snapshot.allowsZeroShutterLag());
                request.addTarget(out.zsl.surface());
            }
            if (out.preview != null) request.addTarget(out.preview);
            if (out.analysis != null) request.addTarget(out.analysis.surface);
            if (out.encoder != null) request.addTarget(out.encoder);
            if (snapshot != null) {
                if (kind != Kind.HIGH_SPEED) snapshot.applyOrdinary(request, keys, trigger);
                else snapshot.apply(request, keys, trigger);
            }
            final var requestedRate = snapshot == null ? null : snapshot.targetFrameRate();
            final var requestRate = kind == Kind.HIGH_SPEED ? (out.encoder == null ? previewRate : rate)
                : requestedRate != null ? requestedRate
                : kind == Kind.REGULAR_PREVIEW ? (requestAe == 6 ? boostRate : null)
                : out.encoder == null ? null : hdrRate;
            if (kind == Kind.REGULAR_PREVIEW && requestAe == 6 && requestRate == null)
                throw new IllegalArgumentException("The camera has no supported low-light boost frame-rate range.");
            if (requestRate != null) {
                if (requestAe == 6 && requestRate.getUpper() > 30)
                    throw new IllegalArgumentException("Low-light boost requires a frame-rate range at or below 30 fps.");
                request.set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, requestRate);
            }
            var listener = new CameraCaptureSession.CaptureCallback() {
                @Override public void onCaptureStarted(CameraCaptureSession session, CaptureRequest r, long timestamp, long frame) {
                    if (awaitingFrame && !closed && current == out && out.session == session && out.encoder != null)
                        awaitingFrame = nativeEncoderStarted(handle, encoderToken, timestamp, realtimeSensor);
                }
                @Override public void onCaptureCompleted(CameraCaptureSession session, CaptureRequest r, TotalCaptureResult result) {
                    if (closed || current != out || out.repeatingId != sequence) return;
                    if (trigger < 0 && out.zsl != null) out.zsl.result(result);
                    if (out.analysis != null) {
                        Long timestamp = result.get(CaptureResult.SENSOR_TIMESTAMP);
                        if (timestamp != null) nativeAnalysisResult(out.analysis.lease, timestamp, KilnCameraMetadata.flashState(result));
                    }
                    final Integer af = result.get(CaptureResult.CONTROL_AF_STATE), ae = result.get(CaptureResult.CONTROL_AE_STATE);
                    final Integer awb = result.get(CaptureResult.CONTROL_AWB_STATE);
                    final Integer resultAe = result.get(CaptureResult.CONTROL_AE_MODE);
                    final Integer stabilization = result.get(CaptureResult.CONTROL_VIDEO_STABILIZATION_MODE);
                    final Integer exposure = result.get(CaptureResult.CONTROL_AE_EXPOSURE_COMPENSATION);
                    nativeFrame(handle, revision, af == null ? -1 : af, ae == null ? -1 : ae, awb == null ? -1 : awb, strength,
                        requestAe, resultAe == null ? -1 : resultAe, requestAe == 6 ? KilnCameraExtensionRequest.boostState(result) : -1,
                        stabilization == null ? -1 : stabilization, exposure == null ? Integer.MIN_VALUE : exposure,
                        trigger < 0 ? KilnCameraMetadata.nightModeIndicator(result) : KilnCameraMetadata.NO_NIGHT_INDICATOR,
                        trigger < 0 ? result.get(CaptureResult.LOGICAL_MULTI_CAMERA_ACTIVE_PHYSICAL_ID) : null);
                }
                @Override public void onCaptureFailed(CameraCaptureSession session, CaptureRequest r, CaptureFailure failure) {
                    if (trackedRepeat && !closed && current == out && out.repeatingId == sequence)
                        nativeRequestError(handle, revision, "The video repeating request failed.");
                }
            };
            final var capture = request.build();
            if (kind == Kind.HIGH_SPEED) {
                final var burst = ((CameraConstrainedHighSpeedCaptureSession) out.session).createHighSpeedRequestList(capture);
                if (trigger < 0) out.session.setRepeatingBurst(burst, listener, main);
                else out.session.captureBurst(burst, listener, main);
            } else if (trigger < 0) out.session.setRepeatingRequest(capture, listener, main);
            else out.session.capture(capture, listener, main);
        } catch (CameraAccessException | RuntimeException e) {
            if (initial && (out.zsl != null || (out.encoder != null && (regularRecording || externalEncoderProcessor || processors.containsKey(out.encoder)))))
                configurationFailed(out, "The camera rejected the initial repeating request.");
            else if (trackedRepeat && (strength > 0 || requestAe == 6))
                nativeRequestError(handle, revision, "The video camera rejected the repeating request: " + e.getMessage());
            else fail(4, "The video camera rejected the request: " + e.getMessage());
        }
    }

    void update(long revision, float zoom, int[] values, int trigger) {
        if (!active()) return;
        var snapshot = new KilnCameraExtensionRequest(revision, zoom, values);
        if (encoder != null && rejectsStabilizedHdr(snapshot)) {
            if (trigger < 0 && snapshot.revision != 0)
                nativeRequestError(handle, snapshot.revision, "The requested HLG recording and stabilization combination is unsupported.");
            return;
        }
        if (trigger < 0) controls = snapshot;
        if (current == null) {
            if (!waitingForEncoderRelease && trigger < 0 && snapshot.revision != 0)
                nativeRequestError(handle, revision, "The video camera has no repeating output.");
            return;
        }
        if (current.session != null && hasRepeatingOutput(current))
            submit(current, snapshot, trigger, false);
    }

    private void retire() {
        if (jpeg != null) jpeg.cancel();
        Outputs old = current;
        current = null;
        if (old != null && old.zsl != null) old.zsl.setBuffering(false);
        if (old == null || old.session == null) return; // onConfigured closes a retired session without starting its burst.
        try { old.session.stopRepeating(); } catch (CameraAccessException | RuntimeException ignored) {}
        old.session.close();
    }

    private void release(Outputs out) {
        if (!allocated.remove(out)) return;
        if (out.zsl != null) out.zsl.close();
        releaseIfUnused(out.preview);
        releaseIfUnused(out.encoder);
        releaseAnalysisIfUnused(out.analysis);
        if (!closed && waitingForEncoderRelease && out.encoder == encoder) {
            for (Outputs old : allocated) if (old.encoder == encoder) return;
            configure();
        }
    }

    private void releaseAnalysisIfUnused(AnalysisTarget target) {
        if (target == null || target == analysis) return;
        for (Outputs out : allocated) if (target == out.analysis) return;
        target.release();
    }

    private void detachProcessor(Surface surface) {
        var processor = processors.get(surface);
        if (processor != null) processor.detach();
    }

    private void releaseIfUnused(Surface surface) {
        if (surface == null || surface == preview || surface == encoder) return;
        for (Outputs out : allocated) if (surface == out.preview || surface == out.encoder) return;
        var processor = processors.remove(surface);
        if (processor != null) processor.close();
        else surface.release();
        Long inputLease = inputLeases.remove(surface);
        if (inputLease != null) nativeReleasePreview(inputLease);
    }

    void close() {
        if (Looper.myLooper() == main.getLooper()) closeNow();
        else main.post(this::closeNow);
    }

    private void closeNow() {
        if (closed) return;
        closed = true;
        retire();
        Surface p = preview, e = encoder;
        detachProcessor(e);
        AnalysisTarget a = analysis;
        preview = null;
        encoder = null;
        sensorRecording = 0;
        analysis = null;
        releaseIfUnused(p);
        releaseIfUnused(e);
        releaseAnalysisIfUnused(a);
        if (camera != null) camera.close();
        else if (jpeg != null) jpeg.close();
        camera = null;
    }

    private static boolean samsungWithLowLightBoost(CameraCharacteristics info) {
        if (!"Samsung".equalsIgnoreCase(Build.BRAND) && !"Samsung".equalsIgnoreCase(Build.MANUFACTURER)) return false;
        var modes = info.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_MODES);
        if (modes != null) for (var mode : modes) if (mode == 6) return true; // brightness-priority AE
        return false;
    }

    private static long previewAreaLimit(Context context) {
        var manager = context.getSystemService(DisplayManager.class);
        long maximum = 0;
        if (manager != null) for (var display : manager.getDisplays()) {
            var mode = display.getMode();
            maximum = Math.max(maximum, (long) mode.getPhysicalWidth() * mode.getPhysicalHeight());
        }
        // Use the display's area (capped at 1080p) to classify a PREVIEW size.
        return Math.min(maximum > 0 ? maximum : 640L * 480L, 1920L * 1080L);
    }

    @TargetApi(33)
    private static final class Api33 {
        static long[] roles(CameraCharacteristics info) { return info.get(CameraCharacteristics.SCALER_AVAILABLE_STREAM_USE_CASES); }

        static boolean canAssignPreviewRole(String id, int width, int height, int analysisWidth, int analysisHeight,
                                            int jpegWidth, int jpegHeight, int encoderWidth, int encoderHeight) {
            var context = KilnContent.context();
            var manager = context == null ? null : context.getSystemService(CameraManager.class);
            if (manager == null) return false;
            try {
                var info = manager.getCameraCharacteristics(id);
                final var advertised = roles(info);
                final long limit = previewAreaLimit(context);
                if (encoderWidth > 0) {
                    final long bound = recordArea(id, info);
                    return (long) encoderWidth * encoderHeight <= bound &&
                        (jpegWidth == 0 || ((long) jpegWidth * jpegHeight <= bound &&
                            KilnCameraPreviewRole.still(advertised, limit, true, true, width, height, 0, 0) != 0)) &&
                        KilnCameraPreviewRole.record(advertised, limit, width > 0, true, width, height) != 0;
                }
                final boolean withAnalysis = analysisWidth > 0;
                if (jpegWidth > 0) return KilnCameraPreviewRole.still(advertised, limit, withAnalysis, withAnalysis,
                    width, height, analysisWidth, analysisHeight) != 0;
                return KilnCameraPreviewRole.select(advertised, samsungWithLowLightBoost(info), limit, width, height, analysisWidth, analysisHeight) != 0 ||
                    (withAnalysis && KilnCameraPreviewRole.analysisOnly(advertised, analysisWidth, analysisHeight) != 0);
            } catch (CameraAccessException | RuntimeException e) { return false; }
        }

        private static long recordArea(String id, CameraCharacteristics info) {
            final int[] qualities = { CamcorderProfile.QUALITY_HIGH, CamcorderProfile.QUALITY_8KUHD, CamcorderProfile.QUALITY_4KDCI,
                CamcorderProfile.QUALITY_2160P, CamcorderProfile.QUALITY_2K, CamcorderProfile.QUALITY_1080P,
                CamcorderProfile.QUALITY_720P, CamcorderProfile.QUALITY_480P };
            try {
                Integer.parseInt(id); // External, nonnumeric IDs use the stream configuration map.
                for (int quality : qualities) {
                    var profiles = CamcorderProfile.getAll(id, quality);
                    if (profiles != null && !profiles.getVideoProfiles().isEmpty()) {
                        var first = profiles.getVideoProfiles().get(0);
                        return (long) first.getWidth() * first.getHeight();
                    }
                }
            } catch (RuntimeException ignored) { }
            var map = info.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            Size[] sizes = null;
            try { if (map != null) sizes = map.getOutputSizes(MediaRecorder.class); } catch (RuntimeException ignored) { }
            long maximum = 0;
            if (sizes != null) for (var option : sizes)
                if (option.getWidth() <= 1920 && option.getHeight() <= 1080)
                    maximum = Math.max(maximum, (long) option.getWidth() * option.getHeight());
            return maximum > 0 ? maximum : 720L * 480L;
        }

        static void setRole(OutputConfiguration output, long role) { output.setStreamUseCase(role); }
        static void setRecordRole(OutputConfiguration output, boolean withRole, boolean sensorClock) {
            if (withRole) output.setStreamUseCase(CameraCharacteristics.SCALER_AVAILABLE_STREAM_USE_CASES_VIDEO_RECORD);
            // Only SENSOR lets us match MediaCodec PTS to the new producer's capture starts.
            output.setTimestampBase(sensorClock ? OutputConfiguration.TIMESTAMP_BASE_SENSOR : OutputConfiguration.TIMESTAMP_BASE_MONOTONIC);
        }
        static void setJpegRole(OutputConfiguration output) {
            output.setStreamUseCase(CameraCharacteristics.SCALER_AVAILABLE_STREAM_USE_CASES_STILL_CAPTURE);
        }

        static boolean supports(CameraCharacteristics info, long hdr, boolean withPreview) {
            final var profiles = info.get(CameraCharacteristics.REQUEST_AVAILABLE_DYNAMIC_RANGE_PROFILES);
            if (profiles == null || !profiles.getSupportedProfiles().contains(hdr)) return false;
            if (!withPreview) return true;
            final var standard = profiles.getProfileCaptureRequestConstraints(DynamicRangeProfiles.STANDARD);
            final var companions = profiles.getProfileCaptureRequestConstraints(hdr);
            return (standard.isEmpty() || standard.contains(hdr)) &&
                   (companions.isEmpty() || companions.contains(DynamicRangeProfiles.STANDARD));
        }

        static long streamProfile(CameraCharacteristics info, long profile) {
            return KilnCameraDolbyVisionQuirk.streamProfile(profile, info.get(CameraCharacteristics.REQUEST_AVAILABLE_DYNAMIC_RANGE_PROFILES));
        }

        static void setProfile(OutputConfiguration target, long profile, boolean sensorClock) {
            target.setDynamicRangeProfile(profile);
            target.setTimestampBase(sensorClock ? OutputConfiguration.TIMESTAMP_BASE_SENSOR : OutputConfiguration.TIMESTAMP_BASE_MONOTONIC);
        }
    }

    private void fail(int reason, String message) { fail(reason, message, false); }

    private void fail(int reason, String message, boolean deviceFailure) {
        if (closed) return;
        closeNow();
        nativeError(handle, reason, message, deviceFailure);
    }
}
