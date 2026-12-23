#pragma once

// The device's cameras, as CameraX gives them: a Camera opened with its use cases (a preview, still
// capture), its state (zoom, exposure, torch, open or not) and its controls (zoom, torch, exposure
// compensation, focus and metering), taking pictures (ImageCapture) through camera2's 3A
// sequences as CameraX's CapturePipeline runs them. Android: the NDK's camera2 (ACameraManager).
// CameraPreview (kiln/foundation/VideoSurface.h) shows a camera; the app needs
// android.permission.CAMERA granted first (contracts::RequestPermission).
//
//   media::Camera camera(back->id, { .imageCapture = media::ImageCaptureOptions{} });
//   CameraPreview(FillMax(Modifier{}, Axis::Both), camera);
//   camera.SetZoomRatio(2);
//   camera.TakePicture({ .file = dir + "/photo.jpg" }, [](media::ImageCaptureResult r) { ... });

#include "kiln/media/AudioProcessor.h"
#include "kiln/media/CameraComposition.h"
#include "kiln/media/CameraDynamicRange.h"
#include "kiln/media/CameraEffect.h"
#include "kiln/media/CameraResolution.h"
#include "kiln/media/CameraPresence.h"
#include "kiln/media/CameraViewPort.h"
#include "kiln/media/CameraExtensions.h"
#include "kiln/media/RecordingFormat.h"
#include "kiln/runtime/Flow.h"
#include "kiln/ui/ExternalSurface.h"
#include "kiln/ui/Geometry.h"
#include <kiln/Function.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

struct AHardwareBuffer;

namespace kiln::gfx { class ImageBitmap; }

namespace kiln::media {

    // CameraCharacteristics.LENS_FACING.
    enum class LensFacing { Front, Back, External };

    // Optical field of view relative to the first camera of this facing. Returns 1 if unavailable.
    // IDs may identify a logical camera or one of its hidden physical lenses.
    float IntrinsicZoomRatio(const std::string& cameraId);

    // The camera's characteristics kiln uses (CameraInfo, Camera2CameraInfo).
    struct CameraInfo {
        std::string id;
        LensFacing facing = LensFacing::Back;
        // Clockwise degrees the sensor's image turns to stand upright on the device in its
        // natural orientation (SENSOR_ORIENTATION).
        int sensorOrientation = 0;
        // The sizes a preview stream (a surface), a JPEG and a YUV stream can have, in the
        // sensor's orientation.
        std::vector<ui::IntSize> previewSizes, jpegSizes, yuvSizes;
        bool hasFlashUnit = false;                 // FLASH_INFO_AVAILABLE
        // CONTROL_ZOOM_RATIO_RANGE (Android 11+: zoomRatioControl), else 1 to
        // SCALER_AVAILABLE_MAX_DIGITAL_ZOOM through the crop region.
        float minZoomRatio = 1, maxZoomRatio = 1;
        bool zoomRatioControl = false;
        ui::IntRect activeArray;                   // SENSOR_INFO_ACTIVE_ARRAY_SIZE
        // CONTROL_AE_COMPENSATION_RANGE and _STEP (a rational, in EV).
        int exposureCompensationMin = 0, exposureCompensationMax = 0;
        int exposureCompensationStepNumerator = 0, exposureCompensationStepDenominator = 1;
        int maxAfRegions = 0, maxAeRegions = 0, maxAwbRegions = 0;   // CONTROL_MAX_REGIONS
        std::vector<int> afModes, aeModes;          // CONTROL_AF / AE_AVAILABLE_MODES
        bool zeroShutterLagAvailable = false;     // Camera2 PRIVATE reprocessing, with a JPEG output.
        bool aeLockAvailable = false, awbLockAvailable = false;
        std::vector<ui::IntSize> jpegRSizes;        // Ultra HDR JPEG/R, not ordinary SDR JPEG.
        std::vector<ui::IntSize> rawSizes;
        bool rawJpegAvailable = false;           // Device permits selecting both; not every session combination is guaranteed.
        // HdrRepeatingRequestFailureQuirk: HDR video fails beside a preview of another shape, unless
        // it goes through the GPU. A 16:9 preview avoids that.
        bool hdrVideoNeedsMatchingPreview = false;
        bool torchForScreenFlash3a = false;      // CameraX front-camera 3A workaround, not a reported torch state.
        int defaultTorchStrengthLevel = 1, maxTorchStrengthLevel = 1;
        bool SupportsTorchStrength() const { return hasFlashUnit && maxTorchStrengthLevel > 1; }
        bool lowLightBoostAvailable = false; // AE mode 6 from API 35 Camera2 characteristics.
        bool previewStabilizationAvailable = false, videoStabilizationAvailable = false;
        bool analysisNeedsPixelShift = false; // Device YUV pipeline quirk.
        bool privateAnalysisAvailable = false; // GPU PRIVATE stream available on the platform.
        std::vector<std::pair<int, int>> targetFrameRateRanges; // ordinary Camera2 AE ranges (min, max)
        // An ultra high resolution sensor (Android 12): the JPEG sizes of its maximum resolution
        // mode, and that mode's active array. Empty without one.
        std::vector<ui::IntSize> maximumResolutionJpegSizes;
        ui::IntRect maximumResolutionActiveArray;
        // ImageCaptureCapabilities.isUltraHighResolutionSensorSupported.
        bool UltraHighResolutionSensorSupported() const { return !maximumResolutionJpegSizes.empty(); }
        bool nightModeIndicatorAvailable = false; // Camera2 advertises EXTENSION_NIGHT_MODE_INDICATOR (API 36+).
        float IntrinsicZoomRatio() const { return media::IntrinsicZoomRatio(id); }
        bool operator==(const CameraInfo&) const = default;
    };

    std::vector<CameraInfo> Cameras();
    std::optional<CameraInfo> FindCamera(LensFacing facing);
    std::optional<CameraInfo> FindCamera(); // Any camera, whichever way it faces (DEFAULT_ANY_CAMERA).
    // Device policy, independent of the selected camera. Does not play the shutter sound.
    bool MustPlayShutterSound();

    // A sensor behind a logical camera. Open the logical ID; these IDs select output streams.
    struct PhysicalCameraInfo {
        std::string id;
        LensFacing facing = LensFacing::Back;
        int sensorOrientation = 0;
        std::vector<ui::IntSize> previewSizes, jpegSizes, yuvSizes, jpegRSizes;
        ui::IntRect activeArray; // This sensor, not the logical camera's default active array.
        float IntrinsicZoomRatio() const { return media::IntrinsicZoomRatio(id); }
        bool operator==(const PhysicalCameraInfo&) const = default;
    };
    std::vector<PhysicalCameraInfo> PhysicalCameraInfos(const std::string& logicalCameraId);

    struct PhysicalCameraOutputs {
        // An empty ID leaves that stream on the logical camera's default routing.
        std::string preview, imageCapture, imageAnalysis, videoCapture;
        // Dual preview: this and preview must identify distinct sensors of the same logical camera.
        std::string secondaryPreview;
        bool Empty() const {
            return preview.empty() && imageCapture.empty() && imageAnalysis.empty() && videoCapture.empty() && secondaryPreview.empty();
        }
        bool operator==(const PhysicalCameraOutputs&) const = default;
    };

    // The preview size for a surface: the largest the camera offers within 1920 x 1080 (the
    // preview limit CameraX keeps), with the aspect ratio nearest `aspect` (width / height in the
    // sensor's orientation; 0: any).
    ui::IntSize ChoosePreviewSize(const std::vector<ui::IntSize>& sizes, float aspect = 0);
    // A still capture's size: the largest the camera offers with the aspect ratio nearest
    // `aspect` (0: the largest).
    ui::IntSize ChooseCaptureSize(const std::vector<ui::IntSize>& sizes, float aspect = 0);

    // How far the preview turns to stand upright on the display (CameraX's relative rotation:
    // the sensor's orientation less the display's rotation, plus it for a front camera).
    int PreviewRotation(const CameraInfo& camera, int displayRotation);
    // The matrix (row-major 3x3, element pixels) that turns a sensor-oriented frame, drawn
    // stretched over a w x h element, upright and unstretched (CameraX PreviewTransformation's
    // TextureView correction); `mirror` flips it as a front camera's preview is shown.
    std::array<float, 9> PreviewTransform(int rotationDegrees, bool mirror, float width, float height);
    std::array<float, 9> CroppedPreviewTransform(int rotationDegrees, bool mirror, ui::IntSize element,
                                                  ui::IntSize buffer, ui::IntRect crop);

    // --- ZoomMath, metering --------------------------------------------------------------------

    // ZoomMath: linear zoom is linear in the cropped width (0: the widest, 1: the narrowest).
    float LinearZoomFromZoomRatio(float zoomRatio, float minZoomRatio, float maxZoomRatio);
    float ZoomRatioFromLinearZoom(float linearZoom, float minZoomRatio, float maxZoomRatio);

    // A point to focus or meter on, normalized (0..1) in the sensor-oriented frame; its size is
    // a fraction of the frame (MeteringPointFactory.getDefaultPointSize: 0.15). The aspect ratio
    // of the surface it was tapped on (its field of view) corrects it to the sensor's.
    struct MeteringPoint {
        float x = 0.5f, y = 0.5f, size = 0.15f;
        std::optional<float> surfaceAspectRatio;
        bool operator==(const MeteringPoint&) const = default;
    };
    // The metering point for a tap on CameraPreview's element (PreviewView.getMeteringPointFactory):
    // through the preview's transform back to the camera's frame.
    MeteringPoint PreviewMeteringPoint(ui::Offset tap, ui::IntSize element, int rotationDegrees, bool mirror, ui::IntSize previewSize);

    // FocusMeteringAction.FLAG_*.
    inline constexpr int kMeteringAf = 1, kMeteringAe = 2, kMeteringAwb = 4;
    struct FocusMeteringAction {
        std::vector<MeteringPoint> afPoints, aePoints, awbPoints;
        // Cancelled (focus and metering back to continuous) after this long; 0: never.
        std::int64_t autoCancelDurationMs = 5000;
        int lockingMode = kMeteringAf;      // DEFAULT_LOCKING_MODE: AF locks, AE / AWB only meter
        // Builder(point, meteringMode): AF, AE and AWB by default.
        static FocusMeteringAction Of(MeteringPoint point, int modes = kMeteringAf | kMeteringAe | kMeteringAwb);
        FocusMeteringAction& AddPoint(MeteringPoint point, int modes = kMeteringAf | kMeteringAe | kMeteringAwb);
    };
    struct FocusMeteringResult {
        bool isFocusSuccessful = false;
    };
    // MeteringRectangle in sensor coordinates (METERING_WEIGHT_MAX: 1000).
    struct MeteringRectangle {
        ui::IntRect rect;
        int weight = 1000;
        bool operator==(const MeteringRectangle&) const = default;
    };
    // FocusMeteringControl.meteringRegionsFromMeteringPoints: up to maxRegions valid points, as
    // rectangles in the crop region, corrected for the field of view's aspect ratio.
    std::vector<MeteringRectangle> MeteringRegionsFromMeteringPoints(const std::vector<MeteringPoint>& points, int maxRegions,
                                                                     ui::IntRect cropRegion, float defaultAspectRatio);

    // --- state ----------------------------------------------------------------------------------

    struct ZoomState {
        float zoomRatio = 1, minZoomRatio = 1, maxZoomRatio = 1, linearZoom = 0;
        // Optical zoom of the physical lens reported by the last Camera2 result, not requested zoom.
        float activeIntrinsicZoomRatio = 1;
        bool operator==(const ZoomState&) const = default;
    };
    struct ExposureState {
        int exposureCompensationIndex = 0;
        int rangeLower = 0, rangeUpper = 0;
        int stepNumerator = 0, stepDenominator = 1;   // EV per index
        bool isExposureCompensationSupported = false;
        bool operator==(const ExposureState&) const = default;
    };
    enum class StabilizationMode { Off = 0, Video = 1, Preview = 2 };
    enum class TorchState { Off = 0, On = 1 };
    enum class LowLightBoostState { Off = -1, Inactive = 0, Active = 1 };
    // A recommendation from the HAL, not whether Night extension or low-light boost is enabled.
    enum class NightModeIndicator { Unknown = 0, NotRecommended = 1, Recommended = 2 };
    // CameraState: the camera's lifecycle (opening as soon as it is made) and why it failed.
    struct CameraState {
        enum class Type { PendingOpen, Opening, Open, Closing, Closed };
        // CameraState.ERROR_*.
        enum class Error { None = 0, MaxCamerasInUse = 1, CameraInUse = 2, OtherRecoverable = 3, StreamConfig = 4,
                           CameraDisabled = 5, CameraFatal = 6, DoNotDisturbModeEnabled = 7, CameraRemoved = 8 };
        Type type = Type::PendingOpen;
        Error error = Error::None;
        std::string errorMessage;
        ZoomState zoom;
        ExposureState exposure;
        TorchState torch = TorchState::Off;
        // Empty when the device does not expose the extension result control.
        std::optional<int> extensionStrength;
        std::optional<ExtensionMode> currentExtensionMode;
        int torchStrengthLevel = 1;  // The user's selection, retained while the torch is off.
        LowLightBoostState lowLightBoost = LowLightBoostState::Off;
        // Reported by the HAL for explicit stabilization requests, not inferred from support.
        std::optional<StabilizationMode> stabilization;
        NightModeIndicator nightModeIndicator = NightModeIndicator::Unknown;
        bool operator==(const CameraState&) const = default;
    };

    // Why a control's operation failed (the exception its ListenableFuture fails with).
    struct CameraError {
        enum class Kind { IllegalArgument, IllegalState, OperationCanceled };
        Kind kind = Kind::OperationCanceled;
        std::string message;
        bool operator==(const CameraError&) const = default;
    };
    using CameraDone = kiln::Function<void(std::optional<CameraError> error)>;

    // --- ImageCapture ---------------------------------------------------------------------------

    // ImageCapture.CAPTURE_MODE_* and FLASH_MODE_*.
    enum class CaptureMode { MaximizeQuality = 0, MinimizeLatency = 1, ZeroShutterLag = 2 };
    enum class FlashMode { Auto = 0, On = 1, Off = 2, Screen = 3 };
    // ImageInfo.getFlashState: measured from this exposure, not the requested flash mode.
    enum class FlashState { Unknown = 0, Fired = 1, Unavailable = 2, NotFired = 3 };
    struct ScreenFlash {
        // Main thread. Apply an app-owned UI light and signal after it is ready, from any
        // thread. The deadline is Unix epoch milliseconds. Capture continues after timeout.
        kiln::Function<void(std::int64_t expirationTimeMs, kiln::Function<void()> ready)> apply;
        kiln::Function<void()> clear;
        explicit operator bool() const { return bool(apply) && bool(clear); }
    };
    // CameraX ImageCapture output formats; extensions use the two JPEG formats.
    enum class ImageCaptureFormat { Jpeg = 0, JpegUltraHdr = 1, Raw = 2, RawJpeg = 3 };
    struct ImageCaptureLatencyEstimate {
        std::optional<std::int64_t> captureMs, processingMs;
        std::optional<std::int64_t> TotalMs() const;
        bool operator==(const ImageCaptureLatencyEstimate&) const = default;
    };
    struct ImageCaptureOptions {
        CaptureMode captureMode = CaptureMode::MinimizeLatency;
        FlashMode flashMode = FlashMode::Off;
        int jpegQuality = 0;                 // 1..100; 0: 100 maximizing quality, 95 minimizing latency
        float targetAspectRatio = 0;          // width / height in the sensor's orientation; 0: the largest size
        bool postviewEnabled = false;        // vendor provisional bitmap, if the mode supports it
        ImageCaptureFormat outputFormat = ImageCaptureFormat::Jpeg;
        ScreenFlash screenFlash;
        // setUltraHighResolutionSensorEnabled: pictures from every pixel of an ultra high resolution
        // sensor (CameraInfo::UltraHighResolutionSensorSupported). They take longer, and the preview
        // can stall for each. JPEG only, and not with video, extensions, concurrent cameras, physical
        // outputs, feature groups or preview stabilization.
        bool ultraHighResolutionSensorEnabled = false;
        std::optional<ResolutionSelector> resolutionSelector;
        std::optional<ResolutionSelector> postviewResolutionSelector;
    };
    using MediaStoreValue = std::variant<std::monostate, bool, std::int64_t, double, std::string, std::vector<std::uint8_t>>;
    struct MediaStoreStillOutput {
        std::string collectionUri = "content://media/external/images/media";
        std::vector<std::pair<std::string, MediaStoreValue>> contentValues;
    };
    struct StillOutputStream {
        // Called with the complete still on the capture I/O executor. Return false to
        // report FileIo. The caller owns the stream; Kiln neither flushes nor closes it.
        kiln::Function<bool(std::span<const std::uint8_t>)> write;
    };
    using StillSaveTarget = std::variant<std::monostate, MediaStoreStillOutput, StillOutputStream>;

    struct StillLocation {
        double latitude = 0, longitude = 0;
        std::optional<double> altitudeMeters, speedMetersPerSecond;
        std::optional<std::int64_t> timeMillis;
        std::string provider;
    };
    struct StillSaveMetadata {
        bool reversedHorizontal = false, reversedVertical = false;
        std::optional<StillLocation> location;
    };

    // Where each picture goes. Empty paths return bytes unless a save target is specified. For Raw, file is
    // the DNG target; in RawJpeg, file is the JPEG target and rawFile is the DNG target.
    struct OutputFileOptions {
        std::string file;
        std::string rawFile;
        StillSaveTarget target, rawTarget;
        std::optional<StillSaveMetadata> jpegMetadata; // only applied to a saved JPEG, including Ultra HDR
    };
    struct ImageCaptureResult {
        // ImageCaptureException's codes.
        enum class Error { None = -1, Unknown = 0, FileIo = 1, CaptureFailed = 2, CameraClosed = 3, InvalidCamera = 4 };
        Error error = Error::None;
        std::string message;
        std::string savedUri;                 // the file written (OutputFileResults.getSavedUri)
        std::vector<std::uint8_t> jpeg;        // without a file: the picture
        int rotationDegrees = 0;              // its EXIF orientation (ImageInfo.getRotationDegrees)
        ImageCaptureFormat format = ImageCaptureFormat::Jpeg;
        std::vector<std::uint8_t> dng;
        std::string savedRawUri;              // DNG target when both formats were selected
        FlashState flashState = FlashState::Unknown;
        // For an in-memory JPEG, a viewport in the encoded pixels before display orientation.
        ui::IntRect cropRect;
        ui::IntRect rawCropRect; // in-memory DNG sensor coordinates; empty if not set
    };
    struct ImageCaptureCallbacks {
        // Extension shots can report capture start, then vendor processing progress (0–100)
        // if declared. This is distinct from the final JPEG/save result.
        kiln::Function<void()> onCaptureStarted;
        kiln::Function<void(int)> onCaptureProcessProgressed;
        kiln::Function<void(const gfx::ImageBitmap&)> onPostviewBitmapAvailable;
        kiln::Function<void(ImageCaptureResult)> onFinished;
    };

    // --- ImageAnalysis --------------------------------------------------------------------------

    // ImageAnalysis.OUTPUT_IMAGE_FORMAT_*.
    enum class AnalysisFormat { Yuv420 = 1, Rgba8888 = 2, Nv21 = 3, Private = 4 };
    enum class AnalysisBackpressure { KeepOnlyLatest, BlockProducer };
    enum class CameraPreviewStream { Primary, Secondary };
    enum class MirrorMode { Off, On, OnFrontOnly };
    constexpr bool IsMirrorMode(MirrorMode mode) {
        return mode == MirrorMode::Off || mode == MirrorMode::On || mode == MirrorMode::OnFrontOnly;
    }
    constexpr bool MirrorsLens(MirrorMode mode, LensFacing facing) {
        return mode == MirrorMode::On || (mode == MirrorMode::OnFrontOnly && facing == LensFacing::Front);
    }
    enum class AnalysisCoordinates { Original = 0, ViewReferenced = 1, Sensor = 2 };
    struct ImageAnalysisOptions {
        AnalysisFormat format = AnalysisFormat::Yuv420;
        ui::IntSize targetResolution{ 640, 480 };   // DEFAULT_TARGET_RESOLUTION, sensor-oriented
        AnalysisBackpressure backpressure = AnalysisBackpressure::KeepOnlyLatest;
        int queueDepth = 6; // BlockProducer only; includes the frame being analyzed.
        bool outputImageRotationEnabled = false; // Rotate the actual planes, not just metadata.
        AnalysisCoordinates coordinates = AnalysisCoordinates::Original;
        CameraPreviewStream viewfinder = CameraPreviewStream::Primary; // ViewReferenced only.
        std::optional<bool> onePixelShiftEnabled; // Defaults to the camera's quirk; CPU formats only.
        std::optional<ResolutionSelector> resolutionSelector;
    };
    // An analysis frame (ImageProxy), valid only during the analyzer's call: YUV_420_888's three
    // planes, one RGBA_8888 plane, or a PRIVATE hardware buffer with no CPU planes. Nv21 has
    // Y/U/V plane views; V starts the interleaved VU bytes.
    struct ImagePlane {
        const std::uint8_t* data = nullptr;
        std::size_t size = 0;
        int rowStride = 0, pixelStride = 0;
    };
    struct ImageFrame {
        int width = 0, height = 0;
        AnalysisFormat format = AnalysisFormat::Yuv420;
        std::array<ImagePlane, 3> planes{};
        int planeCount = 0;
        std::int64_t timestampNs = 0;
        int rotationDegrees = 0;              // to turn it upright (ImageInfo.getRotationDegrees)
        ui::IntRect cropRect;                 // valid crop in the delivered buffer's coordinates
        // PRIVATE only. Borrowed until the analyzer returns; finish GPU reads before returning.
        // Keeping a reference to the allocation does not keep the camera from reusing it.
        AHardwareBuffer* hardwareBuffer = nullptr;
        // CameraX ImageInfo transform metadata, row-major and absent if no active array is known.
        std::optional<std::array<float, 9>> sensorToBufferTransform;
        // Row-major: Sensor is buffer -> sensor; ViewReferenced is sensor -> preview element pixels.
        // Original, missing calibration, and an unavailable viewfinder have no transform.
        std::optional<std::array<float, 9>> coordinateTransform;
        FlashState flashState = FlashState::Unknown; // exact Camera2 result for timestampNs
    };
    // ImageProcessingUtil.convertYUVToRGB: libyuv's Android420ToABGR with full-swing BT.601
    // (kYvuJPEGConstants), RGBA bytes, width * 4 a row.
    std::vector<std::uint8_t> YuvToRgba(const ImageFrame& yuv);
    // The analysis size: of the sizes nearest the target's aspect ratio, the smallest covering it
    // (else the largest).
    ui::IntSize ChooseAnalysisSize(const std::vector<ui::IntSize>& sizes, ui::IntSize target);

    // --- VideoCapture (Recorder) -----------------------------------------------------------------

    // Quality: SD 720x480 (or 640x480), HD 1280x720, FHD 1920x1080, QHD 2560x1440, UHD 3840x2160.
    enum class Quality { Lowest, Highest, Sd, Hd, Fhd, Qhd, Uhd };
    // FallbackStrategy's rules.
    enum class FallbackRule { None, HigherOrLower, Higher, LowerOrHigher, Lower };
    // QualitySelector: the preferred qualities in order, then the fallback rule around a quality
    // for a camera supporting none of them. Default: Recorder.DEFAULT_QUALITY_SELECTOR.
    struct QualitySelector {
        std::vector<Quality> qualities{ Quality::Fhd, Quality::Hd, Quality::Sd };
        FallbackRule fallbackRule = FallbackRule::HigherOrLower;
        Quality fallbackQuality = Quality::Fhd;
        // getPrioritizedQualities: of the supported qualities (largest first), in preference order.
        std::vector<Quality> PrioritizedQualities(const std::vector<Quality>& supported) const;
    };
    // The qualities a camera can record (its stream sizes), largest first.
    std::vector<Quality> SupportedQualities(const CameraInfo& camera);
    // A quality's size on this camera (the first of its sizes the camera streams).
    ui::IntSize QualitySize(const CameraInfo& camera, Quality quality);
    // VideoEncoderConfigDefaultResolver: 4 Mbps at 720p30 (8-bit AVC), scaled by area and frame rate.
    int DefaultVideoBitrate(ui::IntSize size, int frameRate = 30);
    // AudioEncoderConfigDefaultResolver: 156 kbps for stereo 48 kHz AAC, scaled.
    int DefaultAudioBitrate(int channels, int sampleRate);

    struct HighSpeedFrameRate {
        int minimum = 0, maximum = 0;
        bool operator==(const HighSpeedFrameRate&) const = default;
    };
    struct HighSpeedVideoOptions {
        std::optional<HighSpeedFrameRate> frameRate;
        bool withPreview = true;
        bool slowMotion = false; // encode the high-rate capture on a 30 fps playback timeline
    };
    struct HighSpeedVideoProfile;
    struct HdrVideoSelection;

    struct HdrVideoOptions {
        DynamicRange range{ DynamicRangeEncoding::HdrUnspecified, 10 };
        bool withSdrPreview = false; // requires a declared SDR + HDR companion combination
    };

    // The recorder normally follows CamcorderProfile. CodecCapabilities can discover additional
    // ten-bit HDR qualities supported by a camera and a hardware encoder.
    enum class HdrVideoProfileSource { CamcorderProfile, CodecCapabilities };

    struct VideoCaptureOptions {
        QualitySelector qualitySelector;
        int targetVideoEncodingBitRate = 0;   // 0: the default for the size
        std::optional<bool> stabilizationEnabled;
        // The sound's settings; 0: the device's own recording profile's, else mono at 44.1 kHz. The
        // nearest the microphone and encoder support is used.
        int targetAudioEncodingBitRate = 0, targetAudioChannelCount = 0, targetAudioSampleRate = 0;
        // Formats from SupportedRecordingVideoMimeTypes and SupportedRecordingAudioMimeTypes; empty:
        // the device's own recording profile's, else H.264 and AAC. The container follows from them:
        // MP4, or WebM for VP8, VP9, Opus and Vorbis.
        std::string videoMimeType, audioMimeType;
        // Run on the microphone's sound, in order, before it is encoded.
        std::vector<std::shared_ptr<AudioProcessor>> audioProcessors;
        HdrVideoProfileSource hdrProfileSource = HdrVideoProfileSource::CamcorderProfile;
        MirrorMode mirrorMode = MirrorMode::Off; // Recorded display coordinates, independent of Preview.
    };
    // The channel counts and sample rates to try, in order (AudioConfigUtil.resolveAudioSettings):
    // each channel count at the target rate, then at the common rates nearest to it.
    std::vector<std::pair<int, int>> RecordingAudioCandidates(int channels, int sampleRate, int fallbackChannels = 1);
    // Optional coordinates supplied by the app; written as ISO-6709 metadata in the MP4.
    struct RecordingLocation {
        double latitude = 0, longitude = 0;
        bool operator==(const RecordingLocation&) const = default;
    };
    // FileOutputOptions: the file, and limits that end the recording (0: none).
    struct FileOutputOptions {
        std::string file;
        std::int64_t fileSizeLimitBytes = 0;
        std::int64_t durationLimitMs = 0;
        std::optional<RecordingLocation> location;
    };
    // The descriptor must be seekable and writable (not append-only). It belongs to the
    // caller, who can close it once StartFileDescriptorRecording returns.
    struct FileDescriptorOutputOptions {
        int fileDescriptor = -1;
        std::int64_t fileSizeLimitBytes = 0;
        std::int64_t durationLimitMs = 0;
        std::optional<RecordingLocation> location;
    };
    // CameraX MediaStoreOutputOptions. Content values use Android column names;
    // the recorder owns IS_PENDING and defaults MIME_TYPE to video/mp4.
    struct MediaStoreOutputOptions {
        using Value = MediaStoreValue;
        std::string collectionUri = "content://media/external/video/media";
        std::vector<std::pair<std::string, Value>> contentValues;
        std::int64_t fileSizeLimitBytes = 0;
        std::int64_t durationLimitMs = 0;
        std::optional<RecordingLocation> location;
        bool operator==(const MediaStoreOutputOptions&) const = default;
    };
    using RecordingDestination = std::variant<FileOutputOptions, MediaStoreOutputOptions, FileDescriptorOutputOptions>;
    struct RecordingStartOptions {
        bool withAudio = false;
        int displayRotation = 0;
        bool initialMuted = false;
        // CameraX asPersistentRecording: a lost/unbound source does not end the recording.
        bool persistent = false;
    };
    // RecordingStats with AudioStats.
    struct RecordingStats {
        std::int64_t recordedDurationNanos = 0, numBytesRecorded = 0;
        // AudioStats.AUDIO_STATE_*.
        enum class AudioState { Active = 0, Disabled = 1, SourceSilenced = 2, EncoderError = 3, SourceError = 4, Muted = 5 };
        AudioState audioState = AudioState::Disabled;
        double audioAmplitude = 0;   // 0..1
        bool operator==(const RecordingStats&) const = default;
    };
    // VideoRecordEvent: Start, Status (while it records), Pause, Resume, Finalize (once, with
    // VideoRecordEvent.Finalize's error codes and the output that was kept).
    struct VideoRecordEvent {
        enum class Type { Start, Status, Pause, Resume, Finalize };
        enum class Error { None = 0, Unknown = 1, FileSizeLimitReached = 2, InsufficientStorage = 3, SourceInactive = 4,
                           InvalidOutputOptions = 5, EncodingFailed = 6, RecorderError = 7, NoValidData = 8, DurationLimitReached = 9 };
        Type type = Type::Start;
        RecordingStats stats;
        Error error = Error::None;
        std::string message;
        std::string outputUri;            // Finalize: the file (none when nothing was kept)
    };
    class Camera;
    // A recording in progress (Recording): pause, resume, mute, stop. Destroying it stops it.
    class Recording {
    public:
        Recording() = default;
        Recording(Recording&&) noexcept = default;
        Recording& operator=(Recording&& o) noexcept;
        ~Recording();
        void Pause();
        void Resume();
        void Mute(bool muted);
        void Stop();
        bool Active() const;
        bool IsPersistent() const;
        // Binds a detached persistent recording to a compatible open camera. A different
        // recording resolution ends it with SourceInactive, preserving any usable clip.
        std::optional<CameraError> BindSource(Camera& camera);
        std::optional<CameraError> DetachSource();
        struct State;

    private:
        friend class Camera;
        explicit Recording(std::shared_ptr<State> s) : m_State(std::move(s)) {}
        std::shared_ptr<State> m_State;
    };

    // --- the platform (camera2) -----------------------------------------------------------------

    // CaptureRequest keys kiln sets (camera2 values: CONTROL_AF_MODE 1 auto, 4 continuous
    // picture; CONTROL_AE_MODE 1 on, 2 on auto flash, 3 on always flash).
    struct CameraRequest {
        float zoomRatio = 1;                  // CONTROL_ZOOM_RATIO, with zoomRatioControl
        std::optional<ui::IntRect> cropRegion;   // SCALER_CROP_REGION, without it
        bool torch = false;                   // FLASH_MODE_TORCH
        int aeCompensation = 0;
        int afMode = 4, aeMode = 1;
        // Regions to set (an empty rectangle with weight 0 resets them); none: not set.
        std::optional<std::vector<MeteringRectangle>> afRegions, aeRegions, awbRegions;
        bool aeLock = false, awbLock = false;
        std::uint64_t revision = 0; // Request/frame correlation for asynchronous controls.
        int torchStrengthLevel = 0; // Optional FLASH_STRENGTH_LEVEL, used only for AE ON + TORCH.
        std::optional<StabilizationMode> stabilization;
        std::optional<std::pair<int, int>> targetFrameRate;
        // SENSOR_PIXEL_MODE_MAXIMUM_RESOLUTION, a still's: its regions are in
        // maximumResolutionActiveArray, and it goes to the still output alone.
        bool maximumResolution = false;
        bool allowZeroShutterLag = false; // flash OFF on a session that bound a ZSL still
        bool operator==(const CameraRequest&) const = default;
    };
    // CONTROL_AF_TRIGGER / CONTROL_AE_PRECAPTURE_TRIGGER for one request.
    enum class CameraTrigger { AfStart, AfCancel, AePrecaptureStart, AePrecaptureCancel };
    // A completed frame's 3A states (CaptureResult CONTROL_AF_STATE, _AE_STATE, _AWB_STATE).
    struct CameraFrameResult {
        int afState = 0, aeState = 0, awbState = 0;
        std::uint64_t requestRevision = 0;
        std::optional<int> exposureCompensation;
        int requestTorchStrength = 0; // Strength on the submitted repeating request, not actual flash power.
        int requestAeMode = -1, resultAeMode = -1, lowLightBoost = -1; // Absent until the host reads Camera2 metadata.
        std::optional<StabilizationMode> stabilization;
        std::optional<int> nightModeIndicator; // An absent key leaves the last recommendation unchanged.
        std::string activePhysicalCameraId; // Empty if the result does not report a lens.
    };
    // camera2's states kiln reads.
    inline constexpr int kAfStateInactive = 0, kAfStatePassiveScan = 1, kAfStatePassiveFocused = 2, kAfStateActiveScan = 3,
                         kAfStateFocusedLocked = 4, kAfStateNotFocusedLocked = 5, kAfStatePassiveUnfocused = 6;
    inline constexpr int kAeStateInactive = 0, kAeStateSearching = 1, kAeStateConverged = 2, kAeStateLocked = 3,
                         kAeStateFlashRequired = 4, kAeStatePrecapture = 5;
    inline constexpr int kAwbStateInactive = 0, kAwbStateSearching = 1, kAwbStateConverged = 2, kAwbStateLocked = 3;

    // What the host records (Recorder's resolved encoder settings), with sound from the microphone
    // when audio is on.
    // Sensor-side geometry for a source attached to an existing codec and muxer.
    struct RecordingSourceGeometry {
        ui::IntSize size;
        ui::IntRect crop;
        int pixelRotation = 0;
        bool displayMirrored = false;
    };

    struct RecordingConfig {
        std::string file;
        ui::IntSize size;
        int videoBitrate = 0, frameRate = 30;
        detail::RecordingFormat format;
        bool audio = false, muted = false;
        // The target; the host takes the first of RecordingAudioCandidates that works, scaling the
        // bitrate with it unless the app chose it.
        int sampleRate = 44100, channels = 1, audioBitrate = 0, fallbackChannels = 1;
        bool audioBitrateChosen = false;
        std::vector<std::shared_ptr<AudioProcessor>> audioProcessors;
        int orientationHint = 0;              // MediaMuxer.setOrientationHint
        // Between the camera (or `compositor`) and the encoder: draws the frames with an effect, or
        // turned by pixelRotation because the container holds no orientation. Its input has `size`.
        std::shared_ptr<detail::CameraCompositor> processor;
        int pixelRotation = 0;
        std::optional<MediaStoreOutputOptions> mediaStore;
        // Borrowed only during startRecording; the host takes its own duplicate if needed.
        std::optional<int> fileDescriptor;
        std::optional<RecordingLocation> location;
        // The host enforces limits before muxing a sample, so a slow main-thread listener cannot
        // let it write past them. Zero means unlimited.
        std::int64_t fileSizeLimitBytes = 0, durationLimitMs = 0;
        bool persistent = false;
        std::shared_ptr<detail::CameraCompositor> compositor;
        detail::CameraLayerTransforms encoderTransforms;
        // Nonzero only when the codec needs to retime the capture to frameRate.
        int captureFrameRate = 0;
        struct HdrEncoder {
            std::string name, mime;
            DynamicRange range;
            int codecProfile = 0;
            bool operator==(const HdrEncoder&) const = default;
        };
        std::optional<HdrEncoder> hdrEncoder;
        // A ViewPort processor receives the actual sensor-sized Camera2 output and draws
        // its crop to the independently sized encoder. Empty for ordinary direct recording.
        ui::IntSize sensorInputSize;
        ui::IntRect sensorCrop;
        std::string viewportEncoder;
        bool displayMirrored = false;
        bool operator==(const RecordingConfig&) const = default;
    };
    struct RecordingCallbacks {
        // On the main thread: the first frame is recorded; the stats after each sample written;
        // finished (stopped, or failed with an error) once.
        kiln::Function<void()> onStarted;
        kiln::Function<void(const RecordingStats& stats)> onStatus;
        // published output URI/path (empty when no usable output was kept).
        kiln::Function<void(VideoRecordEvent::Error error, std::string message, std::string outputUri)> onFinished;
        // Last stats, including audio drained while detached; delivered before onFinished.
        kiln::Function<void(const RecordingStats& stats)> onFinalStats;
    };

    // The session's outputs: the preview surface (none: no preview yet), a JPEG stream for still
    // capture and a YUV_420_888 stream for analysis (an empty size: none).
    enum class StillBufferFormat { Jpeg = 0, JpegR = 1, Yuv420 = 2 };
    struct CameraPostviewOutput {
        ui::IntSize size;
        StillBufferFormat format;
        bool operator==(const CameraPostviewOutput&) const = default;
    };

    struct CameraOutputs {
        ui::PlatformSurface preview;
        ui::IntSize previewSize, jpegSize, analysisSize;
        bool postviewEnabled = false;
        std::optional<CameraPostviewOutput> selectedPostview;
        ui::IntSize meteringSize; // Hidden repeating stream; not part of the use case aperture.
        std::uint64_t meteringProfile = 1; // Camera2 dynamic range of that stream.
        ui::IntSize extensionPreviewFallbackSize; // detached Preview target when no window is mounted
        StillBufferFormat stillBufferFormat = StillBufferFormat::Jpeg;
        PhysicalCameraOutputs physicalCameras;
        ui::PlatformSurface secondaryPreview;
        ui::IntSize secondaryPreviewSize;
        // In an extension video session, preview is the processor input, not a UI window.
        // The host keeps the processor alive until the asynchronous camera producer closes.
        std::shared_ptr<detail::CameraCompositor> streamSharing;
        ui::IntSize rawSize;
        int analysisFifoDepth = 0; // Zero: keep only latest. Positive: block the producer at this depth.
        bool privateAnalysis = false;
        bool embeddedPreview = false; // The primary output is our GPU-sampled PRIVATE reader.
        // A preview effect owns its Camera2 input. Each host session retaining that
        // surface must hold this lease until the producer has actually released it.
        std::shared_ptr<void> previewLease;
        bool zeroShutterLag = false;
        // Camera-direct HLG SurfaceView only; sampled or app-processed inputs stay in sensor coordinates.
        std::optional<bool> hlgDisplayMirrored;
        // Both concurrent owners wait for these per-device generation leases before reopening.
        std::shared_ptr<void> concurrentLease;
        bool operator==(const CameraOutputs&) const = default;
    };
    struct CameraHost {
        kiln::Function<std::vector<CameraInfo>()> cameras;
        // Opens the camera (async); onOpened, onError (CameraState::Error) and onResult (every
        // completed frame) run on the main thread. Returns a handle, 0 if it cannot start.
        struct Callbacks {
            kiln::Function<void()> onOpened;
            kiln::Function<void(CameraState::Error error, std::string message)> onError;
            kiln::Function<void(const CameraFrameResult& result)> onResult;
            // The latest analysis frame (YUV), on the camera's image thread; frames that come
            // while it runs are dropped (STRATEGY_KEEP_ONLY_LATEST).
            kiln::Function<void(const ImageFrame& frame)> onAnalysisFrame;
            // Actual extension request/result state. An absent value does not clear state.
            kiln::Function<void(std::optional<int> strength, std::optional<ExtensionMode> mode)> onExtensionResult;
            kiln::Function<void(std::uint64_t revision, std::string message)> onExtensionRequestError;
            kiln::Function<void(std::uint64_t revision, std::string message)> onRepeatingRequestError;
            kiln::Function<void(ui::PlatformSurface, ui::IntSize)> onDisplayPreview;
            kiln::Function<void(ui::PlatformSurface, ui::IntSize, int rotation, std::shared_ptr<void>)> onProcessedDisplayPreview;
            // Device/service failures, distinct from fatal permission and configuration errors.
            kiln::Function<void(std::string)> onDeviceFailure;
        };
        kiln::Function<std::uint64_t(const std::string& cameraId, Callbacks callbacks)> open;
        // (Re)configures the capture session with these outputs and starts the repeating request.
        kiln::Function<bool(std::uint64_t camera, const CameraOutputs& outputs, const CameraRequest& request)> configure;
        // Changes the repeating request.
        kiln::Function<void(std::uint64_t camera, const CameraRequest& request)> setRequest;
        // One request with the repeating one's settings and a trigger.
        kiln::Function<void(std::uint64_t camera, const CameraRequest& request, CameraTrigger trigger)> trigger;
        // A still capture (TEMPLATE_STILL_CAPTURE into the JPEG stream, JPEG_QUALITY,
        // JPEG_ORIENTATION); done runs on the main thread with the JPEG, or empty on failure.
        kiln::Function<void(std::uint64_t camera, const CameraRequest& request, int jpegQuality, int orientation,
                            kiln::Function<void(std::vector<std::uint8_t> jpeg, std::string error)> done)> capture;
        // Stops the owner. A retired session can still retain its output leases after this returns.
        kiln::Function<void(std::uint64_t camera)> close;
        // Recording: the host adds the encoder's surface to the session and writes the output.
        // Returns a handle, or 0 if it cannot start (onFinished is not called then).
        kiln::Function<std::uint64_t(std::uint64_t camera, const RecordingConfig& config, RecordingCallbacks callbacks)> startRecording;
        kiln::Function<void(std::uint64_t recording, bool paused)> pauseRecording;
        kiln::Function<void(std::uint64_t recording, bool muted)> muteRecording;
        kiln::Function<void(std::uint64_t recording)> stopRecording;
        // A persistent recording retains its encoder, muxer and audio with no camera (0).
        // Returns false if the requested camera session cannot be configured.
        kiln::Function<bool(std::uint64_t recording, std::uint64_t camera)> bindRecordingSource;
        // Opens a vendor extension session, never falling back to the regular camera.
        kiln::Function<std::uint64_t(const std::string& cameraId, ExtensionMode mode, Callbacks callbacks)> openExtension;
        kiln::Function<bool(std::uint64_t camera, int strength)> setExtensionStrength;
        struct StillCallbacks {
            kiln::Function<void()> onStarted;
            kiln::Function<void(int)> onProgress;
            kiln::Function<void(const gfx::ImageBitmap&)> onPostview;
            kiln::Function<void(std::vector<std::uint8_t>, std::string)> onJpeg;
            kiln::Function<void(FlashState)> onFlashState; // matched exposure, before onJpeg
        };
        kiln::Function<void(std::uint64_t, const CameraRequest&, int quality, int rotation, StillCallbacks)> captureExtension;
        kiln::Function<ImageCaptureLatencyEstimate(std::uint64_t camera)> realtimeCaptureLatency;
        kiln::Function<std::vector<PhysicalCameraInfo>(const std::string& logicalCameraId)> physicalCameras;
        kiln::Function<std::shared_ptr<detail::CameraCompositor>(std::span<const ui::IntSize>, kiln::Function<void()>)> createCompositor;
        kiln::Function<std::uint64_t(const std::string&, const HighSpeedVideoProfile&, bool withPreview, Callbacks)> openHighSpeed;
        // Ordinary Camera2 stills. onStarted is the sensor capture event; progress and postview
        // remain extension-only. Legacy hosts can provide capture instead.
        kiln::Function<void(std::uint64_t, const CameraRequest&, int quality, int rotation, StillCallbacks)> captureWithEvents;
        kiln::Function<std::uint64_t(const std::string&, const HdrVideoSelection&, bool withSdrPreview, Callbacks)> openHdrVideo;
        struct RawCallbacks {
            kiln::Function<void()> onStarted;
            kiln::Function<void(std::vector<std::uint8_t> dng, std::vector<std::uint8_t> jpeg, std::string error)> onFinished;
            kiln::Function<void(FlashState)> onFlashState; // matched exposure, before onFinished
        };
        kiln::Function<std::uint64_t(const std::string&, Callbacks)> openRaw;
        kiln::Function<void(std::uint64_t, const CameraRequest&, int quality, int rotation, RawCallbacks)> captureRaw;
        // Optional regular output-role owner. A nonempty video size is the preferred encoder
        // size. Nonpersistent recording can select a fallback at start. Zero declines ownership.
        kiln::Function<std::uint64_t(const std::string&, ui::IntSize preview, const CameraOutputs&, ui::IntSize video, Callbacks)> openRegularPreview;
        kiln::Function<std::optional<RecordingProfile>(const std::string& cameraId, ui::IntSize size)> recordingProfile;
        kiln::Function<std::vector<std::uint8_t>(const gfx::ImageBitmap& image, int quality)> encodeJpeg;   // any thread
        // Input rectangle is in the actual (unoriented) JPEG raster. The new JPEG must still have a gain map.
        kiln::Function<std::vector<std::uint8_t>(std::span<const std::uint8_t>, ui::IntRect, int quality)> cropUltraHdrJpeg;
        struct RecordingCropEncoder { std::string name; ui::IntSize size; };
        // Both sizes are in codec (not camera/display) buffer orientation.
        kiln::Function<std::optional<RecordingCropEncoder>(std::string_view mime, ui::IntSize desired, ui::IntSize maximum, int frameRate)> selectRecordingCrop;
        kiln::Function<detail::RecordingEncoders()> recordingEncoders;
        // Whether an encoder of this type takes the size, upright or on its side.
        kiln::Function<bool(const std::string& mimeType, ui::IntSize size)> encodesVideoSize;
        kiln::Function<bool()> supportsHlgDisplay;
        kiln::Function<std::uint64_t(const std::string&, ui::IntSize preview, const HdrVideoSelection* video, bool sharedInput, Callbacks)> openHlgPreview;
        kiln::Function<bool()> mustPlayShutterSound;
        kiln::Function<float(const std::string&)> intrinsicZoomRatio;
        enum class ResolutionOutput { Private, Jpeg, Yuv, JpegR, Raw };
        struct ResolutionSizes { std::vector<ui::IntSize> normal, high; };
        kiln::Function<std::optional<ResolutionSizes>(const std::string&, ResolutionOutput)> resolutionSizes;
        // Whole camera-ID snapshots on the main thread, not availability or request events.
        kiln::Function<std::shared_ptr<void>(kiln::Function<void(std::vector<std::string>)>)> observeCameraIds;
        kiln::Function<bool()> activeCameraResume; // Platform’s foreground active-resume policy.
        // Publish exactly one owned pending row; failure must remove that row. Runs on I/O.
        kiln::Function<std::string(const MediaStoreStillOutput&, std::span<const std::uint8_t>, bool raw)> saveStillMediaStore;
        // Return an EXIF-written JPEG copy, not the final bitstream; called on the capture I/O executor.
        kiln::Function<std::vector<std::uint8_t>(std::span<const std::uint8_t>, int exifTag, const std::optional<StillLocation>&)> writeStillExif;
        kiln::Function<bool()> supportsPreviewMirrorMode; // Android API 33 and newer.
        // Change the encoder source without advancing the clip, replacing its output geometry,
        // or detaching the muxer/audio. False leaves the existing source unchanged.
        kiln::Function<bool(std::uint64_t recording, bool mirrored)> setRecordingMirror;
        // A negotiated HDR encoder must not be replaced with a different codec by MIME alone.
        kiln::Function<std::optional<RecordingCropEncoder>(std::string_view mime, std::string_view name, ui::IntSize desired,
                                                         ui::IntSize maximum, int frameRate)> selectNamedRecordingCrop;
        kiln::Function<std::shared_ptr<detail::CameraCompositor>(ui::IntSize, std::uint64_t profile,
                                                               kiln::Function<void()>)> createHdrPreviewCompositor;
        kiln::Function<bool(std::uint64_t recording, std::uint64_t camera, const RecordingSourceGeometry&)> bindRecordingSourceWithGeometry;
        struct PostviewSizes { StillBufferFormat format; std::vector<ui::IntSize> sizes; };
        kiln::Function<std::optional<PostviewSizes>(const std::string&, ExtensionMode, ui::IntSize stillSize,
                                                   StillBufferFormat stillFormat)> queryPostviewSizes;
        // Ordered PRIVATE candidates for an extra repeating target; omit sizes not usable on this owner.
        kiln::Function<std::vector<ui::IntSize>(const std::string&, int targetFps)> meteringSizes;
    };
    // Applied to future bindings. -1 uses the default, 0 never retries; other
    // nonnegative values cap both ordinary and foreground-resume Camera2 deadlines.
    bool SetDefaultCameraOpenRetryCeiling(std::int64_t milliseconds);
    void SetDefaultCameraForceRepeatingStream(bool enabled);
    void SetCameraHost(CameraHost host);
    const CameraHost& GetCameraHost();

    // --- Camera ---------------------------------------------------------------------------------

    // Camera2 feature preferences for embedded preview and its outputs, or just video.
    // Required features are never dropped; preferred features are ordered most important first.
    enum class CameraGroupDynamicRange { Hlg10 };
    using OrdinaryCameraFeature = std::variant<StabilizationMode, std::pair<int, int>, Quality, ImageCaptureFormat, CameraGroupDynamicRange>;
    struct OrdinaryCameraFeatureGroup {
        std::vector<OrdinaryCameraFeature> required, preferred;
        bool videoOnly = false; // No preview, analysis or still output.
    };

    struct CameraOptions {
        // ImageCapture bound with the preview; none: preview only.
        std::optional<ImageCaptureOptions> imageCapture;
        // ImageAnalysis bound too; its analyzer is set with SetAnalyzer.
        std::optional<ImageAnalysisOptions> imageAnalysis;
        // VideoCapture with a Recorder: StartRecording records.
        std::optional<VideoCaptureOptions> videoCapture;
        // UseCaseGroup.addEffect: at most one for each output. Support depends on the session's
        // formats and each processor's declared input and dynamic range.
        std::vector<std::shared_ptr<CameraEffect>> effects;
        // Optional vendor effect for preview and JPEG capture. Video uses the processed
        // preview as its source. Extensions do not support image analysis.
        ExtensionMode extensionMode = ExtensionMode::None;
        // Physical routes apply to regular Camera2 sessions, not vendor extensions.
        PhysicalCameraOutputs physicalCameras;
        // Follow device orientation for stills, analysis and new recordings, not preview.
        // Until an orientation is available, use the caller's rotation as usual.
        bool autoRotationEnabled = false;
        // Constrained high-speed recording: requires VideoCapture, optionally with Preview.
        std::optional<HighSpeedVideoOptions> highSpeed;
        // HDR video uses a distinct Camera2 output profile and a matching surface encoder.
        std::optional<HdrVideoOptions> hdrVideo;
        // Preview ON requests matched preview/video stabilization unless either use case requests OFF.
        std::optional<bool> previewStabilizationEnabled;
        // An exact declared AE range for ordinary Camera2; none leaves the template unchanged.
        std::optional<std::pair<int, int>> targetFrameRate;
        // Requires a positive Camera2 combination query. The embedded preview uses PreviewSize().
        std::optional<OrdinaryCameraFeatureGroup> featureGroup;
        std::optional<ResolutionSelector> previewResolutionSelector;
        int resolutionTargetRotationDegrees = 0; // Display rotation used in the selectors' relative-rotation calculation.
        std::optional<CameraViewPort> viewPort;
        MirrorMode previewMirrorMode = MirrorMode::OnFrontOnly;
        // Optional per-binding ceiling; otherwise capture the process default at binding.
        std::optional<std::int64_t> openRetryCeilingMs;
        std::optional<bool> forceRepeatingStream; // Defaults to the process policy (enabled).
    };

    // A camera with its use cases (ProcessCameraProvider.bindToLifecycle's Camera): it opens when
    // made and closes when destroyed. Its controls (CameraControl) answer through `done`, on the
    // main thread; a control on a camera that is not open fails with OperationCanceled.
    namespace detail {
        struct ConcurrentOpen;
        // Whether open cameras keep others from opening: two together, or, for two, a single one too.
        bool CamerasHeld(bool forTwo);
        // Foundation can disconnect exactly the surface it mounted, even if a camera was replaced.
        MeteringPoint DisplayPreviewMeteringPoint(ui::Offset tap, ui::IntSize element, int rotation, bool mirror, ui::IntSize preview);
        MeteringPoint ViewPortMeteringPoint(ui::Offset tap, ui::IntSize element, int rotation, bool mirror,
                                            ui::IntSize preview, ui::IntRect crop, bool nativeDisplay);
        struct CameraPreviewBinding {
            std::uintptr_t key = 0;
            kiln::Function<void(ui::PlatformSurface, ui::IntSize, bool attach)> update;
            std::uint64_t hlgDisplayHandle = 0; // Initial Android SurfaceView owner snapshot.
            rt::StateFlow<std::uint64_t>* hlgDisplayOwner = nullptr; // A fresh SurfaceView on each owner; no sampled fallback.
            bool hlgDisplayProcessed = false;
            // Only present for the selected analysis viewfinder. Empty size means not visible.
            kiln::Function<void(ui::PlatformSurface, ui::IntSize, int rotation)> geometry;
            // The mounted Preview use case expects a surface. Dropping this lease cancels setup
            // if no other preview is mounted; simply inspecting the binding does not start it.
            kiln::Function<std::shared_ptr<void>()> beginSurfaceSetup;
        };
    }

    class Camera {
    public:
        explicit Camera(std::string cameraId, CameraOptions options = {});
        ~Camera();
        Camera(const Camera&) = delete;
        Camera& operator=(const Camera&) = delete;

        const CameraInfo& Info() const;
        const CameraState& State() const;
        rt::MutableStateFlow<CameraState>& StateFlow();
        // An empty rect is the normal full-buffer preview; coordinates are specific to each stream.
        rt::MutableStateFlow<ui::IntRect>& PreviewCropFlow();
        rt::MutableStateFlow<ui::IntRect>& PreviewCropFlow(CameraPreviewStream stream);
        const rt::MutableStateFlow<MirrorMode>& PreviewMirrorModeFlow() const;
        // Older Android versions retain OnFrontOnly. Only preview/tap/analysis coordinates change.
        bool SetPreviewMirrorMode(MirrorMode mode);
        MirrorMode VideoMirrorMode() const;
        bool SetVideoMirrorMode(MirrorMode mode);
        // 0 disables extension processing; 100 is the vendor default. The result state
        // updates only when capture results report the applied value. False if not supported.
        bool SetExtensionStrength(int strength);

        // CameraControl.
        void SetZoomRatio(float ratio, CameraDone done = {});
        void SetLinearZoom(float linearZoom, CameraDone done = {});
        void EnableTorch(bool on, CameraDone done = {});
        // Camera2 low-light preview/recording exposure; independent of night-mode stills.
        void EnableLowLightBoost(bool on, CameraDone done = {});
        // Store 1..Info().maxTorchStrengthLevel without lighting a torch that is off.
        // For a lit torch, completion follows a frame from the updated request.
        void SetTorchStrengthLevel(int level, CameraDone done = {});
        void SetExposureCompensationIndex(int index, CameraDone done = {});
        void StartFocusAndMetering(FocusMeteringAction action,
                                   kiln::Function<void(std::optional<FocusMeteringResult>, std::optional<CameraError>)> done = {});
        void CancelFocusAndMetering(CameraDone done = {});
        bool IsFocusMeteringSupported(const FocusMeteringAction& action) const;

        // ImageCapture.
        void SetFlashMode(FlashMode mode);
        void SetScreenFlash(ScreenFlash flash);
        // Still-only crop in upright coordinates at referenceDisplayRotation. Subsequent
        // quarter-turn target changes transpose the ratio. A bound ViewPort takes precedence.
        // Zero for both dimensions clears the crop. Returns false for invalid settings.
        bool SetStillCropAspectRatio(int width, int height, int referenceDisplayRotation = 0);
        FlashMode GetFlashMode() const;
        // Per-session estimate for the current scene/settings. Each component can be
        // unavailable independently. Call on the camera's dispatcher, like its controls.
        ImageCaptureLatencyEstimate GetRealtimeCaptureLatencyEstimate() const;
        // Takes a picture upright for the supplied rotation (Surface.ROTATION_* in degrees),
        // or the sensor rotation when autoRotationEnabled. done runs once on the main thread.
        void TakePicture(OutputFileOptions output, kiln::Function<void(ImageCaptureResult)> done, int displayRotation = 0);
        void TakePictureWithCallbacks(OutputFileOptions output, ImageCaptureCallbacks callbacks, int displayRotation = 0);

        // ImageAnalysis.setAnalyzer: receives borrowed frames and their rotation on an analysis worker.
        // Replacing or clearing the analyzer is a UI-thread operation and waits for a running call.
        // Post results to the UI with a dispatcher taken on the main thread; don't wait on it.
        void SetAnalyzer(kiln::Function<void(const ImageFrame&)> analyzer);
        // Analysis target rotation in degrees (CameraPreview sets it). With auto-rotation it is
        // the fallback until the first valid sensor orientation.
        void SetTargetRotation(int displayRotation);

        // Recorder.prepareRecording(...).start: one recording at a time (another while one runs
        // finalizes at once with RecorderError). withAudio needs android.permission.RECORD_AUDIO.
        // The listener gets every VideoRecordEvent on the main thread.
        Recording StartRecording(FileOutputOptions output, bool withAudio, kiln::Function<void(const VideoRecordEvent&)> listener,
                                 int displayRotation = 0, bool initialMuted = false);
        Recording StartMediaStoreRecording(MediaStoreOutputOptions output, bool withAudio,
                                           kiln::Function<void(const VideoRecordEvent&)> listener,
                                           int displayRotation = 0, bool initialMuted = false);
        Recording StartFileDescriptorRecording(FileDescriptorOutputOptions output, bool withAudio,
                                                kiln::Function<void(const VideoRecordEvent&)> listener,
                                                int displayRotation = 0, bool initialMuted = false);
        Recording StartRecordingWithOptions(RecordingDestination output, RecordingStartOptions options,
                                            kiln::Function<void(const VideoRecordEvent&)> listener);
        // Active recording size, otherwise the preferred size (empty without VideoCapture).
        ui::IntSize VideoSize() const;
        // For an open video binding with ViewPort. In constrained high speed the crop is
        // metadata only, aligned where possible; the codec still receives the full raster.
        std::optional<CameraVideoViewPortInfo> VideoViewPortInfo() const;
        // Negotiated input raster before display/encoder processing, or the virtual
        // video raster for two-camera composition. No result before successful binding.
        // Preview and still use the supplied display target (still prefers auto-rotation).
        // Analysis uses its current target; an active recording reports its source target.
        std::optional<CameraResolutionInfo> ResolutionInfo(CameraResolutionOutput output, int displayRotation = 0) const;
        // Quality of the original configured video stream, never inferred from a codec crop.
        std::optional<Quality> SelectedVideoQuality() const;
        // No result until a feature group is bound; an empty set is a successful selection.
        std::optional<std::vector<OrdinaryCameraFeature>> SelectedFeatures() const;
        // Call once per observer on UI. Delivery is asynchronous on main, and canceled at unbind.
        using FeatureSelectionObserver = kiln::Function<void(std::span<const OrdinaryCameraFeature>)>;
        bool ObserveSelectedFeatures(FeatureSelectionObserver observer) const;

        // The preview's surface (CameraPreview sets it); an empty surface stops the preview.
        void SetPreviewSurface(ui::PlatformSurface surface, ui::IntSize size);
        void SetPreviewSurface(ui::PlatformSurface surface, ui::IntSize size, CameraPreviewStream stream);
        detail::CameraPreviewBinding PreviewBinding(CameraPreviewStream stream) const;
        ui::IntSize PreviewSize() const;   // the size CameraPreview asks for
        ui::IntSize PreviewSize(CameraPreviewStream stream) const;
        LensFacing PreviewLensFacing() const;
        LensFacing PreviewLensFacing(CameraPreviewStream stream) const;
        int PreviewRotationDegrees(int displayRotation) const;
        int PreviewRotationDegrees(int displayRotation, CameraPreviewStream stream) const;

        struct Impl;

    private:
        friend class Recording;
        friend class ConcurrentCamera;
        friend class ConcurrentCameraComposition;
        Camera(std::string cameraId, CameraOptions options, std::shared_ptr<detail::ConcurrentOpen> group, std::size_t slot);
        std::shared_ptr<Impl> m_Impl;
    };

}
