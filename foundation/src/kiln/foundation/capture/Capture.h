#pragma once

// The camera as plain values and callbacks, for languages other than C++ (kiln_camera.h): every option,
// what a camera can do, images and recordings with everything they say, effects, and two cameras at
// once. C++ apps use kiln/media/Camera.h.
//
// The app needs android.permission.CAMERA granted first, and RECORD_AUDIO for a recording with sound.

#include "kiln/Internal.h"
#include "kiln/LongLived.h"
#include "kiln/foundation/Compose.h"
#include "kiln/media/Camera.h"
#include "kiln/media/CameraHdrVideo.h"
#include "kiln/media/CameraHighSpeed.h"
#include "kiln/media/CameraSessionQuery.h"
#include "kiln/media/ConcurrentCamera.h"
#include "kiln/media/OverlayEffect.h"
#include "kiln/media/RecordingFormat.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kiln::foundation::capture {

    class Camera;

    // --- What cameras there are, and what they can do ---------------------------------------------

    struct FrameRates { int minimum = 0, maximum = 0; };        // 0: not said
    enum class CameraSizesOf { Preview, Jpeg, Yuv, JpegUltraHdr, Raw, MaximumResolutionJpeg };
    struct CameraNumbers {
        media::LensFacing facing = media::LensFacing::Back;
        int sensorOrientation = 0;          // clockwise degrees that turn the sensor's image upright
        ui::IntRect activeArray;            // the sensor's pixels, which regions are in
        float minZoomRatio = 1, maxZoomRatio = 1;
        int exposureCompensationMin = 0, exposureCompensationMax = 0;
        int exposureCompensationStepNumerator = 0, exposureCompensationStepDenominator = 1;    // EV an index
        int maxFocusRegions = 0, maxExposureRegions = 0, maxWhiteBalanceRegions = 0;
        bool hasFlashUnit = false, exposureLock = false, whiteBalanceLock = false, zeroShutterLag = false;
        bool rawWithJpeg = false, privateAnalysis = false, lowLightBoost = false, nightModeIndicator = false;
        bool previewStabilization = false, videoStabilization = false;
        int defaultTorchStrengthLevel = 1, maxTorchStrengthLevel = 1;    // 1: the torch has one strength
    };
    struct HighSpeedMode {
        media::Quality quality = media::Quality::Hd;
        ui::IntSize videoSize;
        int minFrameRate = 0, maxFrameRate = 0;
        int bitRate = 0;
    };
    class CameraDetails {
    public:
        explicit CameraDetails(media::CameraInfo i) : m_I(std::move(i)) {}
        std::string Id() const { return m_I.id; }
        CameraNumbers Numbers() const;
        // In the sensor's orientation. Empty: it has no such output.
        std::vector<ui::IntSize> Sizes(CameraSizesOf of) const;
        // CONTROL_AF_MODE_* and CONTROL_AE_MODE_*.
        std::vector<int> FocusModes() const { return m_I.afModes; }
        std::vector<int> ExposureModes() const { return m_I.aeModes; }
        int FrameRateCount() const { return int(m_I.targetFrameRateRanges.size()); }
        FrameRates FrameRateAt(int index) const;
        // Its field of view beside that of the first camera of its side: 2 sees half as wide.
        float IntrinsicZoomRatio() const { return m_I.IntrinsicZoomRatio(); }
        // The qualities it records, best first; in one format if that is given ("video/hevc").
        std::vector<media::Quality> Qualities(const std::string& videoMimeType = {}) const;
        ui::IntSize QualitySize(media::Quality quality) const { return media::QualitySize(m_I, quality); }
        // The lenses behind it, for CameraOptions::physicalCameras. Of one, only the side, the
        // orientation, the sizes and the active array are known.
        std::vector<std::string> PhysicalIds() const;
        std::optional<CameraDetails> PhysicalCamera(const std::string& id) const;
        // The cameras that can be open together with it.
        std::vector<std::string> PairsWith() const;
        int HighSpeedCount() const;
        HighSpeedMode HighSpeedAt(int index) const;
        int DynamicRangeCount() const;
        media::CameraDynamicRangeProfile DynamicRangeAt(int index) const;
        KILN_INTERNAL const media::CameraInfo& Get() const { return m_I; }
    private:
        media::CameraInfo m_I;
    };
    std::vector<std::string> CameraIds();
    std::optional<CameraDetails> CameraDetailsOf(const std::string& id);
    std::optional<CameraDetails> FindCamera(media::LensFacing facing);
    std::optional<CameraDetails> FindAnyCamera();

    // A way to record HDR video: a range of the camera and an encoder that takes it.
    class HdrProfile {
    public:
        explicit HdrProfile(media::HdrVideoProfile p) : m_P(std::move(p)) {}
        media::Quality Quality() const { return m_P.quality; }
        ui::IntSize Size() const { return m_P.size; }
        media::DynamicRange Range() const { return m_P.range; }
        std::string CodecName() const { return m_P.codecName; }
        std::string MimeType() const { return m_P.mimeType; }
        int FrameRate() const { return m_P.frameRate; }
        int BitRate() const { return m_P.bitRate; }
        int MinBitRate() const { return m_P.minimumBitRate; }
        int MaxBitRate() const { return m_P.maximumBitRate; }
        int CodecProfile() const { return m_P.codecProfile; }       // MediaCodecInfo's number
    private:
        media::HdrVideoProfile m_P;
    };
    class HdrProfiles {
    public:
        explicit HdrProfiles(std::vector<media::HdrVideoProfile> all) : m_All(std::move(all)) {}
        int Count() const { return int(m_All.size()); }
        HdrProfile At(int index) const { return HdrProfile(m_All.at(std::size_t(index))); }
    private:
        std::vector<media::HdrVideoProfile> m_All;
    };
    HdrProfiles HdrProfilesOf(const std::string& cameraId, media::HdrVideoProfileSource source = media::HdrVideoProfileSource::CamcorderProfile);

    // What the phone maker's own processing (night, portrait ...) gives on a camera.
    struct ExtensionControls {
        bool zoomRatio = false, cropRegion = false, autofocus = false, focusRegions = false, exposureRegions = false, whiteBalanceRegions = false;
        bool flash = false, torch = false, exposureCompensation = false, exposureLock = false, whiteBalanceLock = false;
        bool strength = false, currentMode = false, postview = false, progress = false;
        std::optional<std::int64_t> minLatencyMs, maxLatencyMs;     // of an image; none: not known
    };
    class CameraExtension {
    public:
        CameraExtension(media::CameraExtensionCapabilities c, std::optional<media::CaptureLatencyRange> latency) : m_C(std::move(c)), m_Latency(latency) {}
        std::vector<ui::IntSize> Sizes(CameraSizesOf of) const;
        ExtensionControls Controls() const;
    private:
        media::CameraExtensionCapabilities m_C;
        std::optional<media::CaptureLatencyRange> m_Latency;
    };
    // None: this camera does not have it.
    std::optional<CameraExtension> ExtensionOf(const std::string& cameraId, media::ExtensionMode mode);

    // Asks the system whether a camera can give these at once, without opening it (Android 15). It
    // can take a moment.
    struct CameraSessionStream {
        media::CameraSessionStreamKind kind = media::CameraSessionStreamKind::Preview;
        ui::IntSize streamSize;
        std::string physicalCameraId;
        std::int64_t dynamicRangeProfile = 1;       // DynamicRangeAt's id
        std::int64_t streamUseCase = 0;             // SCALER_AVAILABLE_STREAM_USE_CASES_*
    };
    struct CameraSessionQuestion {
        std::vector<CameraSessionStream> streams;
        std::optional<media::StabilizationMode> stabilization;
        FrameRates frameRates;
        bool highSpeed = false;
    };
    media::CameraSessionSupport CanOpen(const std::string& cameraId, const CameraSessionQuestion& session);

    // The formats this device records in, for VideoCaptureOptions.
    std::vector<std::string> RecordingVideoMimeTypes();
    std::vector<std::string> RecordingAudioMimeTypes();
    int DefaultVideoBitrate(ui::IntSize size, int frameRate = 30);
    int DefaultAudioBitrate(int channels, int sampleRate);
    // Zoom for a slider: 0 the widest, 1 the closest, even in how much is seen.
    float LinearZoomOf(float zoomRatio, float minZoomRatio, float maxZoomRatio);
    float ZoomRatioOf(float linearZoom, float minZoomRatio, float maxZoomRatio);
    // The law or the maker wants a sound with every image here.
    bool MustPlayShutterSound();
    // Tells of the cameras there are, and then of each one that is plugged in or out, while the
    // content shows.
    void OnCameraPresence(kiln::Function<void(const std::string& id, bool present)> onChange, rt::Key key = {});

    // --- Opening one ------------------------------------------------------------------------------

    // Which size an output has.
    struct CameraSizeChoice {
        media::ResolutionAspectRatio aspect = media::ResolutionAspectRatio::Ratio4By3;
        media::AspectRatioFallback aspectFallback = media::AspectRatioFallback::Auto;
        std::optional<media::ResolutionStrategy> near;      // none: the largest
        bool preferHigherResolution = false;                // sizes that take longer, too
        // Another order: the size with the highest number is taken first, one below 0 never. Sizes are
        // in the sensor's orientation; rotationDegrees turns them upright.
        kiln::Function<int(ui::IntSize size, int rotationDegrees)> rank;
    };
    struct ImageCaptureOptions {
        media::CaptureMode captureMode = media::CaptureMode::MinimizeLatency;
        media::FlashMode flashMode = media::FlashMode::Off;
        int jpegQuality = 0;                // 1..100; 0: by the capture mode
        float targetAspectRatio = 0;        // width / height as the sensor sees it; 0: the largest size
        bool postview = false;              // TakeImageEvents::onPostview, where the extension has it
        media::ImageCaptureFormat format = media::ImageCaptureFormat::Jpeg;
        bool ultraHighResolution = false;   // every pixel of a very large sensor; slower
        std::optional<CameraSizeChoice> imageSize, postviewSize;
        // For FlashMode::Screen: light the screen, then call ScreenFlashReady with the ticket, from any
        // thread. The image is taken at `untilMs` (Unix time) in any case.
        kiln::Function<void(std::int64_t untilMs, std::uint64_t ticket)> onScreenFlash;
        kiln::Function<void()> onScreenFlashEnd;
    };
    void ScreenFlashReady(std::uint64_t ticket);
    struct ImageAnalysisOptions {
        media::AnalysisFormat format = media::AnalysisFormat::Yuv420;
        ui::IntSize targetSize{ 640, 480 };
        media::AnalysisBackpressure backpressure = media::AnalysisBackpressure::KeepOnlyLatest;
        int queueDepth = 6;                 // BlockProducer: frames that wait
        bool upright = false;               // turns the pixels, not only their number
        media::AnalysisCoordinates coordinates = media::AnalysisCoordinates::Original;     // CameraFrame::CoordinateTransform's
        media::CameraPreviewStream viewfinder = media::CameraPreviewStream::Primary;
        std::optional<bool> onePixelShift;
        std::optional<CameraSizeChoice> frameSize;       // instead of targetSize
    };
    struct AudioFormat {
        int sampleRate = 0, channels = 0;
        media::PcmEncoding encoding = media::PcmEncoding::Pcm16;
    };
    // A piece of a recording's sound, on the audio thread.
    class RecordedSound {
    public:
        RecordedSound(const AudioFormat& f, std::span<const std::byte> in, std::vector<std::byte>& out) : m_F(f), m_In(in), m_Out(out) {}
        AudioFormat Format() const { return m_F; }
        void* Data() const { return const_cast<std::byte*>(m_In.data()); }      // to read, during the call
        std::int64_t Size() const { return std::int64_t(m_In.size()); }
        std::vector<std::uint8_t> Bytes() const;
        // What goes on instead; without it the piece goes on as it is.
        void ReplaceWith(const std::vector<std::uint8_t>& bytes);
        KILN_INTERNAL bool Replaced() const { return m_Replaced; }
    private:
        AudioFormat m_F;
        std::span<const std::byte> m_In;
        std::vector<std::byte>& m_Out;
        bool m_Replaced = false;
    };
    // Changes the sound of a recording between the microphone and the encoder.
    struct RecordedSoundStep {
        // Before the recording: what comes in. Change it to what comes out of here; the last step has
        // to give 16-bit sound. false: cannot, and the recording has no sound.
        kiln::Function<bool(AudioFormat& format)> onStart;
        kiln::Function<void(RecordedSound& sound)> onSound;
        kiln::Function<void()> onFlush;     // the next piece does not follow the last
        kiln::Function<void()> onEnd;
    };
    struct VideoCaptureOptions {
        std::vector<media::Quality> qualities{ media::Quality::Fhd, media::Quality::Hd, media::Quality::Sd };     // the best first
        media::FallbackRule fallback = media::FallbackRule::HigherOrLower;                  // when it has none of them
        media::Quality fallbackQuality = media::Quality::Fhd;
        int videoBitrate = 0;               // 0: by the size
        std::optional<bool> stabilization;
        int audioBitrate = 0, audioChannels = 0, audioSampleRate = 0;       // 0: the device's own
        std::string videoMimeType, audioMimeType;       // empty: the device's own
        std::vector<RecordedSoundStep> soundSteps;
        media::HdrVideoProfileSource hdrProfileSource = media::HdrVideoProfileSource::CamcorderProfile;
        media::MirrorMode mirror = media::MirrorMode::Off;
    };
    struct HighSpeedOptions {
        FrameRates frameRates;              // one of HighSpeedAt's; none: 120 if it can
        bool withPreview = true;
        bool slowMotion = false;            // plays at 30 images a second
    };
    // What a session should have, for CameraOptions::required and preferred.
    enum class CameraFeatureKind { Stabilization, FrameRates, Quality, ImageFormat, Hlg10 };
    struct CameraFeature {
        CameraFeatureKind kind = CameraFeatureKind::Hlg10;
        media::StabilizationMode stabilization = media::StabilizationMode::Off;
        int minFrameRate = 0, maxFrameRate = 0;
        media::Quality quality = media::Quality::Hd;
        media::ImageCaptureFormat imageFormat = media::ImageCaptureFormat::Jpeg;
    };

    // The camera's frames on their way through an effect.
    class CameraEffectStream {
    public:
        explicit CameraEffectStream(const media::SurfaceProcessor::Stream& s, std::int64_t session = 0) : m_S(s), m_Session(session) {}
        ui::IntSize Size() const { return m_S.size; }
        void* Output() const { return m_S.output.nativeWindow; }        // an ANativeWindow*: draw every frame here
        bool ForPreview() const { return (m_S.targets & media::CameraEffectTargets::Preview) != media::CameraEffectTargets::None; }
        bool ForVideo() const { return (m_S.targets & media::CameraEffectTargets::VideoCapture) != media::CameraEffectTargets::None; }
        bool ForImages() const { return (m_S.targets & media::CameraEffectTargets::ImageCapture) != media::CameraEffectTargets::None; }
        int SensorOrientation() const { return m_S.sensorOrientation; }
        bool IsFrontFacing() const { return m_S.frontFacing; }
        // 3 x 3 by rows, from the sensor's active array to a frame; empty: not known.
        std::vector<float> SensorToBuffer() const;
        media::DynamicRange Range() const { return m_S.dynamicRange; }
        std::int64_t CameraProfile() const { return std::int64_t(m_S.cameraProfile); }
        // When the output is not the input as it is: its size (0 x 0: the same), and how the frame is
        // turned, mirrored and cut for it.
        ui::IntSize OutputSize() const { return m_S.outputSize; }
        int OutputRotationDegrees() const { return m_S.outputRotationDegrees; }
        bool IsOutputMirrored() const { return m_S.outputMirrored; }
        bool IsOutputMirroredVertically() const { return m_S.outputMirroredVertically; }
        ui::IntRect OutputCrop() const { return m_S.outputCrop; }
        // The shared session it belongs to; 0: none.
        std::int64_t Session() const { return m_Session; }
    private:
        const media::SurfaceProcessor::Stream& m_S;
        std::int64_t m_Session;
    };
    // Changes the camera's image. Either onImage, for images alone, or the functions that draw the
    // preview's and the recording's frames with OpenGL or Vulkan.
    struct CameraEffect {
        bool preview = false, video = false, images = false;
        // The image to keep instead, on a background thread. It is as the sensor saw it:
        // rotationDegrees clockwise makes it upright. None: the capture fails.
        kiln::Function<gfx::ImageBitmap(const gfx::ImageBitmap& image, int rotationDegrees)> onImage;
        // The surface the camera is to draw in (an ANativeWindow*) of the stream's size; none: it cannot.
        kiln::Function<void*(CameraEffectStream& stream)> onStart;
        kiln::Function<void(CameraEffectStream& stream)> onStop;             // stop drawing before it returns
        kiln::Function<bool(CameraEffectStream& stream)> onTransform;        // turned or mirrored while it runs; false: cannot
        kiln::Function<bool(media::DynamicRange range)> takesRange;    // none: ordinary 8-bit colour
        bool cropsOutput = false;           // it handles CameraEffectStream::OutputCrop
        // One input for the preview and the recording of an HDR camera (SharedSurfaceProcessor). The
        // session's number is in the streams.
        kiln::Function<void*(CameraEffectStream& input)> onShare;
        kiln::Function<bool(CameraEffectStream& output)> onShareOutput, onShareTransform;
        kiln::Function<void(std::int64_t session, bool preview, bool video)> onShareOutputEnd;
        kiln::Function<void(std::int64_t session)> onShareEnd;
        kiln::Function<void(const std::string& message)> onError;
        bool inputIsSurfaceTexture = false;
    };

    // A frame that is about to be drawn, with what goes over it.
    class CameraDrawnFrame {
    public:
        explicit CameraDrawnFrame(media::OverlayFrame& f) : m_F(f) {}
        ui::IntSize Size() const { return m_F.Size(); }
        std::int64_t TimestampNanos() const { return m_F.TimestampNanos(); }       // CameraFrame::TimestampNanos of the same moment
        // The frame and what is drawn are as the sensor sees them: turned this much clockwise they are
        // upright on a display in that rotation.
        int RotationDegrees(int displayRotation = 0) const { return m_F.RotationDegrees(displayRotation); }
        bool IsFrontFacing() const { return m_F.FrontFacing(); }
        std::vector<float> SensorToBuffer() const;
        // What is over the frames from here on, in this frame's pixels. Draw only something new: the last
        // drawing stays.
        void DrawOver(kiln::Function<void(ui::DrawScope& scope)> draw) { m_F.DrawOverlay(draw); }
    private:
        media::OverlayFrame& m_F;
    };
    // Draws over the camera's frames with a canvas; give it in CameraOptions::overlays.
    class CameraOverlay {
    public:
        CameraOverlay(media::CameraEffectTargets targets, int queueDepth, const ui::Owner& owner, kiln::Function<bool(CameraDrawnFrame&)> onDraw,
                kiln::Function<void(const std::string&)> onError);
        // With a queue: draws the frame of this moment, and forgets the older ones.
        void DrawFrame(std::int64_t timestampNanos, kiln::Function<void(media::OverlayEffect::DrawResult result)> done = {}) { m_Effect.DrawFrame(timestampNanos, std::move(done)); }
        KILN_INTERNAL const std::shared_ptr<media::CameraEffect>& Get() const { return m_Effect.Effect(); }
    private:
        media::OverlayEffect m_Effect;
    };
    struct CameraOverlayTargets { bool preview = true, video = true, images = false; int queueDepth = 0; };     // a queue: frames wait for DrawFrame
    // onDraw: before each frame; false leaves the frame out.
    std::shared_ptr<CameraOverlay> RememberCameraOverlay(const CameraOverlayTargets& targets, kiln::Function<bool(CameraDrawnFrame& frame)> onDraw,
                                             kiln::Function<void(const std::string& message)> onError = {}, rt::Key key = {});

    struct CameraOptions {
        std::optional<ImageCaptureOptions> images;       // for TakeImage
        std::optional<ImageAnalysisOptions> analysis;    // for SetAnalyzer
        std::optional<VideoCaptureOptions> video;          // for StartRecording
        std::vector<CameraEffect> effects;                // at most one for each output
        std::vector<std::shared_ptr<CameraOverlay>> overlays;
        media::ExtensionMode extension = media::ExtensionMode::None;
        media::PhysicalCameraOutputs physicalCameras;
        bool autoRotation = false;                  // images, analysis and recordings follow how the device is held
        std::optional<HighSpeedOptions> highSpeed;
        std::optional<media::HdrVideoOptions> hdrVideo;
        std::optional<bool> previewStabilization;
        FrameRates frameRates;                      // one of FrameRateAt's
        std::vector<CameraFeature> required, preferred;   // the most important first
        bool videoOnly = false;                     // no preview, with required or preferred
        std::optional<CameraSizeChoice> previewSize;
        int sizeRotationDegrees = 0;                // the display's rotation, for the choice of sizes
        std::optional<media::CameraViewPort> viewPort;      // the part all outputs show
        media::MirrorMode previewMirror = media::MirrorMode::OnFrontOnly;
        std::optional<std::int64_t> openRetryMs;    // how long it tries to open; none: the app's usual
        std::optional<bool> forceRepeatingStream;
    };
    // For all cameras opened later. -1: the usual, 0: never again.
    bool SetDefaultOpenRetry(std::int64_t milliseconds);
    void SetDefaultForceRepeatingStream(bool enabled);

    // --- The open camera --------------------------------------------------------------------------

    // How it is now.
    struct CameraState {
        media::CameraState::Type type = media::CameraState::Type::PendingOpen;
        media::CameraState::Error error = media::CameraState::Error::None;
        std::string errorMessage;
        float zoomRatio = 1, minZoomRatio = 1, maxZoomRatio = 1;
        float linearZoom = 0;                   // 0 the widest .. 1 the closest, for a slider
        float activeIntrinsicZoomRatio = 1;     // of the lens it uses now
        int exposureCompensation = 0, minExposureCompensation = 0, maxExposureCompensation = 0;     // both 0: it has none
        int exposureStepNumerator = 0, exposureStepDenominator = 1;     // EV of one step
        bool torchOn = false;
        int torchStrengthLevel = 0;
        media::LowLightBoostState lowLightBoost = media::LowLightBoostState::Off;
        media::NightModeIndicator nightMode = media::NightModeIndicator::Unknown;
        // As the camera says it is, StabilizationMode's number; none: it does not say.
        std::optional<int> stabilization;
        std::optional<int> extensionStrength;
        std::optional<int> extensionMode;       // ExtensionMode's number: what an automatic extension does now
    };
    struct FocusPoint {
        float x = 0.5f, y = 0.5f, area = 0.15f;     // 0..1 as the sensor sees it
        std::optional<float> surfaceAspectRatio;
        bool focus = true, exposure = true, whiteBalance = true;
    };
    struct FocusOptions {
        std::int64_t cancelAfterMs = 5000;  // then by itself again; 0: never
        bool lockFocus = true, lockExposure = false, lockWhiteBalance = false;
    };
    // The point for a touch on a viewfinder of the app's own, of size `element` px.
    FocusPoint FocusPointOf(ui::Offset touch, ui::IntSize element, int rotationDegrees, bool mirrored, ui::IntSize previewSize);
    // How long an image takes now; none: not known.
    struct ImageLatency { std::optional<std::int64_t> captureMs, processingMs; };
    // What an output has: none before it is open, or without that output.
    struct CameraOutputNumbers {
        bool open = false;
        ui::IntSize bufferSize;
        ui::IntRect crop;
        int rotationDegrees = 0;
    };

    // --- Images ---------------------------------------------------------------------------------

    enum class GalleryValueKind { Null, Bool, I64, F64, Text, Bytes };
    // A column of the device's media library, such as "_display_name" or "relative_path".
    struct GalleryValue {
        std::string column;
        GalleryValueKind kind = GalleryValueKind::Text;
        std::string text;
        std::int64_t i64 = 0;               // also a Bool
        double f64 = 0;
        std::vector<std::uint8_t> bytes;
    };
    struct GalleryEntry {
        std::string collection;             // a content: address; empty: the device's shared images or videos
        std::vector<GalleryValue> values;
    };
    // The bytes of an image, during the call.
    class ImageBytes {
    public:
        explicit ImageBytes(std::span<const std::uint8_t> b) : m_B(b) {}
        void* Data() const { return const_cast<std::uint8_t*>(m_B.data()); }        // to read
        std::int64_t Size() const { return std::int64_t(m_B.size()); }
        std::vector<std::uint8_t> Copy() const { return { m_B.begin(), m_B.end() }; }
    private:
        std::span<const std::uint8_t> m_B;
    };
    // Where one goes: the first of these that is given. None: its bytes are in the result.
    struct ImagePlace {
        std::string file;
        std::optional<GalleryEntry> gallery;
        kiln::Function<bool(ImageBytes& bytes)> write;       // on a background thread; false: failed
    };
    struct ImageLocation {
        double latitude = 0, longitude = 0;
        std::optional<float> altitudeMeters, speedMetersPerSecond;
        std::optional<std::int64_t> timeMs;
        std::string provider;
    };
    struct TakeImageOptions {
        ImagePlace place;                 // the JPEG, or the DNG if that is all there is
        ImagePlace rawPlace;              // the DNG beside a JPEG
        bool mirrored = false, upsideDown = false;      // written in a saved JPEG
        std::optional<ImageLocation> location;
        int displayRotation = 0;            // with autoRotation the device's own
    };
    class TakenImage {
    public:
        explicit TakenImage(media::ImageCaptureResult r) : m_R(std::move(r)) {}
        bool IsOk() const { return m_R.error == media::ImageCaptureResult::Error::None; }
        media::ImageCaptureResult::Error Error() const { return m_R.error; }
        std::string Message() const { return m_R.message; }
        std::string SavedUri() const { return m_R.savedUri; }
        std::string SavedRawUri() const { return m_R.savedRawUri; }
        std::vector<std::uint8_t> Jpeg() const { return m_R.jpeg; }
        std::vector<std::uint8_t> Dng() const { return m_R.dng; }
        media::ImageCaptureFormat Format() const { return m_R.format; }
        int RotationDegrees() const { return m_R.rotationDegrees; }
        media::FlashState Flash() const { return m_R.flashState; }
        // Of bytes: the part the view port shows; empty: all.
        ui::IntRect Crop() const { return m_R.cropRect; }
        ui::IntRect RawCrop() const { return m_R.rawCropRect; }
    private:
        media::ImageCaptureResult m_R;
    };
    struct TakeImageEvents {
        kiln::Function<void()> onStarted;                   // the moment it is taken
        kiln::Function<void(int percent)> onProgress;
        kiln::Function<void(const gfx::ImageBitmap& image)> onPostview;      // a quick one to show meanwhile
        kiln::Function<void(TakenImage& result)> onDone;
    };
    // --- Frames to look at ------------------------------------------------------------------------

    // A camera frame, during the call. Yuv420: Y, U and V; Rgba8888: one plane; Nv21: Y, and V and U
    // that share theirs; Private: a hardware buffer alone.
    class CameraFrame {
    public:
        explicit CameraFrame(const media::ImageFrame& f) : m_F(f) {}
        ui::IntSize Size() const { return { m_F.width, m_F.height }; }
        media::AnalysisFormat Format() const { return m_F.format; }
        int PlaneCount() const { return m_F.planeCount; }
        void* PlaneData(int plane) const { return const_cast<std::uint8_t*>(At(plane).data); }      // to read
        std::int64_t PlaneSize(int plane) const { return std::int64_t(At(plane).size); }
        int RowStride(int plane) const { return At(plane).rowStride; }
        int PixelStride(int plane) const { return At(plane).pixelStride; }
        std::vector<std::uint8_t> PlaneBytes(int plane) const { return { At(plane).data, At(plane).data + At(plane).size }; }
        // Red, green, blue and opacity, a byte each, row by row.
        std::vector<std::uint8_t> Rgba() const;
        std::int64_t TimestampNanos() const { return m_F.timestampNs; }
        int RotationDegrees() const { return m_F.rotationDegrees; }        // clockwise, to stand upright
        ui::IntRect Crop() const { return m_F.cropRect; }
        void* HardwareBuffer() const { return m_F.hardwareBuffer; }        // an AHardwareBuffer*
        // 3 x 3 by rows; empty: not known. CoordinateTransform is what ImageAnalysisOptions::coordinates asks for.
        std::vector<float> SensorToBuffer() const;
        std::vector<float> CoordinateTransform() const;
        media::FlashState Flash() const { return m_F.flashState; }
    private:
        const media::ImagePlane& At(int plane) const { return m_F.planes.at(std::size_t(plane)); }
        const media::ImageFrame& m_F;
    };
    // --- Recordings -------------------------------------------------------------------------------

    struct RecordingOptions {
        // Where it goes: the first of these that is given. A descriptor is the app's, and can be closed
        // when StartRecording returns.
        std::string file;
        std::optional<int> descriptor;
        std::optional<GalleryEntry> gallery;
        bool withSound = false, muted = false;
        int displayRotation = 0;
        std::int64_t maxBytes = 0, maxDurationMs = 0;       // 0: none
        std::optional<media::RecordingLocation> location;
        bool persistent = false;            // goes on without a camera, until another takes over
    };
    class RecordingEvent {
    public:
        explicit RecordingEvent(const media::VideoRecordEvent& e) : m_E(e) {}
        media::VideoRecordEvent::Type Type() const { return m_E.type; }
        std::int64_t DurationNanos() const { return m_E.stats.recordedDurationNanos; }
        std::int64_t Bytes() const { return m_E.stats.numBytesRecorded; }
        media::RecordingStats::AudioState AudioState() const { return m_E.stats.audioState; }
        double AudioAmplitude() const { return m_E.stats.audioAmplitude; }     // 0..1
        // Of the last event, Finalize.
        media::VideoRecordEvent::Error Error() const { return m_E.error; }
        std::string Message() const { return m_E.message; }
        std::string OutputUri() const { return m_E.outputUri; }
    private:
        media::VideoRecordEvent m_E;
    };
    // Camera::StartRecording gives a number for each. Once it is over these do nothing.
    void PauseRecording(std::int64_t recording);
    void ResumeRecording(std::int64_t recording);
    void MuteRecording(std::int64_t recording, bool muted);
    void StopRecording(std::int64_t recording);
    bool IsRecordingActive(std::int64_t recording);
    bool IsRecordingPersistent(std::int64_t recording);
    // Of a persistent one: without a camera from now, and with this one again. Gives why not; empty: done.
    std::string DetachRecording(std::int64_t recording);
    std::string AttachRecording(std::int64_t recording, Camera& camera);

    // --- The camera ----------------------------------------------------------------------------------

    // A camera that is open, or opening. Its calls wait for that by themselves.
    class Camera : public LongLived {
    public:
        // Content that asks runs again when it changes.
        CameraState Status();
        std::string Id() { return Get().Info().id; }        // for CameraDetailsOf

        // `done` gets why it could not; empty: it is done.
        void SetZoomRatio(float ratio, kiln::Function<void(const std::string& error)> done = {});
        void SetLinearZoom(float zoom, kiln::Function<void(const std::string& error)> done = {});
        void SetTorchEnabled(bool enabled, kiln::Function<void(const std::string& error)> done = {});
        void SetTorchStrengthLevel(int level, kiln::Function<void(const std::string& error)> done = {});
        void SetLowLightBoostEnabled(bool enabled, kiln::Function<void(const std::string& error)> done = {});
        void SetExposureCompensation(int index, kiln::Function<void(const std::string& error)> done = {});
        // error: empty if it could be tried.
        void StartFocus(const std::vector<FocusPoint>& points, const FocusOptions& options = {}, kiln::Function<void(bool focused, const std::string& error)> done = {});
        void CancelFocus(kiln::Function<void(const std::string& error)> done = {});
        bool CanFocus(const std::vector<FocusPoint>& points);
        void SetFlashMode(media::FlashMode mode) { Get().SetFlashMode(mode); }
        media::FlashMode FlashMode() { return Get().GetFlashMode(); }

        // false: not possible with this camera.
        bool SetPreviewMirror(media::MirrorMode mode) { return Get().SetPreviewMirrorMode(mode); }
        media::MirrorMode PreviewMirror() { return Get().PreviewMirrorModeFlow().Value(); }
        bool SetVideoMirror(media::MirrorMode mode) { return Get().SetVideoMirrorMode(mode); }
        media::MirrorMode VideoMirror() { return Get().VideoMirrorMode(); }
        bool SetExtensionStrength(int strength) { return Get().SetExtensionStrength(strength); }       // 0..100
        // Cuts images to this shape, as they stand on a display in that rotation; 0 x 0: whole again.
        bool SetImageShape(ui::IntSize shape, int displayRotation = 0) { return Get().SetStillCropAspectRatio(shape.width, shape.height, displayRotation); }

        ImageLatency GetImageLatency();
        CameraOutputNumbers Output(media::CameraResolutionOutput output, int displayRotation = 0);
        ui::IntSize PreviewSize(media::CameraPreviewStream stream = media::CameraPreviewStream::Primary) { return Get().PreviewSize(stream); }
        int PreviewRotation(int displayRotation, media::CameraPreviewStream stream = media::CameraPreviewStream::Primary) { return Get().PreviewRotationDegrees(displayRotation, stream); }
        // The quality it records in, Quality's number; none: it does not record.
        std::optional<int> VideoQuality();
        // Those of required and preferred it has, once it is open.
        int SelectedFeatureCount();
        CameraFeature SelectedFeatureAt(int index);

        void TakeImage(const TakeImageOptions& options = {}, const TakeImageEvents& events = {});
        // On a thread of the camera's. No function: none any more. It waits for one that runs.
        void SetAnalyzer(kiln::Function<void(CameraFrame& frame)> onFrame);
        void SetAnalysisRotation(int displayRotation) { Get().SetTargetRotation(displayRotation); }
        // The number PauseRecording and the others take.
        std::int64_t StartRecording(const RecordingOptions& options, kiln::Function<void(RecordingEvent& event)> onEvent = {});

        KILN_INTERNAL media::Camera& Get();
        // Another takes its place when its options change.
        KILN_INTERNAL void Set(media::Camera* camera) { m_C = camera; }
    private:
        media::Camera* m_C = nullptr;
    };
    // The camera open while the content shows. Its options count when it opens: it opens again when
    // `cameraId` or `input` changes, and stays the same value.
    Camera& RememberCamera(const std::string& cameraId, const CameraOptions& options = {}, rt::Key input = {}, rt::Key key = {});
    struct CameraViewfinderOptions {
        bool tapToFocus = true, pinchToZoom = true;
        kiln::Function<void(bool focused)> onTapToFocus;
        media::CameraPreviewStream stream = media::CameraPreviewStream::Primary;     // Secondary: the second lens's
    };
    // What the camera sees.
    void CameraViewfinder(const Modifier& modifier, Camera& camera, const CameraViewfinderOptions& options = {}, rt::Key key = {});

    // --- Two cameras ------------------------------------------------------------------------------

    // Two cameras open at once, each with its own options.
    class CameraPair : public LongLived {
    public:
        CameraPair(const std::string& first, const CameraOptions& firstOptions, const std::string& second, const CameraOptions& secondOptions);
        bool IsOpen() const { return m_Pair != nullptr; }
        std::string Error() const { return m_Error; }      // why it is not
        // Only if IsOpen.
        Camera& First();
        Camera& Second();
    private:
        std::unique_ptr<media::ConcurrentCamera> m_Pair;
        Camera m_First, m_Second;
        std::string m_Error;
    };
    // CameraDetails::PairsWith says which go together.
    CameraPair& RememberCameraPair(const std::string& first, const CameraOptions& firstOptions, const std::string& second,
                                   const CameraOptions& secondOptions, rt::Key input = {}, rt::Key key = {});

    struct CameraMixOptions {
        VideoCaptureOptions video;
        media::CameraCompositionSettings first, second;     // where each image is
        bool autoRotation = false;
        std::vector<CameraEffect> effects;
        std::vector<std::shared_ptr<CameraOverlay>> overlays;
        std::optional<media::CameraViewPort> viewPort;
    };
    // Two cameras in one image, to see and to record.
    class CameraMix : public LongLived {
    public:
        CameraMix(const std::string& first, const std::string& second, const CameraMixOptions& options);
        bool IsOpen() const { return m_Mix != nullptr; }
        std::string Error() const { return m_Error; }
        CameraState Status() const;
        bool SetPlaces(const media::CameraCompositionSettings& first, const media::CameraCompositionSettings& second);
        std::int64_t StartRecording(const RecordingOptions& options, kiln::Function<void(RecordingEvent& event)> onEvent = {});
        KILN_INTERNAL media::ConcurrentCameraComposition& Get();
    private:
        std::unique_ptr<media::ConcurrentCameraComposition> m_Mix;
        std::string m_Error;
    };
    CameraMix& RememberCameraMix(const std::string& first, const std::string& second, const CameraMixOptions& options, rt::Key input = {}, rt::Key key = {});
    void CameraMixViewfinder(const Modifier& modifier, CameraMix& mix, rt::Key key = {});

}
