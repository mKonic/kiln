// Camera: CameraX's ZoomMath, FocusMeteringControl's regions and results, the controls' rules,
// and ImageCapture's pipeline (CapturePipeline's 3A, the queue, saving), through a fake camera2.
#include "Check.h"

#include "kiln/foundation/VideoSurface.h"
#include "kiln/foundation/capture/Capture.h"
#include "kiln/graphics/Image.h"
#include "kiln/ui/Pointer.h"
#include "kiln/media/Camera.h"
#include "kiln/media/CameraJpeg.h"
#include "kiln/media/OverlayEffect.h"
#include "kiln/media/CameraExtensions.h"
#include "kiln/media/CameraHighSpeed.h"
#include "kiln/media/CameraHdrVideo.h"
#include "kiln/media/CameraSessionQuery.h"
#include "kiln/media/ConcurrentCamera.h"
#include "kiln/media/internal/CameraAutoRotation.h"
#include "kiln/media/internal/CameraAnalysisTransform.h"
#include "kiln/media/internal/CameraStillCrop.h"
#include "kiln/media/internal/AudioEncoderDelay.h"
#include "kiln/media/internal/RecordingAudioClock.h"
#include "kiln/media/internal/RecordingAudioQueue.h"
#include "kiln/media/internal/RecordingCodecInput.h"
#include "kiln/media/internal/RecordingFrameMatch.h"
#include "kiln/media/internal/RecordingLimits.h"
#include "kiln/media/internal/RecordingPresentationTime.h"
#include "kiln/media/internal/AudioProcessingPipeline.h"
#include "kiln/media/internal/RecordingTimebase.h"
#include "kiln/media/internal/StillImageMatch.h"
#include "kiln/media/internal/CameraFlashState.h"
#include "kiln/media/internal/AnalysisFlashResults.h"
#include "kiln/runtime/Composition.h"
#include "kiln/ui/LayoutNode.h"
#include "kiln/runtime/Task.h"
#include "kiln/test/ComposeUiTest.h"
#include "kiln/ui/Sensors.h"
#include <kiln/kiln.h>
#include <kiln/kiln_camera.h>

#include <cmath>
#include <cstdio>
#include <deque>
#include <fstream>
#include <limits>
#include <semaphore>
#include <thread>

using namespace kiln;
using namespace kiln::media;

namespace {
    // camera2 behind CameraHost: one camera; tests report frames and finish captures.
    struct FakeCamera {
        CameraInfo info;
        CameraHost::Callbacks callbacks;
        int opens = 0, configures = 0, closes = 0, updates = 0;
        bool acceptsOutputs = true;
        CameraOutputs outputs;
        CameraRequest request;
        std::vector<CameraTrigger> triggers;
        struct Pending {
            CameraRequest request;
            int quality = 0, orientation = 0;
            kiln::Function<void(std::vector<std::uint8_t>, std::string)> done;
        };
        std::deque<Pending> captures;

        FakeCamera() {
            info.id = "0";
            info.facing = LensFacing::Back;
            info.sensorOrientation = 90;
            info.previewSizes = { { 1920, 1080 }, { 1440, 1080 }, { 640, 480 } };
            info.jpegSizes = { { 4000, 3000 }, { 4000, 2250 }, { 1600, 1200 } };
            info.hasFlashUnit = true;
            info.minZoomRatio = 0.6f;
            info.maxZoomRatio = 8;
            info.zoomRatioControl = true;
            info.activeArray = { 0, 0, 800, 600 };
            info.exposureCompensationMin = -12;
            info.exposureCompensationMax = 12;
            info.exposureCompensationStepNumerator = 1;
            info.exposureCompensationStepDenominator = 6;
            info.maxAfRegions = 3;
            info.maxAeRegions = 3;
            info.maxAwbRegions = 1;
            info.afModes = { 0, 1, 2, 3, 4 };
            info.aeModes = { 0, 1, 2, 3 };
            info.aeLockAvailable = info.awbLockAvailable = true;
        }
        void Install() {
            SetCameraHost({
                .cameras = [this] { return std::vector<CameraInfo>{ info }; },
                .open = [this](const std::string&, CameraHost::Callbacks c) {
                    ++opens;
                    callbacks = std::move(c);
                    return std::uint64_t(7);
                },
                .configure = [this](std::uint64_t, const CameraOutputs& o, const CameraRequest& r) {
                    ++configures;
                    outputs = o;
                    request = r;
                    return acceptsOutputs;
                },
                .setRequest = [this](std::uint64_t, const CameraRequest& r) { ++updates; request = r; },
                .trigger = [this](std::uint64_t, const CameraRequest&, CameraTrigger t) { triggers.push_back(t); },
                .capture = [this](std::uint64_t, const CameraRequest& r, int q, int o, auto done) {
                    captures.push_back({ r, q, o, std::move(done) });
                },
                .close = [this](std::uint64_t) {
                    ++closes;
                    outputs.previewLease.reset();
                    outputs.streamSharing.reset();
                },
            });
        }
        void Frame(int af = kAfStatePassiveFocused, int ae = kAeStateConverged, int awb = kAwbStateConverged) {
            callbacks.onResult(CameraFrameResult{ .afState = af, .aeState = ae, .awbState = awb, .requestRevision = request.revision });
        }
        ~FakeCamera() { SetCameraHost({}); }
    };

    template<class Done>
    void PumpUntil(Done done) {
        for (int i = 0; i < 2000 && !done(); ++i) {
            rt::Dispatcher::Main().RunPending();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    // A compositor that records what it is connected to.
    struct FakeStage final : media::detail::CameraCompositor {
        int window = 0, closes = 0;
        ui::PlatformSurface preview, encoder;
        std::vector<std::pair<int, SnapshotCallback>> snapshots;
        ui::PlatformSurface Input(int) const override { return { const_cast<int*>(&window) }; }
        bool SetPreview(ui::PlatformSurface s, const media::detail::CameraLayerTransforms&) override { preview = s; return true; }
        bool SetEncoder(ui::PlatformSurface s, const media::detail::CameraLayerTransforms&) override { encoder = s; return true; }
        bool SetComposition(std::span<const CameraCompositionSettings>) override { return true; }
        bool Snapshot(const media::detail::CameraLayerTransforms& t, SnapshotCallback done) override {
            snapshots.emplace_back(t[0].rotation, std::move(done));
            return true;
        }
        void Close() override { ++closes; }
    };

    struct Outcome {
        bool called = false;
        std::optional<CameraError> error;
        CameraDone Done() {
            called = false;
            error.reset();
            return [this](std::optional<CameraError> e) {
                called = true;
                error = std::move(e);
            };
        }
        bool Ok() const { return called && !error; }
        bool Failed(CameraError::Kind k) const { return called && error && error->kind == k; }
    };
}

static kiln_camera_numbers CameraNumbersOf(const char* id) {
    kiln_camera_numbers n;
    kiln_camera_numbers_init(&n);
    if (auto* d = kiln_camera_details_of(id)) kiln_camera_details_numbers(d, &n);
    return n;
}

TEST(CameraHighSpeedProfilesUseDeclaredSizesRatesAndQuality) {
    struct Reset { ~Reset() { SetCameraHighSpeedQuery({}); } } reset;
    CHECK(AvailableHighSpeedVideoProfiles("0").empty());
    const HighSpeedVideoProfile fhd{ Quality::Fhd, { 1920, 1080 }, { 240, 240 }, 240, 56'000'000 };
    const HighSpeedVideoProfile hd{ Quality::Hd, { 1280, 720 }, { 120, 120 }, 120, 16'000'000 };
    const HighSpeedVideoProfile idle{ Quality::Hd, { 1280, 720 }, { 30, 120 }, 120, 16'000'000 };
    int queries = 0;
    SetCameraHighSpeedQuery([&](std::string_view id) {
        ++queries;
        if (id != "0") return std::vector<HighSpeedVideoProfile>{};
        return std::vector{ fhd, hd, idle, hd,
                            HighSpeedVideoProfile{ Quality::Fhd, { 1920, 1080 }, { 60, 60 }, 60, 10'000'000 },
                            HighSpeedVideoProfile{ Quality::Qhd, { 2560, 1440 }, { 120, 120 }, 120, 24'000'000 },
                            HighSpeedVideoProfile{ Quality::Hd, { 1280, 720 }, { 240, 120 }, 120, 16'000'000 } };
    });
    CHECK(AvailableHighSpeedVideoProfiles("").empty() && queries == 0);
    CHECK(AvailableHighSpeedVideoProfiles("absent").empty() && queries == 1);
    const auto modes = AvailableHighSpeedVideoProfiles("0");
    CHECK((modes == std::vector{ fhd, hd, idle }));
    CHECK(SelectHighSpeedVideoProfile(modes, {}, {}, true) == fhd); // preferred quality wins without explicit FPS
    CHECK(SelectHighSpeedVideoProfile(modes, {}, HighSpeedFrameRate{ 120, 120 }, true) == hd);
    CHECK(!SelectHighSpeedVideoProfile(modes, {}, HighSpeedFrameRate{ 30, 120 }, true));
    CHECK(SelectHighSpeedVideoProfile(modes, {}, HighSpeedFrameRate{ 30, 120 }, false) == idle);
    CHECK(!SelectHighSpeedVideoProfile(modes, {}, HighSpeedFrameRate{ 180, 180 }, false));
    CHECK(SelectHighSpeedVideoProfile(modes, { .qualities = { Quality::Hd } }, {}, false) == hd);
    const std::array just240{ fhd };
    CHECK(SelectHighSpeedVideoProfile(just240, {}, {}, true) == fhd); // do not request an undeclared default
}

TEST(CameraHighSpeedSlowMotionScalesSourceClockOnlyOnce) {
    using media::detail::RecordingPresentationTime;
    CHECK(RecordingPresentationTime(600'000, 120, 30) == 2'400'000);
    CHECK(RecordingPresentationTime(600'000, 240, 30) == 4'800'000);
    CHECK(RecordingPresentationTime(600'000, 240, 240) == 600'000);
    CHECK(RecordingPresentationTime(600'000, 0, 30) == 600'000);
    CHECK(RecordingPresentationTime(10, 200, 30) == 67);
    CHECK(RecordingPresentationTime(-1, 120, 30) == -1);
    CHECK(RecordingPresentationTime(std::numeric_limits<std::int64_t>::max(), 240, 30) == std::numeric_limits<std::int64_t>::max());
    const auto first = RecordingPresentationTime(1'000'000, 120, 30);
    const auto pausedFrom = RecordingPresentationTime(1'300'000, 120, 30);
    const auto resumedAt = RecordingPresentationTime(1'800'000, 120, 30);
    const auto end = RecordingPresentationTime(2'000'000, 120, 30);
    CHECK(end - first - (resumedAt - pausedFrom) == 2'000'000);
}

TEST(CameraHighSpeedSessionUsesOnlyConstrainedTargetsAndRecordingRate) {
    struct Reset { ~Reset() { SetCameraHost({}); SetCameraHighSpeedQuery({}); } } reset;
    const HighSpeedVideoProfile profile{ Quality::Hd, { 1280, 720 }, { 120, 120 }, 240, 32'000'000 };
    SetCameraHighSpeedQuery([&](std::string_view id) {
        return id == "0" ? std::vector{ profile } : std::vector<HighSpeedVideoProfile>{};
    });
    CameraHost::Callbacks cameraEvents;
    RecordingCallbacks videoEvents;
    std::optional<RecordingConfig> config;
    int opens = 0, normal = 0, closed = 0, stopped = 0, configured = 0, apertureQueries = 0;
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{{ .id = "0", .sensorOrientation = 90, .activeArray = {0,0,4000,3000} }}; },
        .open = [&](const std::string&, CameraHost::Callbacks) { ++normal; return std::uint64_t(1); },
        .configure = [&](std::uint64_t handle, const CameraOutputs& outputs, const CameraRequest&) {
            CHECK((handle == 2 && outputs.preview.nativeWindow && outputs.previewSize == profile.size));
            ++configured;
            return true;
        },
        .close = [&](std::uint64_t handle) { CHECK(handle == 2); ++closed; },
        .startRecording = [&](std::uint64_t handle, const RecordingConfig& record, RecordingCallbacks events) {
            CHECK(handle == 2);
            config = record;
            videoEvents = std::move(events);
            return std::uint64_t(3);
        },
        .stopRecording = [&](std::uint64_t handle) { CHECK(handle == 3); ++stopped; },
        .openHighSpeed = [&](const std::string& id, const HighSpeedVideoProfile& chosen, bool withPreview, CameraHost::Callbacks events) {
            CHECK(id == "0" && chosen == profile && withPreview);
            ++opens;
            cameraEvents = std::move(events);
            return std::uint64_t(2);
        },
        .selectRecordingCrop = [&](std::string_view mime, ui::IntSize desired, ui::IntSize maximum, int rate) {
            ++apertureQueries;
            CHECK((mime == (apertureQueries == 1 ? "video/avc" : "video/x-vnd.on2.vp9") && desired == ui::IntSize{720,720} && maximum == profile.size && rate == 120));
            return CameraHost::RecordingCropEncoder{"metadata-only", {718,720}};
        },
        .recordingEncoders = [] { return media::detail::RecordingEncoders{.video={"video/avc", "video/x-vnd.on2.vp9"},
            .hardwareVideo={"video/avc", "video/x-vnd.on2.vp9"}, .audio={"audio/mp4a-latm", "audio/opus"}, .apiLevel=37}; },
    });
    CameraOptions options{ .videoCapture = VideoCaptureOptions{}, .highSpeed = HighSpeedVideoOptions{ .withPreview = true },
        .viewPort = CameraViewPort{ .aspectRatio={1,1}, .targetRotationDegrees=90 } };
    Camera unsupported("absent", options);
    CHECK(unsupported.State().error == CameraState::Error::StreamConfig && opens == 0 && normal == 0);
    auto incompatible = options;
    incompatible.imageCapture = ImageCaptureOptions{};
    Camera still("0", incompatible);
    CHECK(still.State().error == CameraState::Error::StreamConfig && opens == 0 && normal == 0);
    {
        int window = 0;
        Camera camera("0", options);
        CHECK(opens == 1 && normal == 0 && configured == 0);
        CHECK(camera.VideoSize() == profile.size && camera.PreviewSize() == profile.size);
        CHECK(!camera.VideoViewPortInfo() && !camera.SelectedVideoQuality());
        if (!cameraEvents.onOpened) return;
        camera.SetPreviewSurface({ &window }, profile.size);
        cameraEvents.onOpened();
        CHECK(configured == 1 && camera.State().type == CameraState::Type::Open);
        CHECK(camera.SelectedVideoQuality() == profile.quality);
        CHECK((camera.PreviewCropFlow().Value() == ui::IntRect{280,0,1000,720}));
        auto info = camera.VideoViewPortInfo();
        CHECK((info && info->size == profile.size && info->crop == ui::IntRect{281,0,999,720} && info->rotationDegrees == 90));
        camera.SetTargetRotation(90);
        info = camera.VideoViewPortInfo();
        CHECK((info && info->crop == ui::IntRect{281,0,999,720} && info->rotationDegrees == 0));
        auto recording = camera.StartRecording({ .file = "high.mp4" }, false, {});
        CHECK(recording.Active() && config && config->frameRate == 120 && config->videoBitrate == 16'000'000);
        CHECK(config && config->size == profile.size && config->sensorCrop.Empty() && config->viewportEncoder.empty() && !config->processor);
        camera.SetPreviewSurface({ &window }, { 640, 480 });
        CHECK(!camera.VideoViewPortInfo());
        CHECK(camera.State().type == CameraState::Type::Closed && camera.State().error == CameraState::Error::StreamConfig && closed == 1 && stopped == 1);
        if (videoEvents.onFinished) videoEvents.onFinished(VideoRecordEvent::Error::SourceInactive, "closed", {});
    }
    CHECK(closed == 1);
    options.highSpeed->slowMotion = true;
    options.videoCapture->videoMimeType = "video/x-vnd.on2.vp9";
    {
        int window = 0;
        Camera camera("0", options);
        camera.SetPreviewSurface({ &window }, profile.size);
        cameraEvents.onOpened();
        auto recording = camera.StartRecording({ .file = "slow.webm" }, false, {});
        CHECK(recording.Active() && config && config->captureFrameRate == 120 && config->frameRate == 30 && config->videoBitrate == 4'000'000);
        CHECK(config && config->format.container == RecordingContainer::WebM && config->orientationHint == 0 &&
            config->pixelRotation == 0 && config->sensorCrop.Empty() && config->size == profile.size && !config->processor);
        recording.Stop();
        if (videoEvents.onFinished) videoEvents.onFinished(VideoRecordEvent::Error::None, {}, "slow.webm");
    }
    CHECK(closed == 2 && stopped == 2 && configured == 2 && apertureQueries == 2);
}

TEST(CameraPreviewBindingsIgnoreReplacedWindowsAndCameraInstances) {
    FakeCamera host;
    host.Install();
    std::optional<Camera> camera;
    camera.emplace("0");
    host.callbacks.onOpened();
    int first = 0, second = 0, replacement = 0;
    const ui::IntSize size{ 640, 480 };
    const auto old = camera->PreviewBinding(CameraPreviewStream::Primary);
    old.update({ &first }, size, true);
    old.update({ &second }, size, true);
    const auto attached = host.configures;
    old.update({ &first }, {}, false);
    CHECK(host.configures == attached && host.outputs.preview.nativeWindow == &second);
    camera.reset();
    camera.emplace("0");  // the Camera object occupies the same address, but its binding must not
    host.callbacks.onOpened();
    const auto current = camera->PreviewBinding(CameraPreviewStream::Primary);
    CHECK(current.key != old.key);
    current.update({ &replacement }, size, true);
    const auto reattached = host.configures;
    old.update({ &first }, size, true);
    old.update({ &second }, {}, false);
    CHECK(host.configures == reattached && host.outputs.preview.nativeWindow == &replacement);
    current.update({ &replacement }, {}, false);
    CHECK(host.configures == reattached + 1 && !host.outputs.preview.nativeWindow);
}

TEST(CameraAnalysisCoordinatesFollowVisibleMatchingPreviewAndIgnoreOldWindows) {
    FakeCamera fake;
    fake.info.facing = LensFacing::Front;
    fake.info.yuvSizes = { { 640, 480 } };
    fake.Install();
    const auto options = CameraOptions{ .imageAnalysis = ImageAnalysisOptions{ .coordinates = AnalysisCoordinates::ViewReferenced } };
    std::optional<std::array<float, 9>> transform;
    ImageFrame frame{ .width = 640, .height = 480 };
    const auto read = [&](const ImageFrame& f) { transform = f.coordinateTransform; };
    Camera camera("0", options);
    camera.SetAnalyzer(read);
    auto binding = camera.PreviewBinding(CameraPreviewStream::Primary);
    CHECK(bool(binding.geometry) && !camera.PreviewBinding(CameraPreviewStream::Secondary).geometry);
    if (!binding.geometry) return;
    int original = 0, replacement = 0;
    binding.update({ &original }, { 640, 480 }, true);
    binding.geometry({ &original }, { 240, 320 }, 90);
    fake.callbacks.onAnalysisFrame(frame);
    CHECK(!transform); // The camera isn't open yet.
    fake.callbacks.onOpened();
    fake.callbacks.onAnalysisFrame(frame);
    CHECK(transform.has_value());
    if (transform) {
        CHECK_NEAR((*transform)[0], 0, 0.001f);
        CHECK_NEAR((*transform)[1] * 600 + (*transform)[2], 240, 0.001f);
        CHECK_NEAR((*transform)[3] * 800 + (*transform)[5], 320, 0.001f);
        CHECK_NEAR((*transform)[4], 0, 0.001f);
    }
    binding.geometry({ &original }, {}, 90); // Unplaced but retains its camera surface.
    fake.callbacks.onAnalysisFrame(frame);
    CHECK(!transform && fake.outputs.preview.nativeWindow == &original);
    binding.geometry({ &original }, { 300, 400 }, 90);
    fake.callbacks.onAnalysisFrame(frame);
    CHECK(transform && std::abs((*transform)[1] * 600 - 300) < 0.001f);
    binding.update({ &replacement }, { 640, 480 }, true);
    binding.geometry({ &original }, { 240, 320 }, 90);
    fake.callbacks.onAnalysisFrame(frame);
    CHECK(!transform); // A replaced node cannot restore stale geometry.
    binding.geometry({ &replacement }, { 320, 240 }, 0);
    binding.update({ &original }, {}, false);
    fake.callbacks.onAnalysisFrame(frame);
    CHECK(transform && std::abs((*transform)[0] * 800 + 320) < 0.001f && fake.outputs.preview.nativeWindow == &replacement);
    binding.update({ &replacement }, {}, false);
    fake.callbacks.onAnalysisFrame(frame);
    CHECK(!transform);

    auto host = GetCameraHost();
    host.physicalCameras = [](const std::string&) {
        return std::vector<PhysicalCameraInfo>{ { .id = "preview", .previewSizes = { { 640, 480 } }, .activeArray = { 0, 0, 800, 600 } } };
    };
    SetCameraHost(std::move(host));
    auto mismatched = options;
    mismatched.physicalCameras.preview = "preview";
    Camera routed("0", mismatched);
    routed.SetAnalyzer(read);
    fake.callbacks.onOpened();
    const auto physical = routed.PreviewBinding(CameraPreviewStream::Primary);
    physical.update({ &original }, { 640, 480 }, true);
    physical.geometry({ &original }, { 320, 240 }, 0);
    fake.callbacks.onAnalysisFrame(frame);
    CHECK(!transform); // No calibration from analysis's logical sensor to the physical preview.
}

TEST(CameraRecorderMirrorSwapsOnlyTheMetadataQuarterTurnAxis) {
    const ui::IntRect crop{20, 30, 560, 410};
    for (const int degrees : {0,90,180,270}) {
        const auto mp4 = media::detail::RecordingBufferTransform(0, degrees, crop, true);
        CHECK(mp4.rotation == 0 && mp4.sensorCrop == crop);
        CHECK(mp4.mirror == (degrees % 180 == 0) && mp4.mirrorVertically == (degrees % 180 != 0));
        CHECK_EQ(media::detail::PackCameraLayerOrientation(mp4), degrees % 180 == 0 ? 360 : 720);
        const auto webm = media::detail::RecordingBufferTransform(degrees, 0, crop, true);
        CHECK(webm.rotation == degrees && webm.mirror && !webm.mirrorVertically && webm.sensorCrop == crop);
        CHECK_EQ(media::detail::PackCameraLayerOrientation(webm), degrees + 360);
        CHECK_EQ(media::detail::PackCameraLayerOrientation(media::detail::RecordingBufferTransform(degrees, 0, crop, false)), degrees);
    }
}

TEST(CameraRecorderMirrorUpdatesAnActiveVideoWithoutChangingPreviewOrFinalizing) {
    FakeCamera fake;
    fake.info.facing = LensFacing::Front;
    fake.Install();
    std::optional<RecordingConfig> recorded;
    int opens = 0, stops = 0;
    std::vector<bool> updates;
    RecordingCallbacks callbacks;
    bool accepts = true;
    auto host = GetCameraHost();
    host.startRecording = [&](std::uint64_t, const RecordingConfig& config, RecordingCallbacks cb) {
        recorded = config;
        callbacks = std::move(cb);
        return std::uint64_t(++opens);
    };
    host.stopRecording = [&](std::uint64_t) { ++stops; };
    host.setRecordingMirror = [&](std::uint64_t id, bool mirrored) { CHECK(id == 1); updates.push_back(mirrored); return accepts; };
    SetCameraHost(std::move(host));
    Camera camera("0", {.videoCapture = VideoCaptureOptions{.mirrorMode=MirrorMode::OnFrontOnly}});
    fake.callbacks.onOpened();
    auto recording = camera.StartRecording({.file="active.mp4"}, false, {});
    CHECK(recording.Active() && recorded && recorded->displayMirrored);
    CHECK(camera.SetVideoMirrorMode(MirrorMode::On)); // Same effective mode for this source.
    CHECK(updates.empty());
    CHECK(camera.SetVideoMirrorMode(MirrorMode::Off));
    CHECK((updates == std::vector{false}) && recording.Active() && stops == 0);
    accepts = false;
    CHECK(!camera.SetVideoMirrorMode(MirrorMode::On) && camera.VideoMirrorMode() == MirrorMode::Off);
    CHECK((updates == std::vector{false,true}) && fake.opens == 1 && opens == 1);
    CHECK(camera.PreviewMirrorModeFlow().Value() == MirrorMode::OnFrontOnly && camera.PreviewLensFacing() == LensFacing::Front);
    recording.Stop();
    if (callbacks.onFinished) callbacks.onFinished(VideoRecordEvent::Error::None, {}, {});
    CHECK(!recording.Active() && stops == 1);
}

TEST(CameraPreviewMirrorHonorsApi33AndUpdatesVisibleAnalysisCoordinates) {
    FakeCamera fake;
    fake.info.yuvSizes = { {640, 480} };
    fake.Install();
    bool supported = false;
    auto host = GetCameraHost();
    host.supportsPreviewMirrorMode = [&] { return supported; };
    SetCameraHost(std::move(host));
    for (const auto facing : {LensFacing::Front, LensFacing::Back}) {
        fake.info.facing = facing;
        const bool front = facing == LensFacing::Front;
        for (const bool api33 : {false, true}) {
            supported = api33;
            Camera camera("0", {.imageAnalysis = ImageAnalysisOptions{.coordinates = AnalysisCoordinates::ViewReferenced},
                                 .previewMirrorMode = front ? MirrorMode::Off : MirrorMode::On});
            fake.callbacks.onOpened();
            CHECK(camera.PreviewLensFacing() == facing);
            CHECK(camera.PreviewMirrorModeFlow().Value() == (api33 ? (front ? MirrorMode::Off : MirrorMode::On) : MirrorMode::OnFrontOnly));
            int window = 0;
            const auto binding = camera.PreviewBinding(CameraPreviewStream::Primary);
            if (!binding.geometry) { CHECK(false); return; }
            binding.update({&window}, {640, 480}, true);
            std::optional<std::array<float, 9>> transform;
            camera.SetAnalyzer([&](const ImageFrame& f) { transform = f.coordinateTransform; });
            auto checkFrame = [&](bool mirrored) {
                fake.callbacks.onAnalysisFrame(ImageFrame{.width = 640, .height = 480});
                CHECK(transform.has_value());
                if (!transform) return;
                const auto& m = *transform;
                CHECK((m[0] * m[4] - m[1] * m[3] < 0) == mirrored);
            };
            for (const auto rotation : {0, 90, 180, 270}) {
                binding.geometry({&window}, {320, 240}, rotation);
                const auto opposite = front ? MirrorMode::Off : MirrorMode::On;
                CHECK(camera.SetPreviewMirrorMode(opposite) == api33);
                checkFrame(api33 ? !front : front);
                CHECK(camera.SetPreviewMirrorMode(MirrorMode::OnFrontOnly) == api33);
                checkFrame(front);
                const auto mirrored = PreviewMeteringPoint({64, 94}, {320, 240}, rotation, true, {640, 480});
                const auto reflected = PreviewMeteringPoint({256, 94}, {320, 240}, rotation, false, {640, 480});
                CHECK_NEAR(mirrored.x, reflected.x, 0.0001f);
                CHECK_NEAR(mirrored.y, reflected.y, 0.0001f);
            }
            CHECK(!camera.SetPreviewMirrorMode(MirrorMode(-1)));
            CHECK(camera.PreviewLensFacing() == facing && fake.outputs.preview.nativeWindow == &window);
        }
    }
}

TEST(CameraAnalysisCoordinatesInvertSensorMetadataAndLeaveOriginalUntouched) {
    FakeCamera fake;
    fake.info.activeArray = { 10, 20, 810, 620 };
    fake.info.yuvSizes = { { 640, 480 } };
    fake.Install();
    for (const auto system : { AnalysisCoordinates::Original, AnalysisCoordinates::Sensor }) {
        Camera camera("0", { .imageAnalysis = ImageAnalysisOptions{ .coordinates = system } });
        fake.callbacks.onOpened();
        camera.SetAnalyzer([&](const ImageFrame& f) {
            CHECK(f.sensorToBufferTransform.has_value());
            CHECK(f.coordinateTransform.has_value() == (system == AnalysisCoordinates::Sensor));
            if (const auto& m = f.coordinateTransform) {
                CHECK_NEAR((*m)[0], 1.25f, 0.001f);
                CHECK_NEAR((*m)[2], 10, 0.001f);
                CHECK_NEAR((*m)[5], 20, 0.001f);
            }
        });
        fake.callbacks.onAnalysisFrame({ .width = 640, .height = 480 });
    }
}

TEST(CameraAutoRotationUsesHysteresisAndSnapshotsQueuedShots) {
    struct Reset { ~Reset() { ui::SetSensorHost({}); } } reset;
    auto reading = [](int degrees, float z = 0.0f) {
        const float rad = degrees * 0.017453292519943295f;
        return ui::SensorEvent{ .values = { -std::sin(rad), std::cos(rad), z }, .valueCount = 3 };
    };
    auto classify = [&](int degrees, std::optional<int> current = {}) {
        const auto e = reading(degrees);
        return kiln::media::detail::CameraAutoRotation(e.values[0], e.values[1], 0, current);
    };
    CHECK(classify(44) == 0 && classify(45) == 270 && classify(135) == 180 && classify(225) == 90 && classify(315) == 0);
    CHECK(classify(49, 0) == 0 && classify(50, 0) == 270 && classify(40, 270) == 270 && classify(39, 270) == 0);
    CHECK(classify(139, 270) == 270 && classify(140, 270) == 180 && classify(319, 90) == 90 && classify(320, 90) == 0);
    CHECK(kiln::media::detail::CameraAutoRotation(.1f, .1f, 1, 90) == 90);
    CHECK(!kiln::media::detail::CameraAutoRotation(0, 0, 1, {}));

    FakeCamera fake;
    fake.info.yuvSizes = { { 640, 480 } };
    fake.Install();
    auto host = GetCameraHost();
    RecordingCallbacks recording;
    std::vector<int> recordedOrientations;
    host.startRecording = [&](std::uint64_t, const RecordingConfig& config, RecordingCallbacks cb) {
        recordedOrientations.push_back(config.orientationHint);
        recording = std::move(cb);
        return std::uint64_t(3);
    };
    SetCameraHost(std::move(host));
    kiln::Function<void(const ui::SensorEvent&)> sensor, lateSensor;
    int started = 0, stopped = 0;
    ui::SetSensorHost({
        .start = [&](ui::SensorType type, int period, auto callback) {
            CHECK(type == ui::SensorType::Accelerometer && period == ui::kSensorDelayNormal);
            sensor = std::move(callback);
            ++started;
            return 17;
        },
        .stop = [&](int id) { CHECK(id == 17); ++stopped; lateSensor = std::exchange(sensor, {}); },
    });
    {
        int analysisOrientation = -1;
        Camera camera("0", { .imageCapture = ImageCaptureOptions{}, .imageAnalysis = ImageAnalysisOptions{},
                             .videoCapture = VideoCaptureOptions{}, .autoRotationEnabled = true });
        CHECK(started == 0);
        fake.callbacks.onOpened();
        CHECK(started == 1 && bool(sensor));
        if (!sensor) return;
        camera.SetAnalyzer([&](const ImageFrame& frame) { analysisOrientation = frame.rotationDegrees; });
        camera.SetTargetRotation(90);
        sensor(reading(90, 8));
        fake.callbacks.onAnalysisFrame({});
        CHECK(analysisOrientation == 0);
        sensor(reading(90));
        camera.SetTargetRotation(0);
        fake.callbacks.onAnalysisFrame({});
        CHECK(analysisOrientation == 180 && camera.PreviewRotationDegrees(0) == 90);

        camera.TakePicture({}, {});
        auto first = camera.StartRecording({ .file = "first.mp4" }, false, {});
        sensor(reading(180));
        camera.TakePicture({}, {});
        sensor(reading(0));
        CHECK(first.Active() && (recordedOrientations == std::vector<int>{ 180 }));
        if (!recording.onFinished) return;
        recording.onFinished(VideoRecordEvent::Error::None, {}, "first.mp4");
        auto second = camera.StartRecording({ .file = "second.mp4" }, false, {});
        CHECK(second.Active() && (recordedOrientations == std::vector<int>{ 180, 90 }));
        recording.onFinished(VideoRecordEvent::Error::None, {}, "second.mp4");

        auto finish = [&] {
            auto shot = std::move(fake.captures.front());
            fake.captures.pop_front();
            shot.done({ 0xFF }, {});
        };
        CHECK(fake.captures.size() == 1 && fake.captures.front().orientation == 180);
        if (fake.captures.empty()) return;
        finish();
        CHECK(fake.captures.size() == 1 && fake.captures.front().orientation == 270);
        if (fake.captures.empty()) return;
        finish();

        fake.callbacks.onAnalysisFrame({});
        CHECK(analysisOrientation == 90);
        fake.callbacks.onError(CameraState::Error::CameraFatal, "camera lost");
        CHECK(stopped == 1 && !sensor && bool(lateSensor));
        if (lateSensor) lateSensor(reading(180));
        analysisOrientation = -1;
        fake.callbacks.onAnalysisFrame({});
        CHECK(analysisOrientation == -1); // A retired device cannot deliver stale analysis frames.
    }
    CHECK(stopped == 1);
    {
        Camera previewOnly("0", { .autoRotationEnabled = true });
        fake.callbacks.onOpened();
        CHECK(started == 1);
    }
    {
        Camera noAuto("0", { .imageCapture = ImageCaptureOptions{} });
        fake.callbacks.onOpened();
        noAuto.TakePicture({}, {}, 180);
        CHECK(started == 1 && fake.captures.size() == 1 && fake.captures.front().orientation == 270);
        fake.captures.clear();
    }
    ui::SetSensorHost({});
    Camera noSensor("0", { .imageCapture = ImageCaptureOptions{}, .autoRotationEnabled = true });
    fake.callbacks.onOpened();
    noSensor.TakePicture({}, {}, 90);
    CHECK(fake.captures.size() == 1 && fake.captures.front().orientation == 0);
}

TEST(CameraZoomMathAsCameraX) {
    // ZoomMathTest.
    CHECK(LinearZoomFromZoomRatio(0.6f, 0.6f, 8) == 0);
    CHECK(LinearZoomFromZoomRatio(8, 0.6f, 8) == 1);
    CHECK(LinearZoomFromZoomRatio(1, 1, 1) == 0);
    CHECK(ZoomRatioFromLinearZoom(0, 0.6f, 8) == 0.6f);
    CHECK(ZoomRatioFromLinearZoom(1, 0.6f, 8) == 8);
    CHECK(ZoomRatioFromLinearZoom(0, 1, 1) == 1 && ZoomRatioFromLinearZoom(0.5f, 1, 1) == 1 && ZoomRatioFromLinearZoom(1, 1, 1) == 1);
    const float linear = LinearZoomFromZoomRatio(2, 0.6f, 8);
    CHECK(std::abs(ZoomRatioFromLinearZoom(linear, 0.6f, 8) - 2) < 1e-4f);
    // Linear in the crop width: half way from 1x to 2x (of 1..2) is 4/3x.
    CHECK(std::abs(ZoomRatioFromLinearZoom(0.5f, 1, 2) - 4.0f / 3.0f) < 1e-5f);
}

TEST(CameraMeteringRegionsAsCameraX) {
    auto one = [](float x, float y, ui::IntRect crop, float aspect) {
        auto r = MeteringRegionsFromMeteringPoints({ MeteringPoint{ x, y } }, 1, crop, aspect);
        return r.size() == 1 ? r[0].rect : ui::IntRect{ -1, -1, -1, -1 };
    };
    // The field of view's aspect ratio as the crop region's: the 0.15 square, clipped to it.
    CHECK((one(0, 0, { 0, 0, 800, 600 }, 4.0f / 3) == ui::IntRect{ 0, 0, 60, 45 }));
    CHECK((one(0.5f, 0.5f, { 0, 0, 800, 600 }, 4.0f / 3) == ui::IntRect{ 340, 255, 460, 345 }));
    CHECK((one(1, 1, { 0, 0, 800, 600 }, 4.0f / 3) == ui::IntRect{ 740, 555, 800, 600 }));
    // Wider than the crop region: letterboxed vertically.
    CHECK((one(0, 0, { 0, 0, 400, 400 }, 4.0f / 3) == ui::IntRect{ 0, 20, 30, 80 }));
    CHECK((one(0.5f, 0.5f, { 0, 0, 400, 400 }, 4.0f / 3) == ui::IntRect{ 170, 170, 230, 230 }));
    CHECK((one(1, 1, { 0, 0, 400, 400 }, 4.0f / 3) == ui::IntRect{ 370, 320, 400, 380 }));
    // Narrower: pillarboxed.
    CHECK((one(0, 0, { 0, 0, 400, 400 }, 3.0f / 4) == ui::IntRect{ 20, 0, 80, 30 }));
    CHECK((one(1, 1, { 0, 0, 400, 400 }, 3.0f / 4) == ui::IntRect{ 320, 370, 380, 400 }));
    // Invalid points are skipped; at most maxRegions; none without regions.
    CHECK(MeteringRegionsFromMeteringPoints({ { 1.1f, 0.5f }, { 0.5f, -0.1f } }, 3, { 0, 0, 800, 600 }, 4.0f / 3).empty());
    CHECK(MeteringRegionsFromMeteringPoints({ { 0.1f, 0.1f }, { 0.2f, 0.2f }, { 0.3f, 0.3f } }, 2, { 0, 0, 800, 600 }, 4.0f / 3).size() == 2);
    CHECK(MeteringRegionsFromMeteringPoints({ { 0.5f, 0.5f } }, 0, { 0, 0, 800, 600 }, 4.0f / 3).empty());
    // A tap on the preview maps back through its turn: a back camera at 90 degrees on a portrait
    // display; the top-left of the element is the sensor frame's bottom-left.
    const MeteringPoint p = PreviewMeteringPoint({ 0, 0 }, { 300, 400 }, 90, false, { 1440, 1080 });
    CHECK(std::abs(p.x - 0) < 1e-4f && std::abs(p.y - 1) < 1e-4f && p.surfaceAspectRatio && std::abs(*p.surfaceAspectRatio - 4.0f / 3) < 1e-5f);
    const MeteringPoint c = PreviewMeteringPoint({ 150, 200 }, { 300, 400 }, 90, false, { 1440, 1080 });
    CHECK(std::abs(c.x - 0.5f) < 1e-4f && std::abs(c.y - 0.5f) < 1e-4f);
}

TEST(CameraDisplayPreviewMeteringUndoesCenterFillAndFrontMirror) {
    using kiln::media::detail::DisplayPreviewMeteringPoint;
    const auto wide = DisplayPreviewMeteringPoint({0, 0}, {300, 300}, 0, false, {640, 480});
    CHECK(std::abs(wide.x - 0.125f) < 1e-5f && std::abs(wide.y) < 1e-5f);
    const auto back = DisplayPreviewMeteringPoint({0, 0}, {300, 300}, 90, false, {640, 480});
    const auto front = DisplayPreviewMeteringPoint({0, 0}, {300, 300}, 90, true, {640, 480});
    CHECK(std::abs(back.x - 0.125f) < 1e-5f && std::abs(back.y - 1) < 1e-5f);
    CHECK(std::abs(front.x - 0.125f) < 1e-5f && std::abs(front.y) < 1e-5f);
}

TEST(CameraOrdinaryFeatureGroupBacktracksWithoutDroppingRequiredFeatures) {
    struct Reset { ~Reset() { kiln::media::detail::SetCameraSessionQuery({}); } } reset;
    using Support = CameraSessionSupport;
    using Kind = CameraSessionStreamKind;
    FakeCamera fake;
    fake.info.previewStabilizationAvailable = true;
    fake.info.targetFrameRateRanges = { {15, 15}, {30, 30} };
    fake.info.yuvSizes = { {640, 480} };
    fake.Install();
    int calls = 0;
    auto result = Support::Supported;
    kiln::media::detail::SetCameraSessionQuery([&](std::string_view id, std::span<const CameraSessionStream> streams, const CameraSessionParameters& p) {
        ++calls;
        CHECK((id == "0" && streams.size() == 2 && streams[0].kind == Kind::EmbeddedPreview && streams[0].size == ui::IntSize{1440, 1080}));
        CHECK((streams[1].kind == Kind::Yuv && streams[1].size == ui::IntSize{640, 480}));
        if (p.targetFps == std::pair{30, 30} && p.stabilization == StabilizationMode::Preview) return Support::Unsupported;
        return result;
    });
    CameraOptions options{ .imageAnalysis = ImageAnalysisOptions{} };
    options.featureGroup = OrdinaryCameraFeatureGroup{ {}, {StabilizationMode::Preview, std::pair{30, 30}, std::pair{15, 15}, Quality::Hd} };
    {
        Camera resolved("0", options);
        CHECK(fake.opens == 1 && calls == 2);
        auto& dispatcher = rt::Dispatcher::Main();
        int observed = 0;
        CHECK(!resolved.SelectedFeatures());
        CHECK(resolved.ObserveSelectedFeatures([&](std::span<const OrdinaryCameraFeature> accepted) {
            ++observed;
            CHECK(accepted.size() == 2);
            CHECK(std::ranges::contains(accepted, OrdinaryCameraFeature{StabilizationMode::Preview}));
            CHECK(std::ranges::contains(accepted, OrdinaryCameraFeature{std::pair{15,15}}));
        }));
        dispatcher.RunPending();
        CHECK(observed == 0);
        fake.callbacks.onOpened();
        CHECK(observed == 0);
        dispatcher.RunPending();
        CHECK(observed == 1 && calls == 2);
        CHECK((fake.request.stabilization == StabilizationMode::Preview && fake.request.targetFrameRate == std::pair{15, 15}));
    }
    options.featureGroup->required = {std::pair{30, 30}};
    options.featureGroup->preferred = {StabilizationMode::Preview, std::pair{15, 15}};
    {
        Camera required("0", options);
        CHECK(fake.opens == 2 && calls == 4);
        fake.callbacks.onOpened();
        CHECK((!fake.request.stabilization && fake.request.targetFrameRate == std::pair{30, 30}));
        CHECK((required.SelectedFeatures() == std::vector<OrdinaryCameraFeature>{std::pair{30,30}}));
    }
    options.featureGroup->required.push_back(std::pair{15, 15});
    {
        Camera conflict("0", options);
        CHECK(fake.opens == 2 && calls == 4 && conflict.State().error == CameraState::Error::StreamConfig);
    }
    options.featureGroup->required = {Quality::Hd};
    {
        Camera missingUseCase("0", options);
        CHECK(fake.opens == 2 && calls == 4 && missingUseCase.State().error == CameraState::Error::StreamConfig);
    }
    options.featureGroup->required = {std::pair{15, 15}};
    options.featureGroup->preferred = {StabilizationMode::Preview};
    result = Support::Unknown;
    {
        Camera unconfirmed("0", options);
        CHECK(fake.opens == 2 && calls == 6 && unconfirmed.State().error == CameraState::Error::StreamConfig);
    }
}

TEST(CameraFeatureSelectionDistinguishesEmptyResultsAndCancelsOnUnbind) {
    struct Reset { ~Reset() { kiln::media::detail::SetCameraSessionQuery({}); } } reset;
    FakeCamera fake;
    fake.info.targetFrameRateRanges = {{30,30}};
    fake.Install();
    kiln::media::detail::SetCameraSessionQuery([](std::string_view, auto, const auto& parameters) {
        CHECK((parameters.targetFps == std::pair{30,30}));
        return CameraSessionSupport::Supported;
    });
    CameraOptions options{.videoCapture=VideoCaptureOptions{},
        .featureGroup=OrdinaryCameraFeatureGroup{.preferred={StabilizationMode::Preview},.videoOnly=true}};
    auto& dispatcher = rt::Dispatcher::Main();
    int delivered = 0;
    {
        Camera camera("0", options);
        CHECK(camera.ObserveSelectedFeatures([&](std::span<const OrdinaryCameraFeature> features) {
            CHECK(features.empty());
            ++delivered;
        }));
        fake.callbacks.onOpened();
        dispatcher.RunPending();
        CHECK((camera.SelectedFeatures() == std::vector<OrdinaryCameraFeature>{} && delivered == 1));
        // Already bound: the next observer still runs asynchronously and is canceled on unbind.
        CHECK(camera.ObserveSelectedFeatures([&](std::span<const OrdinaryCameraFeature>) { ++delivered; }));
    }
    dispatcher.RunPending();
    CHECK(delivered == 1);
    {
        Camera camera("0", options);
        CHECK(camera.ObserveSelectedFeatures([&](std::span<const OrdinaryCameraFeature>) { ++delivered; }));
        fake.callbacks.onError(CameraState::Error::CameraDisabled, "denied");
        CHECK(!camera.SelectedFeatures());
    }
    dispatcher.RunPending();
    CHECK(delivered == 1);
}

TEST(CameraOrdinaryFeatureGroupRejectsAmbiguousInputsBeforeQuery) {
    struct Reset { ~Reset() { kiln::media::detail::SetCameraSessionQuery({}); } } reset;
    FakeCamera fake;
    fake.info.targetFrameRateRanges = { {15, 15} };
    fake.info.jpegRSizes = fake.info.jpegSizes;
    fake.Install();
    int queries = 0;
    kiln::media::detail::SetCameraSessionQuery([&](std::string_view, std::span<const CameraSessionStream>, const CameraSessionParameters&) {
        ++queries;
        return CameraSessionSupport::Supported;
    });
    const auto rate = std::pair{15, 15};
    CameraOptions options{ .featureGroup = OrdinaryCameraFeatureGroup{ {rate}, {rate} } };
    auto rejected = [&] {
        Camera camera("0", options);
        CHECK(camera.State().error == CameraState::Error::StreamConfig && !queries && !fake.opens);
    };
    rejected();
    options.featureGroup->preferred = {Quality::Hd, Quality::Hd}; // even though there is no VideoCapture
    rejected();
    options.featureGroup->preferred.clear();
    options.imageCapture = ImageCaptureOptions{ .outputFormat = ImageCaptureFormat::JpegUltraHdr };
    rejected();
    options.imageCapture.reset();
    options.videoCapture = VideoCaptureOptions{ .qualitySelector = { .fallbackRule = FallbackRule::None } };
    rejected();
    options.videoCapture = VideoCaptureOptions{};
    options.featureGroup->required.push_back(rate); // required is a set
    Camera camera("0", options);
    CHECK(queries == 1 && fake.opens == 1);
}

TEST(CameraOrdinaryFeatureGroupCommitsStillAndEncoderGeometryTogether) {
    struct Reset { ~Reset() { kiln::media::detail::SetCameraSessionQuery({}); } } reset;
    using Support = CameraSessionSupport;
    using Kind = CameraSessionStreamKind;
    FakeCamera fake;
    fake.info.previewSizes.push_back({1280, 720});
    fake.info.jpegRSizes = {{2560, 1920}, {1920, 1080}};
    fake.Install();
    auto host = GetCameraHost();
    RecordingConfig config;
    RecordingCallbacks callback;
    host.startRecording = [&](std::uint64_t, const RecordingConfig& selected, RecordingCallbacks cb) {
        config = selected;
        callback = std::move(cb);
        return std::uint64_t(5);
    };
    SetCameraHost(std::move(host));
    int queries = 0;
    kiln::media::detail::SetCameraSessionQuery([&](std::string_view, std::span<const CameraSessionStream> streams, const CameraSessionParameters&) {
        ++queries;
        CHECK(streams.size() == 3 && streams[0].kind == Kind::EmbeddedPreview);
        CHECK((streams[1].kind == Kind::JpegUltraHdr && streams[1].size == ui::IntSize{1920, 1080}));
        CHECK(streams[2].kind == Kind::Encoder);
        return streams[2].size.width == 1280 ? Support::Supported : Support::Unsupported;
    });
    Camera camera("0", { .imageCapture = ImageCaptureOptions{ .targetAspectRatio = 16.0f / 9.0f }, .videoCapture = VideoCaptureOptions{},
        .featureGroup = OrdinaryCameraFeatureGroup{{ImageCaptureFormat::JpegUltraHdr}, {Quality::Fhd, Quality::Hd}} });
    CHECK(fake.opens == 1 && queries == 2);
    fake.callbacks.onOpened();
    int surface = 0;
    camera.PreviewBinding(CameraPreviewStream::Primary).update({ &surface }, camera.PreviewSize(), true);
    CHECK((fake.outputs.jpegSize == ui::IntSize{1920, 1080} && fake.outputs.stillBufferFormat == StillBufferFormat::JpegR));
    auto recording = camera.StartRecording({ .file = "/tmp/feature-group.mp4" }, false, {});
    CHECK((recording.Active() && queries == 2 && config.size == ui::IntSize{1280, 720}));
    callback.onFinished(VideoRecordEvent::Error::None, {}, {});
}

TEST(CameraRegularPreviewOwnerReceivesOrdinaryAndResolvedEncoder) {
    struct Reset { ~Reset() { kiln::media::detail::SetCameraSessionQuery({}); } } reset;
    FakeCamera fake;
    fake.info.previewSizes.push_back({1280, 720});
    fake.Install();
    auto host = GetCameraHost();
    bool accept = true;
    int roleOpens = 0;
    bool persistent = true;
    ui::IntSize expectedJpeg;
    host.openRegularPreview = [&](const std::string&, ui::IntSize, const CameraOutputs& outputs, ui::IntSize encoder, CameraHost::Callbacks callbacks) {
        CHECK((encoder == ui::IntSize{1280, 720} && outputs.jpegSize == expectedJpeg && outputs.analysisSize.width == 0));
        ++roleOpens;
        if (!accept) return std::uint64_t(0);
        fake.callbacks = std::move(callbacks);
        return std::uint64_t(8);
    };
    RecordingCallbacks events;
    host.startRecording = [&](std::uint64_t device, const RecordingConfig& config, RecordingCallbacks callbacks) {
        CHECK((device == 8 && config.size == ui::IntSize{1280, 720} && config.persistent == persistent));
        events = std::move(callbacks);
        return std::uint64_t(9);
    };
    std::vector<std::uint64_t> sources;
    host.bindRecordingSource = [&](std::uint64_t recording, std::uint64_t camera) {
        CHECK(recording == 9);
        sources.push_back(camera);
        return true;
    };
    SetCameraHost(std::move(host));
    kiln::media::detail::SetCameraSessionQuery([](std::string_view, std::span<const CameraSessionStream> streams, const CameraSessionParameters&) {
        CHECK((streams.size() == 2 && streams.back().kind == CameraSessionStreamKind::Recorder && streams.back().size == ui::IntSize{1280, 720}));
        return CameraSessionSupport::Supported;
    });
    CameraOptions options{ .videoCapture = VideoCaptureOptions{ .qualitySelector = { .qualities = {Quality::Hd} } } };
    {
        Camera camera("0", options);
        CHECK(fake.opens == 0 && roleOpens == 1);
        fake.callbacks.onOpened();
        auto recording = camera.StartRecordingWithOptions(FileOutputOptions{ .file = "/tmp/persistent-role.mp4" }, { .persistent = true }, {});
        CHECK(recording.Active() && recording.IsPersistent());
        CHECK(!recording.DetachSource() && !recording.BindSource(camera));
        CHECK((sources == std::vector<std::uint64_t>{0, 8}));
        if (events.onFinished) events.onFinished(VideoRecordEvent::Error::None, {}, {});
    }
    options.imageCapture = ImageCaptureOptions{ .targetAspectRatio = 16.0f / 9 };
    expectedJpeg = {4000, 2250}; // The host, not the selector, checks the recording bound.
    {
        Camera camera("0", options);
        CHECK(fake.opens == 0 && roleOpens == 2);
        fake.callbacks.onOpened();
        auto recording = camera.StartRecordingWithOptions(FileOutputOptions{ .file = "/tmp/snapshot-role.mp4" }, { .persistent = true }, {});
        CHECK(recording.Active() && !recording.DetachSource());
        CHECK(fake.outputs.jpegSize == expectedJpeg && !recording.BindSource(camera));
        if (events.onFinished) events.onFinished(VideoRecordEvent::Error::None, {}, {});
    }
    options.imageCapture.reset();
    expectedJpeg = {};
    persistent = false;
    options.videoCapture = VideoCaptureOptions{};
    options.featureGroup = OrdinaryCameraFeatureGroup{{Quality::Hd}, {}};
    {
        Camera camera("0", options);
        CHECK(fake.opens == 0 && roleOpens == 3);
        fake.callbacks.onOpened();
        auto recording = camera.StartRecording({ .file = "/tmp/encoder-role.mp4" }, false, {});
        CHECK(recording.Active() && bool(events.onFinished));
        if (events.onFinished) events.onFinished(VideoRecordEvent::Error::None, {}, {});
    }
    accept = false;
    {
        Camera camera("0", options);
        CHECK(fake.opens == 1 && roleOpens == 4);
    }
}

TEST(CameraRegularTargetFrameRateIsValidatedAndForwardedToQueriesRequestsAndEncoder) {
    struct Reset { ~Reset() { kiln::media::detail::SetCameraSessionQuery({}); } } reset;
    FakeCamera fake;
    fake.info.previewSizes = { { 1920, 1080 }, { 1280, 720 } };
    fake.info.yuvSizes = { {640, 480} };
    fake.info.targetFrameRateRanges = { {15, 30}, {60, 60} };
    fake.info.lowLightBoostAvailable = true;
    fake.Install();
    auto host = GetCameraHost();
    RecordingCallbacks recorder;
    RecordingConfig config;
    host.startRecording = [&](std::uint64_t, const RecordingConfig& c, RecordingCallbacks cb) {
        config = c;
        recorder = std::move(cb);
        return std::uint64_t(2);
    };
    SetCameraHost(std::move(host));
    {
        Camera unsupported("0", { .targetFrameRate = std::pair{7, 9} });
        CHECK(unsupported.State().error == CameraState::Error::StreamConfig);
        CHECK(fake.opens == 0);
    }
    kiln::media::detail::SetCameraSessionQuery([](std::string_view, std::span<const CameraSessionStream> streams, const CameraSessionParameters& p) {
        CHECK((p.targetFps == std::pair{60, 60}));
        CHECK(streams.back().kind == CameraSessionStreamKind::Encoder);
        return CameraSessionSupport::Supported;
    });
    Camera camera("0", { .imageAnalysis = ImageAnalysisOptions{}, .videoCapture = VideoCaptureOptions{}, .targetFrameRate = std::pair{60, 60} });
    fake.callbacks.onOpened();
    CHECK((fake.request.targetFrameRate == std::pair{60, 60}));
    CHECK(!camera.Info().lowLightBoostAvailable);
    auto recording = camera.StartRecording({ .file = "/tmp/frame-rate-target.mp4" }, false, {});
    CHECK(recording.Active() && config.frameRate == 60 && config.videoBitrate == DefaultVideoBitrate(config.size, 60));
    recorder.onFinished(VideoRecordEvent::Error::None, {}, {});
}

TEST(CameraRegularPreviewOwnerOnlyTakesSupportedPreviewAndAnalysis) {
    FakeCamera fake;
    fake.info.yuvSizes = { {640, 480} };
    fake.info.privateAnalysisAvailable = true;
    fake.Install();
    auto host = GetCameraHost();
    int previewOpens = 0;
    bool supported = true;
    host.openRegularPreview = [&](const std::string& id, ui::IntSize size, const CameraOutputs& candidate, ui::IntSize video, CameraHost::Callbacks callbacks) {
        CHECK((id == "0" && size == ui::IntSize{1440, 1080} && video == ui::IntSize{}));
        CHECK((candidate.analysisSize == ui::IntSize{} || candidate.analysisSize == ui::IntSize{640, 480}));
        ++previewOpens;
        if (!supported) return std::uint64_t(0);
        fake.callbacks = std::move(callbacks);
        return std::uint64_t(8);
    };
    SetCameraHost(std::move(host));
    {
        Camera camera("0", {});
        CHECK(previewOpens == 1 && fake.opens == 0);
        fake.callbacks.onOpened();
        int surface = 0;
        camera.PreviewBinding(CameraPreviewStream::Primary).update({ &surface }, camera.PreviewSize(), true);
        CHECK(fake.outputs.embeddedPreview && fake.outputs.preview.nativeWindow == &surface);
        camera.SetPreviewSurface({ &surface }, camera.PreviewSize());
        CHECK(!fake.outputs.embeddedPreview && fake.outputs.preview.nativeWindow == &surface);
    }
    supported = false;
    {
        Camera camera("0", {});
        CHECK(previewOpens == 2 && fake.opens == 1);
        fake.callbacks.onOpened();
        CHECK(camera.State().type == CameraState::Type::Open);
    }
    supported = true;
    {
        Camera camera("0", { .imageAnalysis = ImageAnalysisOptions{} });
        CHECK(previewOpens == 3 && fake.opens == 1);
        fake.callbacks.onOpened();
        CHECK((fake.outputs.analysisSize == ui::IntSize{640, 480}));
    }
    {
        Camera still("0", { .imageCapture = ImageCaptureOptions{} });
        CHECK(previewOpens == 4 && fake.opens == 1);
        fake.callbacks.onOpened();
        CHECK((fake.outputs.jpegSize == ui::IntSize{4000,3000}));
    }
    {
        Camera triple("0", { .imageCapture = ImageCaptureOptions{}, .imageAnalysis = ImageAnalysisOptions{} });
        CHECK(previewOpens == 5 && fake.opens == 1);
        fake.callbacks.onOpened();
        CHECK((fake.outputs.jpegSize == ui::IntSize{4000,3000} && fake.outputs.analysisSize == ui::IntSize{640,480}));
    }
    for (const auto& options : { CameraOptions{ .imageCapture = ImageCaptureOptions{}, .imageAnalysis = ImageAnalysisOptions{ .format = AnalysisFormat::Private } },
             CameraOptions{ .imageAnalysis = ImageAnalysisOptions{}, .videoCapture = VideoCaptureOptions{} } }) {
        Camera camera("0", options);
        fake.callbacks.onOpened();
        CHECK(camera.State().type == CameraState::Type::Open);
    }
    CHECK(previewOpens == 5 && fake.opens == 3);
}

TEST(CameraRecordingQueriesOrderedEncoderSizesWithoutChangingExistingOutputs) {
    struct Reset { ~Reset() { kiln::media::detail::SetCameraSessionQuery({}); } } reset;
    using Support = CameraSessionSupport;
    using Kind = CameraSessionStreamKind;
    FakeCamera fake;
    fake.info.previewSizes = { {1920, 1080}, {1440, 1080}, {1280, 720}, {640, 480} };
    fake.info.yuvSizes = { {640, 480} };
    fake.info.videoStabilizationAvailable = true;
    fake.Install();
    auto host = GetCameraHost();
    RecordingConfig received;
    RecordingCallbacks callbacks;
    host.startRecording = [&](std::uint64_t, const RecordingConfig& config, RecordingCallbacks cb) {
        received = config;
        callbacks = std::move(cb);
        return std::uint64_t(3);
    };
    host.bindRecordingSource = [](std::uint64_t, std::uint64_t) { return true; };
    SetCameraHost(std::move(host));
    std::vector<ui::IntSize> attempts;
    auto initial = Support::Unsupported, hd = Support::Unknown, sd = Support::Supported;
    kiln::media::detail::SetCameraSessionQuery([&](std::string_view id, std::span<const CameraSessionStream> streams, const CameraSessionParameters& parameters) {
        CHECK(id == "0" && parameters.stabilization == StabilizationMode::Video && !parameters.targetFps);
        CHECK(streams.size() == 4);
        if (streams.size() != 4) return Support::Unknown;
        CHECK((streams[0].kind == Kind::EmbeddedPreview && streams[0].size == ui::IntSize{1440, 1080}));
        CHECK((streams[1].kind == Kind::Jpeg && streams[1].size == ui::IntSize{4000, 3000}));
        CHECK((streams[2].kind == Kind::Yuv && streams[2].size == ui::IntSize{640, 480}));
        CHECK(streams[3].kind == Kind::Encoder);
        attempts.push_back(streams[3].size);
        if (streams[3].size.width == 1920) return initial;
        return streams[3].size.width == 1280 ? hd : sd;
    });
    Camera camera("0", { .imageCapture = ImageCaptureOptions{}, .imageAnalysis = ImageAnalysisOptions{ .targetResolution = {640, 480} },
        .videoCapture = VideoCaptureOptions{ .stabilizationEnabled = true } });
    fake.callbacks.onOpened();
    int surface = 0;
    camera.PreviewBinding(CameraPreviewStream::Primary).update({ &surface }, {1440, 1080}, true);
    const auto fixed = fake.outputs;
    CHECK(camera.SelectedVideoQuality() == Quality::Fhd);
    const auto test = [&](bool persistent, ui::IntSize size, Quality quality, const std::vector<ui::IntSize>& expected) {
        attempts.clear();
        auto recording = camera.StartRecordingWithOptions(FileOutputOptions{ .file = "/tmp/encoder-selection.mp4" }, { .persistent = persistent }, {});
        CHECK(recording.Active() && received.size == size && camera.VideoSize() == size);
        const auto input = camera.ResolutionInfo(CameraResolutionOutput::Video);
        CHECK((input && input->size == size && input->crop == ui::IntRect{0,0,size.width,size.height}));
        CHECK(camera.SelectedVideoQuality() == quality);
        CHECK(received.videoBitrate == DefaultVideoBitrate(size));
        CHECK(attempts == expected && fake.outputs == fixed);
        callbacks.onFinished(VideoRecordEvent::Error::None, {}, {});
        CHECK((camera.VideoSize() == ui::IntSize{1920, 1080}));
    };
    const ui::IntSize fhd{1920, 1080}, hdSize{1280, 720}, sdSize{640, 480};
    test(false, sdSize, Quality::Sd, {fhd, hdSize, sdSize});
    hd = Support::Supported;
    test(false, hdSize, Quality::Hd, {fhd, hdSize});
    test(true, fhd, Quality::Fhd, {});
    initial = Support::Unknown;
    test(false, fhd, Quality::Fhd, {fhd});
    initial = hd = Support::Unsupported;
    sd = Support::Unknown;
    test(false, fhd, Quality::Fhd, {fhd, hdSize, sdSize});
}

TEST(CameraHiddenMeteringUsesARealOutputWithoutFakingPreviewOrAnalysis) {
    struct Restore { ~Restore() { kiln::media::detail::SetCameraSessionQuery({}); SetDefaultCameraForceRepeatingStream(true); } } restore;
    FakeCamera fake;
    fake.Install();
    auto host = GetCameraHost();
    int choices = 0;
    host.meteringSizes = [&](const std::string& id, int fps) {
        ++choices;
        CHECK(id == "0" && fps == 0);
        return std::vector<ui::IntSize>{{640,480},{320,240}};
    };
    SetCameraHost(std::move(host));
    kiln::media::detail::SetCameraSessionQuery([](auto, std::span<const CameraSessionStream> graph, const auto&) {
        CHECK(graph.size() == 2 && graph[0].kind == CameraSessionStreamKind::Jpeg && graph[1].kind == CameraSessionStreamKind::PrivateAnalysis);
        return graph[1].size.width == 320 ? CameraSessionSupport::Supported : CameraSessionSupport::Unsupported;
    });
    const auto meter = FocusMeteringAction::Of({0.5f,0.5f}, kMeteringAe);
    {
        Camera camera("0", {.imageCapture=ImageCaptureOptions{}});
        fake.callbacks.onOpened();
        CHECK((fake.outputs.meteringSize == ui::IntSize{320,240} && !fake.outputs.preview.nativeWindow && !fake.outputs.analysisSize.width));
        auto info = camera.ResolutionInfo(CameraResolutionOutput::Jpeg);
        CHECK((info && info->size == ui::IntSize{4000,3000} && info->crop == ui::IntRect{0,0,4000,3000}));
        int acknowledgements = 0;
        camera.StartFocusAndMetering(meter,[&](auto result, auto error) { CHECK(result && !error); ++acknowledgements; });
        CHECK(acknowledgements == 0);
        fake.Frame();
        CHECK(acknowledgements == 1);
        int surface;
        camera.SetPreviewSurface({&surface}, {640,480});
        CHECK(choices == 1 && !fake.outputs.meteringSize.width && fake.outputs.preview.nativeWindow == &surface);
    }
    fake.info.zeroShutterLagAvailable = true;
    auto zsl = GetCameraHost();
    zsl.openRegularPreview = [&](const auto& id, auto, const CameraOutputs& outputs, auto, auto cb) {
        CHECK(outputs.zeroShutterLag);
        return zsl.open(id, std::move(cb));
    };
    SetCameraHost(zsl);
    {
        Camera camera("0", {.imageCapture=ImageCaptureOptions{.captureMode=CaptureMode::ZeroShutterLag}});
        fake.callbacks.onOpened();
        CHECK(fake.outputs.zeroShutterLag && fake.outputs.meteringSize.width == 320 && !fake.outputs.preview.nativeWindow);
    }
    zsl.openRegularPreview = {};
    SetCameraHost(std::move(zsl));
    kiln_camera_set_default_force_repeating_stream(false);
    {
        Camera camera("0", {.imageCapture=ImageCaptureOptions{}});
        fake.callbacks.onOpened();
        CHECK(choices == 2 && !fake.outputs.meteringSize.width);
        int rejected = 0;
        camera.StartFocusAndMetering(meter,[&](auto result, auto error) {
            CHECK(!result && error && error->kind == CameraError::Kind::IllegalState);
            ++rejected;
        });
        CHECK(rejected == 1);
    }
}

TEST(CameraAnalysisFallbackPreservesPreviewAndStills) {
    struct Reset { ~Reset() { kiln::media::detail::SetCameraSessionQuery({}); } } reset;
    using Support = CameraSessionSupport;
    using Kind = CameraSessionStreamKind;
    FakeCamera fake;
    fake.info.yuvSizes = { { 1920, 1080 }, { 1280, 720 }, { 640, 360 } };
    fake.info.previewStabilizationAvailable = true;
    fake.Install();
    int queries = 0;
    bool mayResize = true, unknown = false;
    kiln::media::detail::SetCameraSessionQuery([&](std::string_view id, std::span<const CameraSessionStream> streams, const CameraSessionParameters& p) {
        ++queries;
        CHECK(id == "0" && p.stabilization == StabilizationMode::Preview);
        CHECK(streams.back().kind == Kind::Yuv && streams[streams.size() - 2].kind == Kind::Jpeg);
        CHECK((streams[streams.size() - 2].size == kiln::ui::IntSize{ 4000, 3000 }));
        if (streams.size() == 2) return Support::Supported;
        CHECK((streams[0].kind == Kind::EmbeddedPreview && streams[0].size == kiln::ui::IntSize{ 1440, 1080 }));
        if (unknown) return Support::Unknown;
        return mayResize && streams.back().size.width == 1280 ? Support::Supported : Support::Unsupported;
    });
    Camera camera("0", { .imageCapture = ImageCaptureOptions{}, .imageAnalysis = ImageAnalysisOptions{ .targetResolution = { 1920, 1080 } },
        .previewStabilizationEnabled = true });
    fake.callbacks.onOpened();
    CHECK(queries == 1 && fake.outputs.analysisSize.width == 1920 && fake.outputs.jpegSize.width == 4000);
    int surface = 0, replacement = 0;
    auto preview = camera.PreviewBinding(CameraPreviewStream::Primary);
    preview.update({ &surface }, { 1440, 1080 }, true);
    CHECK(queries == 3 && fake.outputs.preview.nativeWindow == &surface && fake.outputs.jpegSize.width == 4000);
    CHECK((fake.outputs.analysisSize == kiln::ui::IntSize{ 1280, 720 } && fake.request.stabilization == StabilizationMode::Preview));
    camera.SetTargetRotation(90);
    CHECK((camera.ResolutionInfo(CameraResolutionOutput::Analysis) == CameraResolutionInfo{{1280,720},{0,0,1280,720},0}));
    preview.update({ &surface }, {}, false);
    CHECK(queries == 4 && fake.outputs.analysisSize.width == 1920);
    // A caller-supplied window has no known consumer; don't guess its descriptor.
    camera.SetPreviewSurface({ &surface }, { 1440, 1080 });
    CHECK(queries == 4 && fake.outputs.analysisSize.width == 1920);
    unknown = true;
    preview.update({ &surface }, { 1440, 1080 }, true);
    CHECK(queries == 5 && fake.outputs.analysisSize.width == 1920);
    unknown = mayResize = fake.acceptsOutputs = false;
    preview.update({ &replacement }, { 1440, 1080 }, true);
    CHECK(queries == 8 && fake.outputs.preview.nativeWindow == &replacement && fake.outputs.analysisSize.width == 1920);
    CHECK(camera.State().error == CameraState::Error::StreamConfig);
    CHECK(!camera.ResolutionInfo(CameraResolutionOutput::Analysis));
}

TEST(CameraAnalysisPixelShiftMatchesOemAndDoesNotMutateBorrowedPlanes) {
    using kiln::media::detail::NeedsAnalysisPixelShift;
    CHECK(NeedsAnalysisPixelShift("MOTOROLA", "other", "motog3"));
    CHECK(NeedsAnalysisPixelShift("other", "samsung", "SM-A920F"));
    CHECK(NeedsAnalysisPixelShift("Xiaomi", "other", "Mi A1"));
    CHECK(!NeedsAnalysisPixelShift("other", "other", "MotoG3"));
    CHECK(!NeedsAnalysisPixelShift("samsung", "samsung", "SM-A920G"));
    FakeCamera fake;
    fake.info.yuvSizes = { { 640, 480 } };
    fake.info.analysisNeedsPixelShift = true;
    fake.Install();
    const std::uint8_t y[]{ 1, 2, 3, 4, 99, 5, 6, 7, 8 };
    const std::uint8_t chroma[]{ 10, 20, 11, 21 };
    const ImageFrame frame{ .width = 4, .height = 2,
        .planes = {{{ y, sizeof(y), 5, 1 }, { chroma + 1, sizeof(chroma) - 1, 4, 2 }, { chroma, sizeof(chroma), 4, 2 }}}, .planeCount = 3 };
    Camera corrected("0", { .imageAnalysis = ImageAnalysisOptions{ .format = AnalysisFormat::Nv21 } });
    fake.callbacks.onOpened();
    int calls = 0;
    corrected.SetAnalyzer([&](const ImageFrame& f) {
        ++calls;
        CHECK(f.planes[0].data != y && f.planes[0].size == 8 && f.planes[2].size == 4);
        CHECK((std::vector<std::uint8_t>(f.planes[0].data, f.planes[0].data + f.planes[0].size) ==
               std::vector<std::uint8_t>{ 2, 3, 4, 99, 6, 7, 8, 8 }));
        CHECK((std::vector<std::uint8_t>(f.planes[2].data, f.planes[2].data + f.planes[2].size) ==
               std::vector<std::uint8_t>{ 11, 21, 11, 21 }));
    });
    fake.callbacks.onAnalysisFrame(frame);
    CHECK(calls == 1 && y[0] == 1 && chroma[0] == 10);
    Camera unshifted("0", { .imageAnalysis = ImageAnalysisOptions{ .onePixelShiftEnabled = false } });
    fake.callbacks.onOpened();
    unshifted.SetAnalyzer([&](const ImageFrame& f) { CHECK(f.planes[0].data == y && f.planes[2].data == chroma); });
    fake.callbacks.onAnalysisFrame(frame);
}

TEST(CameraAnalysisRotatesStridedPlanesAndCrop) {
    FakeCamera fake;
    fake.info.yuvSizes = { { 640, 480 } };
    fake.Install();
    Camera camera("0", { .imageAnalysis = ImageAnalysisOptions{ .outputImageRotationEnabled = true } });
    fake.callbacks.onOpened();
    const std::uint8_t luma[]{ 1, 0, 2, 0, 3, 0, 4, 0, 5, 0, 6 };
    const std::uint8_t u[]{ 7, 0, 8 }, v[]{ 9, 0, 10 };
    const ImageFrame source{ .width = 3, .height = 2,
        .planes = {{{ luma, sizeof(luma), 6, 2 }, { u, sizeof(u), 4, 2 }, { v, sizeof(v), 4, 2 }}},
        .planeCount = 3, .timestampNs = 42, .cropRect = { 1, 0, 3, 1 } };
    int width = 0, height = 0, rotation = -1;
    ui::IntRect crop;
    std::array<std::vector<std::uint8_t>, 3> bytes;
    bool borrowed = false;
    camera.SetAnalyzer([&](const ImageFrame& f) {
        width = f.width; height = f.height; rotation = f.rotationDegrees; crop = f.cropRect;
        borrowed = f.planes[0].data == luma;
        CHECK(f.timestampNs == 42 && f.planeCount == 3);
        for (int i = 0; i < f.planeCount; ++i) bytes[i].assign(f.planes[i].data, f.planes[i].data + f.planes[i].size);
    });
    fake.callbacks.onAnalysisFrame(source); // Back camera, 90 degrees relative to the default target.
    CHECK(width == 2 && height == 3 && rotation == 0 && !borrowed);
    CHECK((crop == ui::IntRect{ 1, 1, 2, 3 }));
    CHECK((bytes[0] == std::vector<std::uint8_t>{ 4, 1, 5, 2, 6, 3 }));
    CHECK((bytes[1] == std::vector<std::uint8_t>{ 7, 8 } && bytes[2] == std::vector<std::uint8_t>{ 9, 10 }));
    camera.SetTargetRotation(270);
    fake.callbacks.onAnalysisFrame(source);
    CHECK(width == 3 && height == 2 && rotation == 0);
    CHECK((bytes[0] == std::vector<std::uint8_t>{ 6, 5, 4, 3, 2, 1 }));
    CHECK((crop == ui::IntRect{ 0, 1, 2, 2 }));
    camera.SetTargetRotation(180);
    fake.callbacks.onAnalysisFrame(source);
    CHECK((bytes[0] == std::vector<std::uint8_t>{ 3, 6, 2, 5, 1, 4 }));
    CHECK((crop == ui::IntRect{ 0, 0, 1, 2 }));
    camera.SetTargetRotation(90);
    fake.callbacks.onAnalysisFrame(source);
    CHECK(width == 3 && height == 2 && rotation == 0 && borrowed && crop == source.cropRect);
}

TEST(CameraAnalysisRgbaRotatesAfterColorConversion) {
    FakeCamera fake;
    fake.info.yuvSizes = { { 640, 480 } };
    fake.Install();
    Camera camera("0", { .imageAnalysis = ImageAnalysisOptions{ .format = AnalysisFormat::Rgba8888, .outputImageRotationEnabled = true } });
    fake.callbacks.onOpened();
    const std::uint8_t y[]{ 64, 96, 128, 160, 192, 224 }, u[]{ 128, 220 }, v[]{ 128, 32 };
    const ImageFrame source{ .width = 3, .height = 2,
        .planes = {{{ y, sizeof(y), 3, 1 }, { u, sizeof(u), 2, 1 }, { v, sizeof(v), 2, 1 }}}, .planeCount = 3 };
    const auto rgba = YuvToRgba(source);
    int frames = 0;
    camera.SetAnalyzer([&](const ImageFrame& f) {
        ++frames;
        CHECK(f.format == AnalysisFormat::Rgba8888 && f.planeCount == 1 && f.width == 2 && f.height == 3);
        CHECK(f.rotationDegrees == 0 && (f.cropRect == ui::IntRect{ 0, 0, 2, 3 }));
        const auto& plane = f.planes[0];
        CHECK(plane.pixelStride == 4 && plane.rowStride == 8 && plane.size == 24);
        if (!plane.data || plane.size != 24) return;
        int dst = 0;
        for (int index : { 3, 0, 4, 1, 5, 2 }) {
            CHECK(std::equal(rgba.data() + index * 4, rgba.data() + index * 4 + 4, plane.data + dst));
            dst += 4;
        }
    });
    fake.callbacks.onAnalysisFrame(source);
    CHECK(frames == 1);
}

TEST(CameraAnalysisNv21PacksRotatedPlanesInVuOrderAndBorrowsNativeNv21) {
    FakeCamera fake;
    fake.info.yuvSizes = { { 640, 480 } };
    fake.Install();
    Camera camera("0", { .imageAnalysis = ImageAnalysisOptions{ .format = AnalysisFormat::Nv21, .outputImageRotationEnabled = true } });
    fake.callbacks.onOpened();
    const std::uint8_t y[]{ 1, 2, 3, 0, 4, 5, 6 }, u[]{ 10, 0, 20 }, v[]{ 30, 0, 40 }, vu[]{ 33, 11, 44, 22 };
    ImageFrame source{ .width = 3, .height = 2,
        .planes = {{{ y, sizeof(y), 4, 1 }, { u, sizeof(u), 4, 2 }, { v, sizeof(v), 4, 2 }}}, .planeCount = 3 };
    int frames = 0;
    camera.SetAnalyzer([&](const ImageFrame& f) {
        ++frames;
        CHECK(f.format == AnalysisFormat::Nv21 && f.rotationDegrees == 0 && f.planeCount == 3);
        CHECK(f.planes[1].pixelStride == 2 && f.planes[2].pixelStride == 2 && f.planes[1].data == f.planes[2].data + 1);
        if (frames == 1) {
            CHECK(f.width == 2 && f.height == 3 && f.planes[2].rowStride == 2);
            const std::vector<std::uint8_t> actualVu(f.planes[2].data, f.planes[2].data + f.planes[2].size);
            CHECK((actualVu == std::vector<std::uint8_t>{ 30, 10, 40, 20 }));
        } else CHECK(f.width == 3 && f.height == 2 && f.planes[2].rowStride == 4 && f.planes[2].data == vu && f.planes[0].data == y);
    });
    fake.callbacks.onAnalysisFrame(source);
    camera.SetTargetRotation(90);
    source.planes[1] = { vu + 1, sizeof(vu) - 1, 4, 2 };
    source.planes[2] = { vu, sizeof(vu), 4, 2 };
    fake.callbacks.onAnalysisFrame(source);
    CHECK(frames == 2);
    source.planes[2].size = 2;
    fake.callbacks.onAnalysisFrame(source);
    CHECK(frames == 2); // A truncated frame must not be delivered as valid NV21.
}

TEST(CameraAnalysisSensorMatrixUsesCenteredAspectCropAndPinnedRotationOrder) {
    FakeCamera fake;
    fake.info.yuvSizes = { { 640, 480 } };
    fake.info.activeArray = { 20, 40, 1620, 1040 }; // wider than the negotiated output, and offset
    fake.Install();
    auto options = CameraOptions{ .imageAnalysis = ImageAnalysisOptions{ .outputImageRotationEnabled = true } };
    Camera camera("0", options);
    fake.callbacks.onOpened();
    constexpr int width = 8, height = 6;
    const std::uint8_t y[width * height]{}, u[width * height / 4]{}, v[width * height / 4]{};
    ImageFrame buffer{ .width = width, .height = height,
        .planes = {{{ y, sizeof(y), width, 1 }, { u, sizeof(u), width / 2, 1 }, { v, sizeof(v), width / 2, 1 }}}, .planeCount = 3 };
    std::optional<std::array<float, 9>> transform;
    camera.SetAnalyzer([&](const ImageFrame& frame) { transform = frame.sensorToBufferTransform; });
    const auto check = [&](std::array<float, 9> expected) {
        CHECK(transform.has_value());
        if (transform) for (std::size_t i = 0; i < expected.size(); ++i) CHECK_NEAR((*transform)[i], expected[i], 1e-5f);
    };
    // Uniform scale 0.006, rendered region centered horizontally: offset -0.92,-0.24.
    fake.callbacks.onAnalysisFrame(buffer);
    check({ 0, -0.006f, -0.884f, 0.006f, 0, -0.24f, 0, 0, 1 });
    camera.SetTargetRotation(90); // Return to the original buffer; no stale rotation or crop.
    fake.callbacks.onAnalysisFrame(buffer);
    check({ 0.006f, 0, -0.92f, 0, 0.006f, -0.24f, 0, 0, 1 });
    fake.info.activeArray = {};
    Camera unknown("0", options);
    fake.callbacks.onOpened();
    unknown.SetAnalyzer([&](const ImageFrame& frame) { transform = frame.sensorToBufferTransform; });
    fake.callbacks.onAnalysisFrame(buffer);
    CHECK(!transform);

    auto host = GetCameraHost();
    host.physicalCameras = [](const std::string&) {
        return std::vector<PhysicalCameraInfo>{ { .id = "wide", .yuvSizes = { { 640, 480 } }, .activeArray = { 10, 12, 810, 612 } } };
    };
    SetCameraHost(std::move(host));
    options.physicalCameras.imageAnalysis = "wide";
    Camera routed("0", options);
    fake.callbacks.onOpened();
    routed.SetAnalyzer([&](const ImageFrame& frame) { transform = frame.sensorToBufferTransform; });
    fake.callbacks.onAnalysisFrame(buffer);
    check({ .01f, 0, -.1f, 0, .01f, -.12f, 0, 0, 1 });
}

TEST(CameraAnalysisPrivateRequiresDeclaredHardwareOutputAndKeepsRotationMetadata) {
    FakeCamera fake;
    fake.Install();
    const auto options = CameraOptions{ .imageAnalysis = ImageAnalysisOptions{ .format = AnalysisFormat::Private } };
    Camera unsupported("0", options);
    CHECK(fake.opens == 0 && unsupported.State().error == CameraState::Error::StreamConfig);
    fake.info.privateAnalysisAvailable = true;
    auto rotated = options;
    rotated.imageAnalysis->outputImageRotationEnabled = true;
    Camera invalid("0", rotated);
    CHECK(fake.opens == 0 && invalid.State().error == CameraState::Error::StreamConfig);
    Camera camera("0", options);
    fake.callbacks.onOpened();
    CHECK(fake.opens == 1 && fake.outputs.privateAnalysis && (fake.outputs.analysisSize == ui::IntSize{ 640, 480 }));
    auto* buffer = reinterpret_cast<AHardwareBuffer*>(1);
    int frames = 0;
    camera.SetAnalyzer([&](const ImageFrame& f) {
        ++frames;
        CHECK(f.hardwareBuffer == buffer && f.format == AnalysisFormat::Private && f.planeCount == 0 && f.rotationDegrees == 90);
    });
    fake.callbacks.onAnalysisFrame({ .width = 640, .height = 480, .format = AnalysisFormat::Private, .hardwareBuffer = buffer });
    CHECK(frames == 1);
}

TEST(CameraAnalysisNegotiatesBackpressureAndDepth) {
    FakeCamera fake;
    fake.info.yuvSizes = { { 640, 480 } };
    fake.Install();
    {
        Camera latest("0", { .imageAnalysis = ImageAnalysisOptions{ .queueDepth = 0 } });
        fake.callbacks.onOpened();
        CHECK(fake.outputs.analysisFifoDepth == 0 && fake.outputs.analysisSize.width == 640);
    }
    {
        Camera fifo("0", { .imageAnalysis = ImageAnalysisOptions{ .backpressure = AnalysisBackpressure::BlockProducer } });
        fake.callbacks.onOpened();
        CHECK(fake.outputs.analysisFifoDepth == 6);
    }
    {
        Camera fifo("0", { .imageAnalysis = ImageAnalysisOptions{ .backpressure = AnalysisBackpressure::BlockProducer, .queueDepth = 2 } });
        fake.callbacks.onOpened();
        fifo.SetPreviewSurface({ reinterpret_cast<void*>(1) }, { 640, 480 });
        CHECK(fake.outputs.analysisFifoDepth == 2);
    }
    const int opened = fake.opens;
    Camera invalid("0", { .imageAnalysis = ImageAnalysisOptions{ .backpressure = AnalysisBackpressure::BlockProducer, .queueDepth = 0 } });
    CHECK(invalid.State().error == CameraState::Error::StreamConfig && fake.opens == opened);
    fake.info.yuvSizes.clear();
    Camera noYuv("0", { .imageAnalysis = ImageAnalysisOptions{} });
    CHECK(noYuv.State().error == CameraState::Error::StreamConfig && fake.opens == opened);
}

TEST(CameraControlsAsCameraX) {
    auto& d = rt::Dispatcher::Main();
    const bool wasVirtual = d.VirtualTime();
    d.SetVirtualTime(true);
    FakeCamera fake;
    fake.Install();
    {
        Camera camera("0", { .imageCapture = ImageCaptureOptions{} });
        CHECK(fake.opens == 1 && camera.State().type == CameraState::Type::Opening);
        CHECK(camera.State().exposure.isExposureCompensationSupported && camera.State().exposure.rangeLower == -12);
        Outcome o;
        // Not open yet: the zoom state changes, the operation is cancelled.
        camera.SetZoomRatio(2, o.Done());
        CHECK(o.Failed(CameraError::Kind::OperationCanceled) && o.error->message == "Camera is not active." && camera.State().zoom.zoomRatio == 2);
        camera.EnableTorch(true, o.Done());
        CHECK(o.Failed(CameraError::Kind::OperationCanceled) && camera.State().torch == TorchState::Off);
        fake.callbacks.onOpened();
        // Opened: configured with the 4:3 JPEG stream, the zoom asked for before.
        CHECK(camera.State().type == CameraState::Type::Open && fake.configures == 1);
        CHECK((fake.outputs.jpegSize == ui::IntSize{ 4000, 3000 }) && fake.request.zoomRatio == 2 && fake.request.afMode == 4);
        // Zoom: out of range fails; in range completes with the next frame; a newer one cancels it.
        camera.SetZoomRatio(9, o.Done());
        CHECK(o.Failed(CameraError::Kind::IllegalArgument));
        Outcome first, second;
        camera.SetZoomRatio(3, first.Done());
        camera.SetLinearZoom(1, second.Done());
        CHECK(first.Failed(CameraError::Kind::OperationCanceled) && !second.called);
        CHECK(camera.State().zoom.zoomRatio == 8 && camera.State().zoom.linearZoom == 1 && fake.request.zoomRatio == 8);
        fake.Frame();
        CHECK(second.Ok());
        camera.SetLinearZoom(1.5f, o.Done());
        CHECK(o.Failed(CameraError::Kind::IllegalArgument));
        // Torch: on at once, AE kept on, done with the frame.
        camera.EnableTorch(true, o.Done());
        CHECK(!o.called && camera.State().torch == TorchState::On && fake.request.torch && fake.request.aeMode == 1);
        fake.Frame();
        CHECK(o.Ok());
        camera.EnableTorch(false);
        // Exposure compensation: within the range.
        camera.SetExposureCompensationIndex(13, o.Done());
        CHECK(o.Failed(CameraError::Kind::IllegalArgument));
        camera.SetExposureCompensationIndex(-3, o.Done());
        fake.Frame();
        CHECK(o.Ok() && fake.request.aeCompensation == -3 && camera.State().exposure.exposureCompensationIndex == -3);
        // Flash modes choose AE's mode.
        camera.SetFlashMode(FlashMode::Auto);
        CHECK(fake.request.aeMode == 2);
        camera.SetFlashMode(FlashMode::On);
        CHECK(fake.request.aeMode == 3);
        camera.SetFlashMode(FlashMode::Off);
        CHECK(fake.request.aeMode == 1);
        // The preview's surface reconfigures the session.
        int window = 0;
        camera.SetPreviewSurface({ &window }, camera.PreviewSize());
        CHECK(fake.configures == 2 && (fake.outputs.previewSize == ui::IntSize{ 1440, 1080 }));
        // A fatal error closes it; controls are then not active.
        fake.callbacks.onError(CameraState::Error::CameraFatal, "device failed");
        CHECK(fake.closes == 1); // Release the failed owner before the app drops its binding.
        CHECK(camera.State().type == CameraState::Type::Closed && camera.State().error == CameraState::Error::CameraFatal);
        camera.SetZoomRatio(1, o.Done());
        CHECK(o.Failed(CameraError::Kind::OperationCanceled));
    }
    CHECK(fake.closes == 1);
    {
        // No flash unit: the torch is refused.
        fake.info.hasFlashUnit = false;
        Camera camera("0");
        fake.callbacks.onOpened();
        Outcome o;
        camera.EnableTorch(true, o.Done());
        CHECK(o.Failed(CameraError::Kind::IllegalState) && o.error->message == "No flash unit");
        camera.SetTorchStrengthLevel(1, o.Done());
        CHECK(o.Failed(CameraError::Kind::IllegalState) && !camera.Info().SupportsTorchStrength() && camera.State().torchStrengthLevel == 1);
        fake.info.hasFlashUnit = true;
    }
    d.RunPending();
    d.SetVirtualTime(wasVirtual);
}

TEST(CameraControlAcknowledgementsExpireAndIgnoreOlderRequests) {
    auto& d = rt::Dispatcher::Main();
    const bool wasVirtual = d.VirtualTime();
    d.SetVirtualTime(true);
    auto advance = [&](int milliseconds) {
        d.RunPending();
        d.AdvanceTimeBy(std::chrono::milliseconds(milliseconds));
        d.RunPending();
    };
    FakeCamera fake;
    fake.Install();
    {
        Outcome first, second, reset, onClose;
        Camera camera("0");
        fake.callbacks.onOpened();
        camera.EnableTorch(true, first.Done());
        const auto old = fake.request.revision;
        advance(3000);
        CHECK(!first.called);
        camera.EnableTorch(false, second.Done());
        CHECK(first.Failed(CameraError::Kind::OperationCanceled) && fake.request.revision != old);
        fake.callbacks.onResult(CameraFrameResult{ .requestRevision = old });
        advance(500);
        CHECK(!second.called); // Past the superseded request's deadline, not ours.
        advance(2999);
        CHECK(!second.called);
        advance(1);
        CHECK(second.Ok());
        camera.CancelFocusAndMetering(reset.Done());
        CHECK(!reset.called);
        advance(3500);
        CHECK(reset.Ok());
        std::optional<FocusMeteringResult> metering;
        camera.StartFocusAndMetering(FocusMeteringAction::Of({}, kMeteringAe), [&](auto result, auto error) {
            CHECK(!error);
            metering = result;
        });
        CHECK(!metering);
        advance(3500);
        CHECK(metering && !metering->isFocusSuccessful);
        int closeCalls = 0;
        camera.EnableTorch(true, [done = onClose.Done(), &closeCalls](auto error) {
            ++closeCalls;
            done(std::move(error));
        });
        fake.callbacks.onError(CameraState::Error::CameraFatal, "closed");
        CHECK(onClose.Failed(CameraError::Kind::OperationCanceled));
        advance(3500);
        CHECK(closeCalls == 1 && onClose.Failed(CameraError::Kind::OperationCanceled));
    }
    d.RunPending();
    d.SetVirtualTime(wasVirtual);
}

TEST(CameraPreviewReportsFocusResultsOnlyForActiveTaps) {
    FakeCamera fake;
    fake.Install();
    Camera camera("0");
    fake.callbacks.onOpened();
    ui::Owner owner;
    owner.SetDensity({1, 1});
    rt::Composition comp(owner.Root(), rt::Dispatcher::Main());
    bool enabled = true, visible = true;
    std::vector<bool> results;
    auto draw = [&] {
        comp.SetContent([&] {
            if (visible) foundation::CameraPreview({}, camera, {
                .tapToFocus = enabled, .pinchToZoom = false,
                .onTapToFocus = [&](bool focused) { results.push_back(focused); },
            });
        });
        comp.Recompose();
        owner.MeasureAndLayout({100, 100});
        rt::Dispatcher::Main().RunPending();
    };
    std::int64_t time = 0;
    auto tap = [&] {
        for (const bool down : {true, false}) {
            ui::RawPointerEvent event;
            event.type = down ? ui::PointerEventType::Press : ui::PointerEventType::Release;
            event.uptimeMillis = time += 20;
            event.pointers.push_back({1, {30, 30}, down, ui::PointerType::Touch, {}});
            owner.ProcessPointer(event);
        }
    };
    draw();
    tap();
    tap(); // Supersedes the previous AF request; no failure callback.
    CHECK(std::ranges::count(fake.triggers, CameraTrigger::AfStart) == 2 && results.empty());
    fake.Frame(kAfStateFocusedLocked);
    CHECK(results == std::vector<bool>{true});
    tap();
    fake.Frame(kAfStateNotFocusedLocked);
    CHECK((results == std::vector<bool>{true, false}));
    tap();
    enabled = false;
    draw();
    fake.Frame(kAfStateNotFocusedLocked);
    CHECK(results.size() == 2);
    enabled = true;
    draw();
    tap();
    CHECK(std::ranges::count(fake.triggers, CameraTrigger::AfStart) == 5);
    visible = false;
    draw();
    fake.Frame(kAfStateNotFocusedLocked);
    CHECK(results.size() == 2);
}

TEST(CameraFocusAndMeteringAsCameraX) {
    auto& d = rt::Dispatcher::Main();
    const bool wasVirtual = d.VirtualTime();
    d.SetVirtualTime(true);
    FakeCamera fake;
    fake.Install();
    {
        Camera camera("0");
        std::optional<FocusMeteringResult> result;
        std::optional<CameraError> error;
        int calls = 0;
        auto done = [&](std::optional<FocusMeteringResult> r, std::optional<CameraError> e) {
            ++calls;
            result = r;
            error = e;
        };
        camera.StartFocusAndMetering(FocusMeteringAction::Of({ 0.5f, 0.5f }), done);
        CHECK(calls == 1 && error && error->message == "Camera is not active.");
        fake.callbacks.onOpened();
        // A tap: AF locks (AUTO mode, triggered), AE and AWB only meter; the regions in the
        // active array (800x600, the preview's 4:3).
        calls = 0;
        camera.StartFocusAndMetering(FocusMeteringAction::Of({ 0.5f, 0.5f }), done);
        CHECK(fake.request.afMode == 1 && fake.triggers.back() == CameraTrigger::AfStart);
        CHECK(fake.request.afRegions && fake.request.afRegions->size() == 1 && ((*fake.request.afRegions)[0].rect == ui::IntRect{ 340, 255, 460, 345 }));
        CHECK(fake.request.aeRegions && fake.request.awbRegions && !fake.request.aeLock);
        // An unsupported action must not cancel the active tap or its timers.
        int invalidCalls = 0;
        camera.StartFocusAndMetering({}, [&](auto rejected, std::optional<CameraError> invalid) {
            ++invalidCalls;
            CHECK(!rejected && invalid && invalid->kind == CameraError::Kind::IllegalArgument);
        });
        CHECK(invalidCalls == 1 && calls == 0 && fake.triggers.back() == CameraTrigger::AfStart);
        fake.Frame(kAfStateActiveScan);
        CHECK(calls == 0);
        fake.Frame(kAfStateFocusedLocked);
        CHECK(calls == 1 && result && result->isFocusSuccessful && !error);
        // Not in focus when locked.
        calls = 0;
        camera.StartFocusAndMetering(FocusMeteringAction::Of({ 0.2f, 0.2f }), done);
        fake.Frame(kAfStateNotFocusedLocked);
        CHECK(calls == 1 && result && !result->isFocusSuccessful);
        // A newer action cancels the one in progress.
        int firstCalls = 0;
        std::optional<CameraError> firstError;
        camera.StartFocusAndMetering(FocusMeteringAction::Of({ 0.5f, 0.5f }), [&](auto, std::optional<CameraError> e) {
            ++firstCalls;
            firstError = e;
        });
        calls = 0;
        camera.StartFocusAndMetering(FocusMeteringAction::Of({ 0.6f, 0.6f }), done);
        CHECK(firstCalls == 1 && firstError && firstError->kind == CameraError::Kind::OperationCanceled);
        // Not focused within 5 s: unsuccessful; auto cancel (also 5 s) resets AF afterwards.
        d.AdvanceTimeBy(std::chrono::milliseconds(5000));
        d.RunPending();
        CHECK(calls == 1 && result && !result->isFocusSuccessful);
        CHECK(fake.request.afMode == 4 && fake.triggers.back() == CameraTrigger::AfCancel);
        CHECK(fake.request.afRegions && (*fake.request.afRegions)[0].weight == 0);
        // A shorter auto cancel cancels before the focus timeout: the operation is cancelled.
        calls = 0;
        auto shortAction = FocusMeteringAction::Of({ 0.5f, 0.5f });
        shortAction.autoCancelDurationMs = 500;
        camera.StartFocusAndMetering(shortAction, done);
        d.AdvanceTimeBy(std::chrono::milliseconds(500));
        d.RunPending();
        CHECK(calls == 1 && (!result || !result->isFocusSuccessful));
        // AE locking too: AE converges and locks, then AF.
        calls = 0;
        auto lockAe = FocusMeteringAction::Of({ 0.5f, 0.5f });
        lockAe.lockingMode = kMeteringAf | kMeteringAe;
        camera.StartFocusAndMetering(lockAe, done);
        fake.Frame(kAfStateActiveScan, kAeStateSearching);
        CHECK(!fake.request.aeLock && calls == 0);
        fake.Frame(kAfStateActiveScan, kAeStateConverged);
        CHECK(fake.request.aeLock && calls == 0);
        fake.Frame(kAfStateFocusedLocked, kAeStateLocked);
        CHECK(calls == 1 && result && result->isFocusSuccessful);
        camera.CancelFocusAndMetering();
        CHECK(!fake.request.aeLock && fake.request.afMode == 4);
        // AE / AWB points only: regions update, no AF; the next frame answers, not focused.
        calls = 0;
        camera.StartFocusAndMetering(FocusMeteringAction::Of({ 0.5f, 0.5f }, kMeteringAe | kMeteringAwb), done);
        CHECK(fake.request.afMode == 4);
        fake.Frame();
        CHECK(calls == 1 && result && !result->isFocusSuccessful);
        // Points the camera cannot meter: refused.
        fake.info.maxAfRegions = fake.info.maxAeRegions = fake.info.maxAwbRegions = 0;
    }
    {
        Camera camera("0");
        fake.callbacks.onOpened();
        std::optional<CameraError> error;
        camera.StartFocusAndMetering(FocusMeteringAction::Of({ 0.5f, 0.5f }), [&](auto, std::optional<CameraError> e) { error = e; });
        CHECK(error && error->kind == CameraError::Kind::IllegalArgument);
        CHECK(!camera.IsFocusMeteringSupported(FocusMeteringAction::Of({ 0.5f, 0.5f })));
    }
    d.RunPending();
    d.SetVirtualTime(wasVirtual);
}

TEST(CameraRecordingFollowsTheDeviceProfile) {
    using Candidates = std::vector<std::pair<int, int>>;
    const auto tried = RecordingAudioCandidates(2, 48000, 2);
    CHECK(tried.size() == 20 && tried[0] == std::pair(2, 48000) && tried[1] == std::pair(2, 44100) && tried[10] == std::pair(1, 48000));
    const auto unusual = RecordingAudioCandidates(1, 46050);   // halfway between two: the code's order, lowest first
    CHECK(unusual.size() == 11 && (Candidates(unusual.begin(), unusual.begin() + 3) == Candidates{ { 1, 46050 }, { 1, 44100 }, { 1, 48000 } }));
    FakeCamera fake;
    fake.Install();
    auto config = [&](const VideoCaptureOptions& video, std::optional<RecordingProfile> profile) {
        RecordingConfig out;
        SetCameraHost({
            .cameras = [&] { return std::vector<CameraInfo>{ fake.info }; },
            .open = [&](const std::string&, CameraHost::Callbacks c) { fake.callbacks = std::move(c); return std::uint64_t(7); },
            .configure = [](auto...) { return true; },
            .setRequest = [](auto...) {},
            .close = [](auto) {},
            .startRecording = [&](std::uint64_t, const RecordingConfig& c, RecordingCallbacks) { out = c; return std::uint64_t(1); },
            .stopRecording = [](auto) {},
            .createCompositor = [](std::span<const ui::IntSize>, kiln::Function<void()>) { return std::make_shared<FakeStage>(); },
            .recordingProfile = [&](const std::string& id, ui::IntSize size) {
                CHECK(id == "0" && size == (ui::IntSize{ 1920, 1080 }));
                return profile;
            },
            .recordingEncoders = [] { return media::detail::RecordingEncoders{ .video = { "video/avc", "video/hevc", "video/x-vnd.on2.vp8" },
                .hardwareVideo = { "video/hevc", "video/x-vnd.on2.vp8" }, .audio = { "audio/mp4a-latm", "audio/opus", "audio/3gpp" }, .apiLevel = 34 }; },
            .encodesVideoSize = [](const std::string&, ui::IntSize) { return true; },
        });
        Camera camera("0", { .videoCapture = video });
        fake.callbacks.onOpened();
        camera.StartRecording({ .file = "/tmp/a.mp4" }, true, [](const VideoRecordEvent&) {}).Stop();
        return out;
    };
    const RecordingProfile declared{ .container = RecordingContainer::Mpeg4, .video = { { "video/avc", 17'000'000, 30 } },
                                     .audio = { { "audio/mp4a-latm", 192'000, 48000, 2, 2 } } };
    auto c = config({}, declared);
    CHECK(c.videoBitrate == 17'000'000 && c.sampleRate == 48000 && c.channels == 2 && c.fallbackChannels == 2 && c.audioBitrate == 192'000 && !c.audioBitrateChosen);
    c = config({ .targetAudioChannelCount = 1, .targetAudioSampleRate = 24000 }, declared);
    CHECK(c.sampleRate == 24000 && c.channels == 1 && c.fallbackChannels == 2 && c.audioBitrate == 48'000);   // scaled
    c = config({ .targetVideoEncodingBitRate = 5'000'000, .targetAudioEncodingBitRate = 96'000 }, declared);
    CHECK(c.videoBitrate == 5'000'000 && c.audioBitrate == 96'000 && c.audioBitrateChosen);
    // For another codec: converted from the device's, never below the default.
    c = config({ .videoMimeType = "video/hevc" }, declared);
    CHECK(c.format.videoMimeType == "video/hevc" && c.format.container == RecordingContainer::Mpeg4 && c.videoBitrate == 11'900'000 && c.sampleRate == 48000);
    CHECK(config({ .videoMimeType = "video/hevc" }, RecordingProfile{ .video = { { "video/avc", 1'000'000, 30 } } }).videoBitrate == 9'000'000);
    // WebM has no orientation: the frames are turned instead of the file's hint.
    c = config({ .videoMimeType = "video/x-vnd.on2.vp8" }, declared);
    CHECK(c.format.container == RecordingContainer::WebM && c.format.audioMimeType == "audio/opus" && c.sampleRate == 48000 && c.orientationHint == 0 && c.pixelRotation == 90 && c.processor);
    c = config({ .audioMimeType = "audio/3gpp" }, declared);
    CHECK(c.format.videoMimeType == "video/avc" && c.sampleRate == 8000 && c.channels == 1 && c.audioBitrate == 12'200 && c.audioBitrateChosen && c.orientationHint == 90);
    c = config({}, std::nullopt);
    CHECK(c.videoBitrate == 9'000'000 && c.sampleRate == 44100 && c.channels == 1 && c.audioBitrate == 71'662);
    // The device's profile names a newer codec: that is the default there.
    CHECK(config({}, RecordingProfile{ .container = RecordingContainer::Mpeg4, .video = { { "video/hevc", 8'000'000, 30 } }, .audio = { { "audio/mp4a-latm", 96'000, 48000, 1, 2 } } })
              .format.videoMimeType == "video/hevc");
    // Formats this device doesn't encode are refused when the camera is bound.
    config({}, declared);
    CHECK((SupportedRecordingVideoMimeTypes() == std::vector<std::string>{ "video/hevc", "video/x-vnd.on2.vp8", "video/avc" }));
    Camera refused("0", { .videoCapture = VideoCaptureOptions{ .videoMimeType = "video/av01" } });
    CHECK(refused.State().error == CameraState::Error::StreamConfig);
}

TEST(RecordingFormatsResolveAsCameraX) {
    // MediaConfigUtilTest.
    using enum RecordingContainer;
    const media::detail::RecordingEncoders all{ .video = { "video/avc", "video/hevc", "video/av01", "video/x-vnd.on2.vp9" },
                                         .audio = { "audio/mp4a-latm", "audio/vorbis", "audio/opus" }, .apiLevel = 34 };
    auto resolve = [&](const RecordingProfile* p, std::string_view v, std::string_view a, const media::detail::RecordingEncoders& e) { return media::detail::ResolveRecordingFormat(p, v, a, e); };
    auto f = resolve(nullptr, {}, {}, all);
    CHECK(f.container == Mpeg4 && f.videoMimeType == "video/avc" && f.audioMimeType == "audio/mp4a-latm");
    f = resolve(nullptr, {}, "audio/opus", all);
    CHECK(f.container == WebM && f.videoMimeType == "video/x-vnd.on2.vp9" && f.audioMimeType == "audio/opus");
    f = resolve(nullptr, "video/x-vnd.on2.vp9", {}, all);
    CHECK(f.container == WebM && f.audioMimeType == "audio/vorbis");
    CHECK(resolve(nullptr, "video/av01", {}, all).audioMimeType == "audio/mp4a-latm");
    f = resolve(nullptr, "video/av01", "audio/opus", all);   // held together by no container: the defaults
    CHECK(f.container == Mpeg4 && f.videoMimeType == "video/av01" && f.audioMimeType == "audio/opus");
    auto silent = all;
    silent.audio.clear();
    CHECK(resolve(nullptr, "video/hevc", {}, silent).audioMimeType.empty());
    // An HDR profile is not for an SDR recording, and a codec without an encoder is no use.
    const RecordingProfile profile{ .container = Mpeg4, .video = { { "video/hevc", 9, 30, 10, 2, true }, { "video/3gpp", 9, 30 }, { "video/hevc", 8, 30 } },
                                    .audio = { { "audio/amr-wb", 9, 16000, 1 }, { "audio/mp4a-latm", 9, 48000, 2, 5 }, { "audio/mp4a-latm", 7, 48000, 2, 2 } } };
    f = resolve(&profile, {}, "audio/mp4a-latm", all);
    CHECK(f.videoProfile && f.videoProfile->bitrate == 8 && f.audioProfile && f.audioProfile->bitrate == 7);
}

TEST(AudioProcessorsRunInOrderAndKeepTime) {
    // Holds sound back to whole blocks and halves the rate by dropping every second frame.
    struct Halve final : AudioProcessor {
        std::vector<std::int16_t> held, out;
        std::size_t block = 8;
        std::optional<PcmFormat> Configure(const PcmFormat& f) override { return PcmFormat{ f.sampleRate / 2, f.channels, f.encoding }; }
        std::size_t QueueInput(std::span<const std::byte> in) override {
            const std::size_t old = held.size(), take = std::min(in.size() / 2, block - old);
            held.resize(old + take);
            if (take) std::memcpy(held.data() + old, in.data(), take * 2);
            if (held.size() == block) {
                for (std::size_t i = 0; i < block; i += 2) out.push_back(held[i]);
                held.clear();
            }
            return take * 2;
        }
        std::span<const std::byte> GetOutput() override {
            ready = std::exchange(out, {});
            return std::as_bytes(std::span(ready));
        }
        std::vector<std::int16_t> ready;
        void Flush() override { held.clear(); out.clear(); }
    };
    struct Count final : PassthroughAudioProcessor {
        std::size_t bytes = 0;
        bool reset = false;
        void OnAudio(std::span<const std::byte> a) override { bytes += a.size(); }
        void OnReset() override { reset = true; }
    };
    auto count = std::make_shared<Count>();
    media::detail::AudioProcessingPipeline pipeline({ count, std::make_shared<Halve>(), std::make_shared<Halve>() });
    const auto format = pipeline.Configure({ 8000, 1, PcmEncoding::Pcm16 });
    CHECK(format && format->sampleRate == 2000 && format->channels == 1);
    std::vector<std::int16_t> got, pcm(20);
    std::vector<std::int64_t> times;
    auto sink = [&](std::span<const std::byte> b, std::int64_t us) {
        const auto at = got.size();
        got.resize(at + b.size() / 2);
        std::memcpy(got.data() + at, b.data(), b.size());
        times.push_back(us);
    };
    for (int packet = 0; packet < 4; ++packet) {
        for (int i = 0; i < 20; ++i) pcm[std::size_t(i)] = std::int16_t(packet * 20 + i);
        pipeline.Process(std::as_bytes(std::span(pcm)), 1'000'000 + packet * 2'500, sink);
    }
    // 80 frames in: five blocks of 16, each 4 frames at a quarter of the rate.
    CHECK(got.size() == 20 && got[1] == 4 && got[19] == 76 && count->bytes == 160);
    CHECK((times == std::vector<std::int64_t>{ 1'000'000, 1'002'000, 1'004'000, 1'006'000, 1'008'000 }));
    pipeline.Flush();
    times.clear();
    for (int i = 0; i < 2; ++i) pipeline.Process(std::as_bytes(std::span(pcm)), 5'000'000 + i * 2'500, sink);
    CHECK(times.size() == 2 && times[0] == 5'000'000);
    pipeline.Reset();
    CHECK(count->reset);
    // The encoder takes 16-bit sound only.
    struct Wide final : AudioProcessor {
        std::optional<PcmFormat> Configure(const PcmFormat& f) override { return PcmFormat{ f.sampleRate, f.channels, PcmEncoding::Float }; }
        std::size_t QueueInput(std::span<const std::byte> in) override { return in.size(); }
        std::span<const std::byte> GetOutput() override { return {}; }
    };
    CHECK(!media::detail::AudioProcessingPipeline({ std::make_shared<Wide>() }).Configure({ 48000, 1 }));
}

TEST(CameraEffectsChangePreviewsRecordingsAndPictures) {
    using enum CameraEffectTargets;
    struct Processor final : SurfaceProcessor {
        int input = 0;
        bool refuse = false;
        std::vector<Stream> started, stopped;
        ui::PlatformSurface Start(const Stream& s) override { started.push_back(s); return { refuse ? nullptr : &input }; }
        void Stop(const Stream& s) override { stopped.push_back(s); }
    };
    auto effect = [](CameraEffectTargets t, std::shared_ptr<SurfaceProcessor> p) {
        return std::make_shared<CameraEffect>(CameraEffect{ .targets = t, .surfaceProcessor = std::move(p) });
    };
    auto processor = std::make_shared<Processor>();
    // CameraEffect and UseCaseGroup's checks.
    CHECK(!media::detail::CameraEffectsProblem({ effect(Preview | ImageCapture, processor) }));
    CHECK(!media::detail::CameraEffectsProblem({ effect(Preview, processor), effect(VideoCapture, processor) }));
    CHECK(media::detail::CameraEffectsProblem({ effect(ImageCapture, processor) }) && media::detail::CameraEffectsProblem({ effect(VideoCapture | ImageCapture, processor) }));
    CHECK(media::detail::CameraEffectsProblem({ effect(Preview, processor), effect(Preview | VideoCapture, processor) }));
    CHECK(media::detail::CameraEffectsProblem({ nullptr }) && media::detail::CameraEffectsProblem({ effect(Preview, nullptr) }));

    FakeCamera fake;
    std::vector<std::shared_ptr<FakeStage>> stages;
    std::vector<ui::IntSize> sizes;
    RecordingConfig recorded;
    auto install = [&] {
        stages.clear();
        sizes.clear();
        processor->started.clear();
        processor->stopped.clear();
        fake.Install();
        CameraHost host = GetCameraHost();
        host.startRecording = [&](std::uint64_t, const RecordingConfig& c, RecordingCallbacks) { recorded = c; return std::uint64_t(1); };
        host.stopRecording = [](auto) {};
        host.createCompositor = [&](std::span<const ui::IntSize> s, kiln::Function<void()>) {
            sizes.push_back(s[0]);
            return stages.emplace_back(std::make_shared<FakeStage>());
        };
        host.encodeJpeg = [](const gfx::ImageBitmap& b, int quality) { return std::vector<std::uint8_t>{ 0xFF, 0xD8, std::uint8_t(b.Width()), std::uint8_t(quality) }; };
        SetCameraHost(std::move(host));
    };
    int view = 0;
    auto record = [&](Camera& camera) { camera.StartRecording({ .file = "/tmp/a.mp4" }, false, [](const VideoRecordEvent&) {}).Stop(); };

    // Both: one stream, recorded as it is shown.
    install();
    {
        Camera camera("0", { .videoCapture = VideoCaptureOptions{}, .effects = { effect(Preview | VideoCapture, processor) } });
        CHECK(camera.PreviewSize() == (ui::IntSize{ 1920, 1080 }));
        camera.SetPreviewSurface({ &view }, camera.PreviewSize());
        fake.callbacks.onOpened();
        CHECK(stages.size() == 1 && fake.outputs.preview.nativeWindow == &processor->input && stages[0]->preview.nativeWindow == &view);
        CHECK(processor->started.size() == 1 && processor->started[0].output.nativeWindow == &stages[0]->window && processor->started[0].sensorOrientation == 90);
        record(camera);
        CHECK(recorded.compositor && recorded.compositor->Input(0).nativeWindow == &processor->input && !recorded.processor);
        recorded = {};
    }
    CHECK(processor->stopped.size() == 1 && stages[0]->closes > 0);
    // The preview only: recordings come from the camera. Recordings only: the other way round.
    install();
    {
        Camera camera("0", { .videoCapture = VideoCaptureOptions{}, .effects = { effect(Preview, processor) } });
        fake.callbacks.onOpened();
        record(camera);
        CHECK(sizes.size() == 1 && sizes[0] == (ui::IntSize{ 1440, 1080 }) && !recorded.compositor && !recorded.processor);
    }
    install();
    {
        Camera camera("0", { .videoCapture = VideoCaptureOptions{}, .effects = { effect(VideoCapture, processor) } });
        camera.SetPreviewSurface({ &view }, camera.PreviewSize());
        fake.callbacks.onOpened();
        CHECK(stages.empty() && fake.outputs.preview.nativeWindow == &view);
        record(camera);
        CHECK(sizes.size() == 1 && sizes[0] == (ui::IntSize{ 1920, 1080 }) && recorded.processor && recorded.processor->Input(0).nativeWindow == &processor->input);
        recorded = {};
    }
    // Pictures with the preview: its frames, upright, with no stream of their own.
    install();
    {
        Camera camera("0", { .imageCapture = ImageCaptureOptions{ .jpegQuality = 80 }, .effects = { effect(Preview | ImageCapture, processor) } });
        fake.callbacks.onOpened();
        CHECK(fake.outputs.jpegSize.width == 0);
        std::optional<ImageCaptureResult> result;
        camera.TakePicture({}, [&](ImageCaptureResult r) { result = std::move(r); });
        CHECK(stages.size() == 1 && stages[0]->snapshots.size() == 1 && stages[0]->snapshots[0].first == 90 && fake.captures.empty());
        const std::vector<std::uint8_t> pixels(3 * 2 * 4, 255);
        stages[0]->snapshots[0].second(gfx::ImageBitmap::FromPixels(3, 2, pixels));
        PumpUntil([&] { return result.has_value(); });
        CHECK(result && result->error == ImageCaptureResult::Error::None && result->rotationDegrees == 0);
        CHECK((result->jpeg == std::vector<std::uint8_t>{ 0xFF, 0xD8, 3, 80 }));
    }
    // A shared SDR effect retains one camera input. Its recorder and still use the same
    // aperture independently, with the still's crop reported in its upright JPEG raster.
    install();
    {
        auto host = GetCameraHost();
        host.selectRecordingCrop = [](auto mime, ui::IntSize desired, ui::IntSize maximum, int rate) {
            CHECK((mime == "video/avc" && desired == ui::IntSize{480,480} && maximum == ui::IntSize{640,480} && rate == 30));
            return CameraHost::RecordingCropEncoder{"crop.encoder", {478,480}};
        };
        host.encodeJpeg = [](const gfx::ImageBitmap& image, int) -> std::vector<std::uint8_t> {
            CHECK(image.Width() == 480 && image.Height() == 640);
            return {0xff,0xd8, 0xff,0xc0, 0,8, 8,2,128,1,224,0, 0xff,0xd9};
        };
        SetCameraHost(std::move(host));
        Camera camera("0", {.imageCapture=ImageCaptureOptions{}, .videoCapture=VideoCaptureOptions{.qualitySelector={{Quality::Sd}, FallbackRule::None}},
            .effects={effect(Preview | VideoCapture | ImageCapture, processor)},
            .viewPort=CameraViewPort{.aspectRatio={1,1}, .targetRotationDegrees=90, .scale=ViewPortScale::FillEnd}});
        CHECK(fake.callbacks.onOpened && (camera.PreviewSize() == ui::IntSize{640,480}));
        if (!fake.callbacks.onOpened) return;
        fake.callbacks.onOpened();
        CHECK((sizes == std::vector<ui::IntSize>{{640,480}} && processor->started.size() == 1 &&
            processor->started.front().size == ui::IntSize{640,480} && !fake.outputs.jpegSize.width));
        CHECK((camera.PreviewCropFlow().Value() == ui::IntRect{160,0,640,480}));
        record(camera);
        CHECK((recorded.compositor && !recorded.processor && recorded.size == ui::IntSize{478,480} &&
            recorded.encoderTransforms[0].sensorCrop == ui::IntRect{161,0,639,480} && recorded.orientationHint == 90 && stages.size() == 1));
        std::optional<ImageCaptureResult> result;
        camera.TakePicture({}, [&](ImageCaptureResult value) { result = std::move(value); });
        CHECK(stages.size() == 1 && stages[0]->snapshots.size() == 1 && stages[0]->snapshots[0].first == 90 && fake.captures.empty());
        if (stages.empty() || stages[0]->snapshots.empty()) return;
        const std::vector<std::uint8_t> pixels(480*640*4, 255);
        stages[0]->snapshots[0].second(gfx::ImageBitmap::FromPixels(480,640,pixels));
        PumpUntil([&] { return result.has_value(); });
        CHECK((result && result->error == ImageCaptureResult::Error::None && result->rotationDegrees == 0 &&
            result->cropRect == ui::IntRect{0,160,480,640}));
        recorded = {};
    }
    // A separate video effect must query its actual camera consumer at the full HD
    // raster. The preview remains an independent embedded output, not a second app input.
    install();
    {
        struct ResetQuery { ~ResetQuery() { media::detail::SetCameraSessionQuery({}); } } reset;
        int queries = 0;
        media::detail::SetCameraSessionQuery([&](auto, std::span<const CameraSessionStream> graph, const auto&) {
            ++queries;
            CHECK((graph.size() == 2 && graph[0].kind == CameraSessionStreamKind::EmbeddedPreview &&
                graph[1].kind == CameraSessionStreamKind::ProcessedVideo && graph[1].size == ui::IntSize{1920,1080}));
            return CameraSessionSupport::Supported;
        });
        auto host = GetCameraHost();
        host.selectRecordingCrop = [](auto, auto desired, auto, int) {
            return CameraHost::RecordingCropEncoder{"crop.encoder", desired};
        };
        SetCameraHost(std::move(host));
        Camera camera("0", {.videoCapture=VideoCaptureOptions{.qualitySelector={{Quality::Fhd}, FallbackRule::None}},
            .effects={effect(VideoCapture, processor)},
            .viewPort=CameraViewPort{.aspectRatio={1,1}, .targetRotationDegrees=90}});
        fake.callbacks.onOpened();
        record(camera);
        CHECK((queries == 1 && stages.size() == 1 && sizes[0] == ui::IntSize{1920,1080} && recorded.processor &&
            !recorded.compositor && recorded.sensorCrop == ui::IntRect{420,0,1500,1080} && recorded.size == ui::IntSize{1080,1080}));
        recorded = {};
    }
    // A processor that gives no surface is an error, told to the effect too.
    install();
    {
        processor->refuse = true;
        std::string told;
        auto refusing = effect(Preview, processor);
        refusing->onError = [&](const std::string& m) { told = m; };
        Camera camera("0", { .effects = { refusing } });
        fake.callbacks.onOpened();
        CHECK(camera.State().error == CameraState::Error::StreamConfig && !told.empty() && processor->stopped.empty());
        processor->refuse = false;
    }
    Camera ultraHdr("0", { .imageCapture = ImageCaptureOptions{ .outputFormat = ImageCaptureFormat::JpegUltraHdr }, .effects = { effect(Preview | ImageCapture, processor) } });
    CHECK(ultraHdr.State().error == CameraState::Error::StreamConfig);
}

TEST(CameraSeparateVideoEffectRecoveryWaitsForOldProcessorEvenAfterFinalize) {
    FakeCamera fake;
    fake.Install();
    auto& clock = kiln::rt::Dispatcher::Main();
    struct ResetTime {
        kiln::rt::Dispatcher& clock;
        bool virtualTime;
        ~ResetTime() { clock.SetVirtualTime(virtualTime); }
    } restore{clock, clock.VirtualTime()};
    clock.SetVirtualTime(true);
    auto advance = [&] { clock.AdvanceTimeBy(std::chrono::milliseconds(500)); clock.RunPending(); };

    struct Effect final : SurfaceProcessor {
        int input = 0, starts = 0, stops = 0;
        ui::PlatformSurface Start(const Stream&) override { CHECK(starts == stops); ++starts; return {&input}; }
        void Stop(const Stream&) override { CHECK(starts == stops + 1); ++stops; }
    };
    auto processor = std::make_shared<Effect>();
    auto effect = std::make_shared<CameraEffect>(CameraEffect{ .targets = CameraEffectTargets::VideoCapture, .surfaceProcessor = processor });
    std::shared_ptr<media::detail::CameraCompositor> camera2Lease, recorderLease;
    RecordingCallbacks callbacks;
    int started = 0, stopped = 0, finalized = 0, view = 0;
    auto host = GetCameraHost();
    host.createCompositor = [](auto, auto) { return std::make_shared<FakeStage>(); };
    host.startRecording = [&](auto, const RecordingConfig& config, RecordingCallbacks complete) {
        CHECK(config.processor && !config.compositor);
        camera2Lease = recorderLease = config.processor;
        callbacks = std::move(complete);
        return std::uint64_t(++started);
    };
    host.stopRecording = [&](auto) { ++stopped; };
    SetCameraHost(std::move(host));
    {
        Camera camera("0", {.videoCapture = VideoCaptureOptions{}, .effects = {effect}});
        camera.SetPreviewSurface({&view}, camera.PreviewSize());
        const auto stale = fake.callbacks;
        stale.onOpened();
        auto clip = camera.StartRecording({.file = "effect-1.mp4"}, false, [&](const VideoRecordEvent& event) {
            if (event.type == VideoRecordEvent::Type::Finalize) { ++finalized; CHECK(event.error == VideoRecordEvent::Error::SourceInactive); }
        });
        CHECK(clip.Active() && started == 1 && processor->starts == 1);
        stale.onDeviceFailure("injected recorder camera failure");
        CHECK(camera.State().type == CameraState::Type::PendingOpen && stopped == 1 && processor->stops == 0);
        CHECK(callbacks.onFinished);
        if (callbacks.onFinished) callbacks.onFinished(VideoRecordEvent::Error::SourceInactive, {}, {});
        recorderLease.reset();
        advance();
        CHECK(!clip.Active() && finalized == 1 && fake.opens == 1 && processor->stops == 0);
        camera2Lease.reset();
        CHECK(processor->stops == 1);
        advance();
        CHECK(fake.opens == 2 && camera.State().type == CameraState::Type::Opening);
        fake.callbacks.onOpened();
        stale.onDeviceFailure("late failure");
        CHECK(camera.State().type == CameraState::Type::Open && fake.outputs.preview.nativeWindow == &view && started == 1);
        auto next = camera.StartRecording({.file = "effect-2.mp4"}, false, {});
        CHECK(next.Active() && processor->starts == 2 && started == 2);
        next.Stop();
        if (callbacks.onFinished) callbacks.onFinished(VideoRecordEvent::Error::None, {}, {});
        CHECK(!next.Active() && stopped == 2);
    }
    camera2Lease.reset();
    recorderLease.reset();
    CHECK(processor->stops == 2 && fake.closes == 2 && finalized == 1);
}

TEST(CameraSharedSdrEffectRecoveryWaitsForBothRetiredOwners) {
    FakeCamera fake;
    fake.Install();
    auto& clock = kiln::rt::Dispatcher::Main();
    struct ResetTime {
        kiln::rt::Dispatcher& clock;
        bool virtualTime;
        ~ResetTime() { clock.SetVirtualTime(virtualTime); }
    } restore{clock, clock.VirtualTime()};
    clock.SetVirtualTime(true);
    auto advance = [&] { clock.AdvanceTimeBy(std::chrono::milliseconds(500)); clock.RunPending(); };

    struct Effect final : SurfaceProcessor {
        int input = 0, starts = 0, stops = 0;
        ui::PlatformSurface Start(const Stream&) override { CHECK(starts == stops); ++starts; return {&input}; }
        void Stop(const Stream&) override { CHECK(starts == stops + 1); ++stops; }
    };
    auto processor = std::make_shared<Effect>();
    auto effect = std::make_shared<CameraEffect>(CameraEffect{ .targets = CameraEffectTargets::Preview | CameraEffectTargets::VideoCapture,
        .surfaceProcessor = processor });
    std::vector<kiln::Function<void()>> failures;
    std::shared_ptr<FakeStage> stage;
    std::shared_ptr<void> retiringCamera;
    std::shared_ptr<media::detail::CameraCompositor> retiringRecorder;
    RecordingCallbacks clipEvents;
    int view = 0, stops = 0;
    auto host = GetCameraHost();
    host.createCompositor = [&](auto sizes, kiln::Function<void()> failed) {
        CHECK(sizes.size() == 1);
        failures.push_back(std::move(failed));
        return stage = std::make_shared<FakeStage>();
    };
    host.close = [&](auto) {
        ++fake.closes;
        retiringCamera = std::exchange(fake.outputs.previewLease, {});
        fake.outputs.streamSharing.reset();
    };
    host.startRecording = [&](auto, const RecordingConfig& config, RecordingCallbacks complete) {
        CHECK(config.compositor && !config.processor);
        retiringRecorder = config.compositor;
        clipEvents = std::move(complete);
        return std::uint64_t(1);
    };
    host.stopRecording = [&](auto) { ++stops; };
    SetCameraHost(std::move(host));
    {
        Camera camera("0", {.videoCapture = VideoCaptureOptions{}, .effects = {effect}});
        camera.SetPreviewSurface({&view}, camera.PreviewSize());
        const auto staleDevice = fake.callbacks;
        staleDevice.onOpened();
        CHECK(fake.outputs.previewLease && processor->starts == 1 && stage->preview.nativeWindow == &view);
        auto clip = camera.StartRecording({.file = "shared-sdr.mp4"}, false, {});
        CHECK(clip.Active());
        staleDevice.onDeviceFailure("injected ordinary camera failure");
        CHECK(camera.State().type == CameraState::Type::PendingOpen && fake.closes == 1 && stops == 1);
        CHECK(!stage->preview.nativeWindow && processor->stops == 0);
        advance();
        CHECK(fake.opens == 1 && retiringCamera && retiringRecorder);
        retiringCamera.reset();
        advance();
        CHECK(fake.opens == 1 && processor->stops == 0);
        if (clipEvents.onFinished) clipEvents.onFinished(VideoRecordEvent::Error::SourceInactive, {}, {});
        retiringRecorder.reset();
        CHECK(processor->stops == 1 && !clip.Active());
        advance();
        CHECK(fake.opens == 2 && camera.State().type == CameraState::Type::Opening);
        staleDevice.onOpened();
        CHECK(processor->starts == 1);
        fake.callbacks.onOpened();
        CHECK(camera.State().type == CameraState::Type::Open && stage->preview.nativeWindow == &view && processor->starts == 2);
        failures.front()();
        CHECK(camera.State().type == CameraState::Type::Open && stops == 1);
    }
    retiringCamera.reset();
    CHECK(processor->stops == 2 && fake.closes == 2);
}

TEST(CameraPreviewEffectsPreserveDedicatedAndQueriedVideoTargets) {
    using enum CameraEffectTargets;
    using Kind = CameraSessionStreamKind;
    struct Reset {
        ~Reset() {
            SetCameraHighSpeedQuery({});
            media::detail::SetHdrVideoQuery({});
            media::detail::SetCameraDynamicRangeQuery({});
            media::detail::SetCameraSessionQuery({});
        }
    } reset;
    struct Processor final : SurfaceProcessor {
        int input = 0;
        unsigned starts = 0, stops = 0;
        ui::PlatformSurface Start(const Stream& s) override {
            CHECK(s.targets == Preview && s.size.width > 0 && s.output.nativeWindow);
            ++starts;
            return {&input};
        }
        void Stop(const Stream&) override { ++stops; }
    };
    FakeCamera fake;
    fake.info.targetFrameRateRanges = {{30,30}};
    fake.Install();
    auto host = GetCameraHost();
    const HighSpeedVideoProfile fast{Quality::Fhd, {1920,1080}, {120,120}, 120, 12'000'000};
    constexpr DynamicRange hlg{DynamicRangeEncoding::Hlg, 10}, sdr{DynamicRangeEncoding::Sdr, 8};
    const HdrVideoProfile hdr{Quality::Fhd, {1920,1080}, hlg, "hevc", "video/hevc", 2, 30, 8'000'000, 1, 40'000'000};
    SetCameraHighSpeedQuery([&](auto) { return std::vector{fast}; });
    media::detail::SetCameraDynamicRangeQuery([&](auto) { return CameraDynamicRangeCapabilities{{{sdr,1,3}, {hlg,2,3}}, 2}; });
    media::detail::SetHdrVideoQuery([&](auto, int, HdrVideoProfileSource) { return std::vector{hdr}; });
    int fastOpened = 0, hdrOpened = 0, queries = 0;
    host.openHighSpeed = [&](const auto&, const auto& profile, bool withPreview, auto callbacks) {
        CHECK(profile == fast && withPreview);
        ++fastOpened;
        fake.callbacks = std::move(callbacks);
        return std::uint64_t(8);
    };
    host.openHdrVideo = [&](const auto&, const auto& selection, bool withPreview, auto callbacks) {
        CHECK(selection.encoder == hdr && withPreview);
        ++hdrOpened;
        fake.callbacks = std::move(callbacks);
        return std::uint64_t(9);
    };
    std::shared_ptr<FakeStage> stage;
    host.createCompositor = [&](auto sizes, auto) {
        CHECK(sizes.size() == 1);
        stage = std::make_shared<FakeStage>();
        return stage;
    };
    RecordingConfig recorded;
    host.startRecording = [&](auto, const RecordingConfig& config, auto) { recorded = config; return std::uint64_t(10); };
    host.stopRecording = [](auto) {};
    SetCameraHost(std::move(host));
    media::detail::SetCameraSessionQuery([&](auto, std::span<const CameraSessionStream> streams, const CameraSessionParameters& params) {
        ++queries;
        CHECK((streams.size() == 2 && streams[0].kind == Kind::ProcessedPreview && streams[1].kind == Kind::Encoder));
        CHECK((params.targetFps == std::pair{30,30}));
        return CameraSessionSupport::Supported;
    });
    auto processor = std::make_shared<Processor>();
    const auto preview = std::make_shared<CameraEffect>(CameraEffect{ .targets = Preview, .surfaceProcessor = processor, .inputIsSurfaceTexture = true });
    CameraOptions options{ .videoCapture = VideoCaptureOptions{}, .effects = {preview} };
    int view = 0;
    auto verify = [&](bool expectsHdr, bool expectsHighSpeed) {
        Camera camera("0", options);
        CHECK(camera.State().type == CameraState::Type::Opening);
        camera.PreviewBinding(CameraPreviewStream::Primary).update({&view}, camera.PreviewSize(), true);
        fake.callbacks.onOpened();
        CHECK(camera.State().type == CameraState::Type::Open && stage && stage->preview.nativeWindow == &view);
        CHECK(fake.outputs.preview.nativeWindow == &processor->input);
        auto record = camera.StartRecording({ .file = "preview-effect.mp4" }, false, {});
        CHECK(record.Active() && !recorded.processor && !recorded.compositor && recorded.hdrEncoder.has_value() == expectsHdr);
        CHECK(recorded.frameRate == (expectsHighSpeed ? 120 : 30));
    };
    options.highSpeed = HighSpeedVideoOptions{};
    verify(false, true);
    options.highSpeed->withPreview = false;
    { const Camera denied("0", options); CHECK(denied.State().error == CameraState::Error::StreamConfig && fastOpened == 1); }
    options.highSpeed.reset();
    options.hdrVideo = HdrVideoOptions{.withSdrPreview = true};
    verify(true, false);
    options.hdrVideo.reset();
    options.featureGroup = OrdinaryCameraFeatureGroup{ .required = {std::pair{30,30}} };
    verify(false, false);
    preview->inputIsSurfaceTexture = false;
    { const Camera denied("0", options); CHECK(denied.State().error == CameraState::Error::StreamConfig); }
    preview->inputIsSurfaceTexture = true;
    options.featureGroup->required.push_back(CameraGroupDynamicRange::Hlg10);
    { const Camera denied("0", options); CHECK(denied.State().error == CameraState::Error::StreamConfig); }
    CHECK(fastOpened == 1 && hdrOpened == 1 && queries == 1 && processor->starts == 3 && processor->stops == 3);
}

TEST(CameraFeatureGroupQueriesItsActualVideoEffectTopology) {
    using enum CameraEffectTargets;
    using Kind = CameraSessionStreamKind;
    struct Reset { ~Reset() { media::detail::SetCameraSessionQuery({}); } } reset;
    struct Processor : SurfaceProcessor {
        int window = 0;
        ui::PlatformSurface Start(const Stream& s) override { CHECK(s.output.nativeWindow); return {&window}; }
        void Stop(const Stream&) override {}
    };
    FakeCamera fake;
    fake.info.previewSizes.push_back({1280,720});
    fake.info.targetFrameRateRanges = {{30,30}};
    fake.Install();
    auto host = GetCameraHost();
    host.createCompositor = [](auto, auto) { return std::make_shared<FakeStage>(); };
    RecordingConfig recorded;
    host.startRecording = [&](auto, const RecordingConfig& config, auto) { recorded = config; return std::uint64_t(1); };
    host.stopRecording = [](auto) {};
    SetCameraHost(std::move(host));
    const auto effect = std::make_shared<CameraEffect>(CameraEffect{
        .targets = VideoCapture, .surfaceProcessor = std::make_shared<Processor>(), .inputIsSurfaceTexture = true});
    CameraOptions options{ .videoCapture = VideoCaptureOptions{}, .effects = {effect},
        .featureGroup = OrdinaryCameraFeatureGroup{.required = {Quality::Hd, std::pair{30,30}}} };
    int queries = 0;
    media::detail::SetCameraSessionQuery([&](auto, std::span<const CameraSessionStream> targets, const CameraSessionParameters& params) {
        ++queries;
        const bool shared = effect->Has(Preview);
        const bool only = options.featureGroup->videoOnly;
        CHECK(targets.size() == ((only || shared) ? 1u : 2u));
        if (!only && !shared) CHECK(targets.front().kind == Kind::EmbeddedPreview);
        CHECK((targets.back().kind == Kind::ProcessedVideo && targets.back().size == ui::IntSize{1280,720}));
        CHECK((params.targetFps == std::pair{30,30}));
        return CameraSessionSupport::Supported;
    });
    int window = 0;
    for (int scenario = 0; scenario < 3; ++scenario) {
        if (scenario == 1) options.featureGroup->videoOnly = true;
        if (scenario == 2) { effect->targets = Preview | VideoCapture; options.featureGroup->videoOnly = false; }
        Camera camera("0", options);
        if (!options.featureGroup->videoOnly)
            camera.PreviewBinding(CameraPreviewStream::Primary).update({&window}, camera.PreviewSize(), true);
        fake.callbacks.onOpened();
        CHECK(camera.State().type == CameraState::Type::Open);
        auto recording = camera.StartRecording(FileOutputOptions{.file = "group-effect.mp4"}, false, {});
        CHECK((recording.Active() && recorded.size == ui::IntSize{1280,720}));
        CHECK(bool(recorded.compositor) == (scenario == 2) && bool(recorded.processor) == (scenario != 2));
        if (scenario == 2) CHECK(camera.PreviewSize() == recorded.size && fake.outputs.previewSize == recorded.size);
    }
    CHECK(queries == 3);
}

TEST(OverlayEffectDrawsOverFrames) {
    struct Frames final : media::detail::OverlayStream {
        int window = 0, closes = 0;
        bool asks = false;
        struct Answered { int ask; bool draw; std::optional<gfx::ImageBitmap> overlay; };
        std::vector<Answered> answers;
        std::vector<std::pair<std::int64_t, int>> draws;
        media::detail::OverlayFrameCallback onFrame;
        ui::PlatformSurface Input() const override { return { const_cast<int*>(&window) }; }
        void SetAsks(bool a) override { asks = a; }
        void Answer(int ask, bool draw, const std::optional<gfx::ImageBitmap>& overlay) override { answers.push_back({ ask, draw, overlay }); }
        void DrawFrame(std::int64_t timestamp, int call) override { draws.emplace_back(timestamp, call); }
        void Close() override { ++closes; }
    };
    using Result = OverlayEffect::DrawResult;
    auto frames = std::make_shared<Frames>();
    int depth = -1;
    media::detail::SetOverlayStreamFactory([&](const SurfaceProcessor::Stream&, int queueDepth, media::detail::OverlayFrameCallback onFrame) {
        depth = queueDepth;
        frames->onFrame = std::move(onFrame);
        return frames;
    });
    ui::Owner owner;
    owner.SetOffscreenRenderer([](int w, int h, const auto&) { return std::vector<std::uint8_t>(std::size_t(w * h * 4), 9); });
    int output = 0;
    const SurfaceProcessor::Stream stream{ .size = { 4, 2 }, .output = { &output }, .sensorOrientation = 270, .frontFacing = true };
    std::vector<Result> results;
    const auto record = [&](Result r) { results.push_back(r); };
    {
        OverlayEffect effect(CameraEffectTargets::Preview, 3, owner);
        CHECK(effect.QueueDepth() == 3 && effect.Effect()->Has(CameraEffectTargets::Preview));
        effect.DrawFrame(1, record);
        CHECK((results == std::vector{ Result::InvalidSurface }));
        results.clear();
        const auto processor = effect.Effect()->surfaceProcessor;
        CHECK(processor->Start(stream).nativeWindow == &frames->window && depth == 3 && !frames->asks);

        bool draw = true, overlay = true;
        effect.SetOnDraw([&](OverlayFrame& f) {
            CHECK(f.Size() == (ui::IntSize{ 4, 2 }) && f.TimestampNanos() == 50 && f.FrontFacing() && f.RotationDegrees() == 270);
            if (overlay) f.DrawOverlay([](ui::DrawScope&) {});
            return draw;
        });
        CHECK(frames->asks);
        effect.DrawFrame(50, record);
        CHECK(frames->draws.size() == 1 && frames->draws[0].first == 50 && results.empty());
        frames->onFrame(50, 1, frames->draws[0].second);
        CHECK(frames->answers.size() == 1 && frames->answers[0].draw && frames->answers[0].overlay && frames->answers[0].overlay->Width() == 4);
        overlay = draw = false;
        effect.DrawFrame(50, record);
        frames->onFrame(50, 2, frames->draws[1].second);
        CHECK(!frames->answers[1].draw && !frames->answers[1].overlay);
        effect.DrawFrame(7, record);
        frames->onFrame(7, 0, frames->draws[2].second);   // no such frame
        CHECK(frames->answers.size() == 2);
        CHECK((results == std::vector{ Result::Success, Result::CancelledByCaller, Result::FrameNotFound }));
        frames->onFrame(50, 3, 0);   // pushed out of the queue, asked for by nobody
        CHECK(frames->answers.size() == 3 && results.size() == 3);
        effect.ClearOnDraw();
        CHECK(!frames->asks);
        results.clear();
        effect.DrawFrame(60, record);   // unanswered when the stream ends
    }
    CHECK(frames->closes == 1 && (results == std::vector{ Result::InvalidSurface }));
    media::detail::SetOverlayStreamFactory({});
}

TEST(CameraImageProcessorsKeepTheExifData) {
    struct Processor final : ImageProcessor {
        int rotation = -1;
        bool fail = false;
        gfx::ImageBitmap Process(const gfx::ImageBitmap& image, int degrees) override {
            rotation = degrees;
            if (fail) throw std::runtime_error("no");
            return image;
        }
    };
    auto processor = std::make_shared<Processor>();
    std::vector<std::uint8_t> decoded;
    gfx::SetImageDecoder([&](std::span<const std::uint8_t> b) -> std::optional<gfx::DecodedImage> {
        decoded.assign(b.begin(), b.end());
        return gfx::DecodedImage{ 1, 1, { 1, 2, 3, 255 }, true };
    });
    const std::vector<std::uint8_t> exif{ 0xFF, 0xE1, 0, 10, 'E', 'x', 'i', 'f', 0, 0, 7, 8 }, jfif{ 0xFF, 0xE0, 0, 4, 1, 2 };
    std::vector<std::uint8_t> jpeg{ 0xFF, 0xD8 };
    for (const auto* part : { &jfif, &exif }) jpeg.insert(jpeg.end(), part->begin(), part->end());
    for (const std::uint8_t b : { 0xFF, 0xDB, 0, 2, 9 }) jpeg.push_back(b);
    FakeCamera fake;
    fake.Install();
    CameraHost host = GetCameraHost();
    host.encodeJpeg = [](const gfx::ImageBitmap&, int quality) { return std::vector<std::uint8_t>{ 0xFF, 0xD8, std::uint8_t(quality) }; };
    SetCameraHost(std::move(host));
    std::string told;
    {
        const auto effect = std::make_shared<CameraEffect>(CameraEffect{ .targets = CameraEffectTargets::ImageCapture, .imageProcessor = processor,
                                                                       .onError = [&](const std::string& m) { told = m; } });
        Camera camera("0", { .imageCapture = ImageCaptureOptions{}, .effects = { effect } });
        fake.callbacks.onOpened();
        auto shoot = [&] {
            std::optional<ImageCaptureResult> result;
            camera.TakePicture({}, [&](ImageCaptureResult r) { result = std::move(r); });
            auto done = std::move(fake.captures.back().done);
            fake.captures.clear();
            done(jpeg, {});
            PumpUntil([&] { return result.has_value(); });
            return result.value_or(ImageCaptureResult{});
        };
        const auto r = shoot();
        std::vector<std::uint8_t> expected{ 0xFF, 0xD8 };
        expected.insert(expected.end(), exif.begin(), exif.end());
        expected.push_back(95);
        CHECK(r.jpeg == expected && r.rotationDegrees == 90 && processor->rotation == 90);
        CHECK(std::ranges::search(decoded, exif).empty() && decoded.size() == jpeg.size() - exif.size());
        processor->fail = true;
        CHECK(shoot().error == ImageCaptureResult::Error::CaptureFailed && told == "no");
    }
    gfx::SetImageDecoder({});
}

TEST(CameraTakesUltraHighResolutionPictures) {
    // ImageCapture.setUltraHighResolutionSensorEnabled; CaptureConfigAdapterTest's scaling.
    FakeCamera fake;
    const ImageCaptureOptions ultra{ .ultraHighResolutionSensorEnabled = true };
    {
        Camera unsupported("0", { .imageCapture = ultra });
        CHECK(unsupported.State().error == CameraState::Error::StreamConfig && fake.opens == 0);
    }
    fake.info.activeArray = { 0, 0, 4000, 3000 };
    fake.info.zoomRatioControl = false;
    fake.info.maxZoomRatio = 4;
    fake.info.maximumResolutionJpegSizes = { { 4000, 2250 }, { 16000, 12000 }, { 8000, 6000 } };
    fake.info.maximumResolutionActiveArray = { 0, 0, 16000, 12000 };
    fake.Install();
    CHECK(fake.info.UltraHighResolutionSensorSupported());
    for (const CameraOptions& refused : { CameraOptions{ .imageCapture = ultra, .videoCapture = VideoCaptureOptions{} },
                                          CameraOptions{ .imageCapture = ultra, .previewStabilizationEnabled = true },
                                          CameraOptions{ .imageCapture = ImageCaptureOptions{ .outputFormat = ImageCaptureFormat::Raw, .ultraHighResolutionSensorEnabled = true } } }) {
        Camera camera("0", refused);
        CHECK(camera.State().error == CameraState::Error::StreamConfig && fake.opens == 0);
    }
    {
        Camera camera("0", { .imageCapture = ultra });
        fake.callbacks.onOpened();
        CHECK(fake.outputs.jpegSize == (ui::IntSize{ 16000, 12000 }));
        camera.SetZoomRatio(2);
        CHECK(!fake.request.maximumResolution && fake.request.cropRegion == (ui::IntRect{ 1000, 750, 3000, 2250 }));   // the preview's
        camera.TakePicture({}, {});
        CHECK(fake.captures.size() == 1);
        if (fake.captures.size() != 1) return;
        const CameraRequest& still = fake.captures[0].request;
        CHECK(still.maximumResolution && still.cropRegion == (ui::IntRect{ 4000, 3000, 12000, 9000 }));
        fake.captures.clear();
    }
    Camera ordinary("0", { .imageCapture = ImageCaptureOptions{} });
    fake.callbacks.onOpened();
    ordinary.TakePicture({}, {});
    CHECK(fake.captures.size() == 1 && !fake.captures[0].request.maximumResolution && fake.outputs.jpegSize.width < 16000);
}

TEST(CameraTakesPicturesAsCameraX) {
    auto& d = rt::Dispatcher::Main();
    const bool wasVirtual = d.VirtualTime();
    d.SetVirtualTime(true);
    FakeCamera fake;
    fake.Install();
    {
        // Without ImageCapture bound: an invalid camera.
        Camera preview("0");
        fake.callbacks.onOpened();
        ImageCaptureResult r;
        preview.TakePicture({}, [&](ImageCaptureResult x) { r = std::move(x); });
        CHECK(r.error == ImageCaptureResult::Error::InvalidCamera);
    }
    {
        Camera camera("0", { .imageCapture = ImageCaptureOptions{} });
        fake.callbacks.onOpened();
        // Minimizing latency, flash off: captured at once, quality 95, upright for the display.
        std::vector<ImageCaptureResult> results;
        camera.TakePicture({}, [&](ImageCaptureResult x) { results.push_back(std::move(x)); }, 90);
        CHECK(fake.captures.size() == 1 && fake.triggers.empty() && fake.captures[0].quality == 95 && fake.captures[0].orientation == 0);
        // Pictures go one at a time.
        const std::string file = "/tmp/kiln-camera-test.jpg";
        camera.TakePicture({ .file = file }, [&](ImageCaptureResult x) { results.push_back(std::move(x)); });
        CHECK(fake.captures.size() == 1);
        auto first = std::move(fake.captures.front());
        fake.captures.pop_front();
        first.done({ 0xFF, 0xD8, 0xFF }, {});
        CHECK(results.size() == 1 && results[0].error == ImageCaptureResult::Error::None && results[0].jpeg.size() == 3);
        CHECK(fake.captures.size() == 1 && fake.captures[0].orientation == 90);
        auto second = std::move(fake.captures.front());
        fake.captures.pop_front();
        second.done({ 1, 2, 3, 4 }, {});
        CHECK(results.size() == 2 && results[1].savedUri == file);
        std::ifstream in(file, std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(in)), {});
        CHECK(bytes.size() == 4);
        std::remove(file.c_str());
        // A failed capture; an unwritable file.
        camera.TakePicture({}, [&](ImageCaptureResult x) { results.push_back(std::move(x)); });
        std::exchange(fake.captures.front().done, {})({}, "boom");
        fake.captures.pop_front();
        CHECK(results.back().error == ImageCaptureResult::Error::CaptureFailed && results.back().message == "boom");
        camera.TakePicture({ .file = "/nonexistent-dir/x.jpg" }, [&](ImageCaptureResult x) { results.push_back(std::move(x)); });
        std::exchange(fake.captures.front().done, {})({ 1 }, {});
        fake.captures.pop_front();
        CHECK(results.back().error == ImageCaptureResult::Error::FileIo);

        // Flash auto with AE asking for it: AE precapture, wait for AE, capture, cancel precapture.
        camera.SetFlashMode(FlashMode::Auto);
        fake.Frame(kAfStatePassiveFocused, kAeStateFlashRequired);
        camera.TakePicture({}, [&](ImageCaptureResult x) { results.push_back(std::move(x)); });
        CHECK(fake.triggers.back() == CameraTrigger::AePrecaptureStart && fake.captures.empty());
        fake.Frame(kAfStatePassiveFocused, kAeStatePrecapture);
        CHECK(fake.captures.empty());
        fake.Frame(kAfStatePassiveFocused, kAeStateConverged);
        CHECK(fake.captures.size() == 1 && fake.captures[0].request.aeMode == 2);
        std::exchange(fake.captures.front().done, {})({ 9 }, {});
        fake.captures.pop_front();
        CHECK(fake.triggers.back() == CameraTrigger::AePrecaptureCancel);
        // AE never settles: captured after the 5 s flash limit anyway.
        camera.SetFlashMode(FlashMode::On);
        camera.TakePicture({}, [&](ImageCaptureResult x) { results.push_back(std::move(x)); });
        fake.Frame(kAfStatePassiveFocused, kAeStatePrecapture);
        CHECK(fake.captures.empty());
        d.AdvanceTimeBy(std::chrono::milliseconds(5000));
        d.RunPending();
        CHECK(fake.captures.size() == 1);
        // The camera closes with a picture pending: it fails as closed.
        fake.callbacks.onError(CameraState::Error::CameraFatal, "gone");
        CHECK(results.back().error == ImageCaptureResult::Error::CameraClosed);
    }
    {
        // Maximizing quality: AF triggered and AWB awaited too; quality 100.
        fake.captures.clear();
        Camera camera("0", { .imageCapture = ImageCaptureOptions{ .captureMode = CaptureMode::MaximizeQuality } });
        fake.callbacks.onOpened();
        fake.triggers.clear();
        camera.TakePicture({}, [](ImageCaptureResult) {});
        CHECK((fake.triggers == std::vector<CameraTrigger>{ CameraTrigger::AePrecaptureStart, CameraTrigger::AfStart }));
        fake.Frame(kAfStateFocusedLocked, kAeStateConverged, kAwbStateSearching);
        CHECK(fake.captures.empty());
        fake.Frame(kAfStateFocusedLocked, kAeStateConverged, kAwbStateConverged);
        CHECK(fake.captures.size() == 1 && fake.captures[0].quality == 100);
        std::exchange(fake.captures.front().done, {})({ 1 }, {});
        fake.captures.pop_front();
        CHECK((std::vector<CameraTrigger>(fake.triggers.end() - 2, fake.triggers.end()) ==
               std::vector<CameraTrigger>{ CameraTrigger::AePrecaptureCancel, CameraTrigger::AfCancel }));
    }
    d.RunPending();
    d.SetVirtualTime(wasVirtual);
}

TEST(CameraOrdinaryStillEventsAreScopedToTheActiveShot) {
    FakeCamera fake;
    fake.Install();
    std::deque<CameraHost::StillCallbacks> pending;
    auto host = GetCameraHost();
    host.captureWithEvents = [&](std::uint64_t, const CameraRequest&, int, int, CameraHost::StillCallbacks shot) {
        pending.push_back(std::move(shot));
    };
    SetCameraHost(std::move(host));
    Camera camera("0", { .imageCapture = ImageCaptureOptions{} });
    fake.callbacks.onOpened();
    std::vector<int> events;
    auto take = [&](int id) {
        camera.TakePictureWithCallbacks({}, {
            .onCaptureStarted = [&, id] { events.push_back(id); },
            .onCaptureProcessProgressed = [&](int) { events.push_back(99); },
            .onFinished = [&, id](ImageCaptureResult result) {
                if (result.error == ImageCaptureResult::Error::CameraClosed) events.push_back(-id);
                else if (result.error == ImageCaptureResult::Error::None) events.push_back(result.jpeg.at(0));
            },
        });
    };
    take(1);
    take(2);
    CHECK(events.empty() && pending.size() == 1 && fake.captures.empty());
    auto first = std::move(pending.front());
    pending.pop_front();
    CHECK(!first.onProgress && !first.onPostview);
    first.onStarted();
    first.onStarted();
    CHECK((events == std::vector<int>{ 1 }));
    first.onJpeg({ 11 }, {});
    CHECK(pending.size() == 1);
    first.onStarted();
    first.onJpeg({}, "obsolete failure");
    CHECK((events == std::vector<int>{ 1, 11 }));
    auto second = std::move(pending.front());
    pending.pop_front();
    second.onStarted();
    CHECK((events == std::vector<int>{ 1, 11, 2 }));
    fake.callbacks.onError(CameraState::Error::CameraFatal, "gone");
    second.onStarted();
    second.onJpeg({ 22 }, {});
    CHECK((events == std::vector<int>{ 1, 11, 2, -2 }));
}

TEST(CameraStillFlashMetadataOnlyBelongsToTheMatchedShot) {
    using enum FlashState;
    using media::detail::Camera2FlashState;
    CHECK(Camera2FlashState(-1) == Unknown && Camera2FlashState(9) == Unknown);
    CHECK(Camera2FlashState(0) == Unavailable && Camera2FlashState(1) == Unavailable);
    CHECK(Camera2FlashState(2) == NotFired);
    CHECK(Camera2FlashState(3) == Fired && Camera2FlashState(4) == Fired);
    FakeCamera fake;
    fake.Install();
    std::vector<CameraHost::StillCallbacks> pending;
    auto host = GetCameraHost();
    host.captureWithEvents = [&](std::uint64_t, const CameraRequest&, int, int, CameraHost::StillCallbacks shot) {
        pending.push_back(std::move(shot));
    };
    SetCameraHost(std::move(host));
    Camera camera("0", { .imageCapture = ImageCaptureOptions{} });
    fake.callbacks.onOpened();
    std::vector<FlashState> states;
    auto take = [&] { camera.TakePicture({}, [&](ImageCaptureResult result) { states.push_back(result.flashState); }); };
    take(); take(); take();
    auto first = std::move(pending.at(0));
    first.onFlashState(Fired);
    first.onJpeg({11}, {});
    CHECK((states == std::vector{Fired}));
    auto second = std::move(pending.at(1));
    first.onFlashState(Unavailable); // Retired capture cannot update its successor.
    second.onJpeg({22}, {});
    CHECK((states == std::vector{Fired, Unknown}));
    auto third = std::move(pending.at(2));
    third.onFlashState(NotFired);
    third.onJpeg({}, "capture failed");
    CHECK((states == std::vector{Fired, Unknown, Unknown}));
}

TEST(CameraAnalysisFlashResultsNeverBorrowMetadataFromAnotherImage) {
    using enum FlashState;
    media::detail::AnalysisFlashResults results(3);
    results.Put(20, Fired);
    results.Put(30, Unknown); // An actual result with absent FLASH_STATE.
    results.Put(50, NotFired);
    results.Put(10, Unavailable); // Too old for the bounded buffer.
    CHECK(!results.Contains(10) && results.Contains(20) && results.Contains(30));
    CHECK(results.Take(15) == Unknown);
    CHECK(results.Take(20) == Fired);
    results.Put(20, Fired); // Too late, no frame can use this result again.
    CHECK(!results.Contains(20) && results.Take(30) == Unknown);
    CHECK(results.Take(40) == Unknown && results.Contains(50));
    CHECK(results.Take(50) == NotFired && !results.Contains(50));
}

TEST(CameraOrdinaryStillMatchesImageToExposureTimestamp) {
    media::detail::StillImageMatch match;
    match.AddImage(200, { 2 });
    match.AddImage(100, { 1 }); // late image from the previous request
    CHECK(!match.Take());
    match.SetResult(200);
    CHECK(match.Take() == media::detail::StillImageMatch::Bytes{ 2 });
    CHECK(!match.Take());

    media::detail::StillImageMatch next;
    next.AddImage(200, { 2 });
    next.SetResult(300);
    CHECK(!next.Take());
    next.AddImage(200, { 2 });
    CHECK(!next.Take());
    next.AddImage(300, {}); // matching buffer, but no readable JPEG
    CHECK(next.Take() == media::detail::StillImageMatch::Bytes{});
    media::detail::StillImageMatch physical;
    physical.AddImage(300, { 3 }); // Valid logical timestamp for this physical output.
    physical.SetResult(301, 300);
    CHECK(physical.Take() == media::detail::StillImageMatch::Bytes{ 3 });
    physical.SetResult(401, 400);
    physical.AddImage(402, { 9 });
    CHECK(!physical.Take());
    physical.AddImage(401, { 4 });
    CHECK(physical.Take() == media::detail::StillImageMatch::Bytes{ 4 });
}

TEST(CameraImageAnalysisAsCameraX) {
    // libyuv's full-swing BT.601: grey stays grey; pure chroma as JPEG's matrix gives it.
    std::uint8_t y[4] = { 128, 128, 255, 0 }, u[1] = { 128 }, v[1] = { 255 };
    ImageFrame f;
    f.width = 2;
    f.height = 2;
    f.planeCount = 3;
    f.planes[0] = { y, 4, 2, 1 };
    f.planes[1] = { u, 1, 1, 1 };
    f.planes[2] = { v, 1, 1, 1 };
    auto rgba = YuvToRgba(f);
    CHECK(rgba.size() == 16);
    // Y 128, V +127: R = 128 + 1.402 * 127 -> 255 (clamped), G = 128 - 0.714136 * 127 = 37, B = 128.
    CHECK(rgba[0] == 255 && rgba[1] == 37 && rgba[2] == 128 && rgba[3] == 255);
    v[0] = 128;
    rgba = YuvToRgba(f);
    CHECK(rgba[0] == 128 && rgba[1] == 128 && rgba[2] == 128 && rgba[8] == 255 && rgba[12] == 0);
    // Analysis size: 4:3, the smallest covering 640x480.
    CHECK((ChooseAnalysisSize({ { 1920, 1080 }, { 1280, 960 }, { 800, 600 }, { 320, 240 } }, { 640, 480 }) == ui::IntSize{ 800, 600 }));
    CHECK((ChooseAnalysisSize({ { 320, 240 }, { 160, 120 } }, { 640, 480 }) == ui::IntSize{ 320, 240 }));

    FakeCamera fake;
    fake.info.yuvSizes = { { 1280, 960 }, { 640, 480 } };
    fake.Install();
    Camera camera("0", { .imageAnalysis = ImageAnalysisOptions{ .format = AnalysisFormat::Rgba8888 } });
    fake.callbacks.onOpened();
    CHECK((fake.outputs.analysisSize == ui::IntSize{ 640, 480 }) && fake.outputs.jpegSize.width == 0);
    int frames = 0;
    ImageFrame seen;
    std::vector<std::uint8_t> copy;
    camera.SetAnalyzer([&](const ImageFrame& frame) {
        ++frames;
        seen = frame;
        copy.assign(frame.planes[0].data, frame.planes[0].data + frame.planes[0].size);
    });
    camera.SetTargetRotation(90);
    fake.callbacks.onAnalysisFrame(f);
    CHECK(frames == 1 && seen.format == AnalysisFormat::Rgba8888 && seen.planeCount == 1 && seen.planes[0].rowStride == 8);
    CHECK(seen.rotationDegrees == 0 && copy.size() == 16 && copy[0] == 128);   // sensor 90, display 90
    camera.SetAnalyzer({});
    fake.callbacks.onAnalysisFrame(f);
    CHECK(frames == 1);
}

TEST(CameraExtensionsUseOnlyDeclaredCapabilities) {
    struct Reset { ~Reset() { SetCameraExtensionQuery({}); } } reset;
    CHECK(IsExtensionAvailable("0", ExtensionMode::None));
    CHECK(!ExtensionCapabilities("0", ExtensionMode::Hdr)); // no platform query on host
    const CameraExtensionCapabilities supported{ .previewSizes = { { 1280, 720 } }, .jpegSizes = { { 4000, 3000 } },
                                                 .strengthAvailable = true };
    const auto vendor = static_cast<ExtensionMode>(1200);
    int queries = 0;
    SetCameraExtensionQuery([&](std::string_view id, ExtensionMode mode) -> std::optional<CameraExtensionCapabilities> {
        ++queries;
        CHECK(!id.empty() && mode != ExtensionMode::None);
        if (id == "0" && (mode == ExtensionMode::Hdr || mode == vendor)) return supported;
        return std::nullopt;
    });
    CHECK(IsExtensionAvailable("0", ExtensionMode::None));
    CHECK(!ExtensionCapabilities("0", ExtensionMode::None));
    CHECK(!IsExtensionAvailable({}, ExtensionMode::Night));
    CHECK(queries == 0);
    CHECK(IsExtensionAvailable("0", ExtensionMode::Hdr));
    CHECK(!IsExtensionAvailable("1", ExtensionMode::Hdr));
    CHECK(ExtensionCapabilities("0", vendor) == supported);
    CHECK(!ExtensionCapabilities("0", ExtensionMode::Night));
    CHECK(queries == 4);
}

TEST(CameraExtensionStaticLatencyUsesTheLargestJpegSize) {
    struct Reset { ~Reset() { SetCameraExtensionQuery({}); SetCameraExtensionLatencyQuery({}); } } reset;
    int discovery = 0, estimates = 0;
    std::vector<ui::IntSize> sizes{ { 1920, 1080 }, { 4000, 3000 }, { 6000, 2000 }, { 1440, 1280 } };
    ui::IntSize queried;
    std::optional<CaptureLatencyRange> response{ CaptureLatencyRange{ 0, 5'000'000'000 } };
    SetCameraExtensionQuery([&](std::string_view, ExtensionMode mode) -> std::optional<CameraExtensionCapabilities> {
        ++discovery;
        return mode == ExtensionMode::Hdr ? std::optional(CameraExtensionCapabilities{ .jpegSizes = sizes }) : std::nullopt;
    });
    SetCameraExtensionLatencyQuery([&](std::string_view id, ExtensionMode mode, ui::IntSize size) {
        CHECK(id == "back" && mode == ExtensionMode::Hdr);
        queried = size;
        ++estimates;
        return response;
    });
    CHECK(!EstimatedCaptureLatencyRange("back", ExtensionMode::None) && discovery == 0);
    CHECK(!EstimatedCaptureLatencyRange("back", ExtensionMode::Night) && discovery == 1 && estimates == 0);
    CHECK(IsExtensionAvailable("back", ExtensionMode::Hdr) && estimates == 0);
    CHECK(EstimatedCaptureLatencyRange("back", ExtensionMode::Hdr) == response);
    CHECK((queried == ui::IntSize{ 4000, 3000 })); // First maximum-area size wins ties.
    sizes.clear();
    CHECK(EstimatedCaptureLatencyRange("back", ExtensionMode::Hdr) == response && queried == ui::IntSize{});
    response = CaptureLatencyRange{ 10, 9 };
    CHECK(!EstimatedCaptureLatencyRange("back", ExtensionMode::Hdr));
    response.reset();
    CHECK(!EstimatedCaptureLatencyRange("back", ExtensionMode::Hdr) && estimates == 4);
}

TEST(CameraExtensionSessionUsesOnlyItsDeclaredOutputs) {
    struct Reset { ~Reset() { SetCameraHost({}); SetCameraExtensionQuery({}); } } reset;
    SetCameraExtensionQuery([](std::string_view id, ExtensionMode mode) -> std::optional<CameraExtensionCapabilities> {
        if (id != "back" || mode != ExtensionMode::Hdr) return std::nullopt;
        return CameraExtensionCapabilities{ .previewSizes = { { 1280, 960 } }, .jpegSizes = { { 2560, 1920 } },
                                            .strengthAvailable = true, .currentModeAvailable = true };
    });
    CameraHost::Callbacks callbacks;
    CameraOutputs selected;
    int regular = 0, extended = 0, closed = 0, shots = 0, triggers = 0, requestedStrength = -1, estimates = 0;
    ImageCaptureLatencyEstimate latency{ 12, 61 };
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{ { .id = "back", .sensorOrientation = 90, .previewSizes = { { 640, 480 } },
            .jpegSizes = { { 4000, 3000 } }, .hasFlashUnit = true, .maxZoomRatio = 4 } }; },
        .open = [&](const std::string&, CameraHost::Callbacks) { ++regular; return std::uint64_t(1); },
        .configure = [&](std::uint64_t id, const CameraOutputs& o, const CameraRequest&) { CHECK(id == 2); selected = o; return true; },
        .trigger = [&](std::uint64_t, const CameraRequest&, CameraTrigger) { ++triggers; },
        .capture = [&](std::uint64_t id, const CameraRequest&, int quality, int rotation, auto done) {
            CHECK(id == 2 && quality == 100 && rotation == 90);
            ++shots;
            done({ 0xFF, 0xD8 }, {});
        },
        .close = [&](std::uint64_t id) { CHECK(id == 2); ++closed; },
        .openExtension = [&](const std::string& id, ExtensionMode mode, CameraHost::Callbacks c) {
            CHECK(id == "back" && mode == ExtensionMode::Hdr);
            callbacks = std::move(c);
            ++extended;
            return std::uint64_t(2);
        },
        .setExtensionStrength = [&](std::uint64_t id, int strength) { CHECK(id == 2); requestedStrength = strength; return true; },
        .realtimeCaptureLatency = [&](std::uint64_t id) { CHECK(id == 2); ++estimates; return latency; },
    });
    {
        Camera night("back", { .extensionMode = ExtensionMode::Night });
        Camera analysis("back", { .imageAnalysis = ImageAnalysisOptions{}, .extensionMode = ExtensionMode::Hdr });
        Camera video("back", { .videoCapture = VideoCaptureOptions{}, .extensionMode = ExtensionMode::Hdr });
        for (const Camera* unsupported : { &night, &analysis, &video })
            CHECK(unsupported->State().type == CameraState::Type::Closed && unsupported->State().error == CameraState::Error::StreamConfig);
        CHECK(regular == 0 && extended == 0);
    }
    {
        Camera hdr("back", { .imageCapture = ImageCaptureOptions{ .captureMode = CaptureMode::MaximizeQuality, .flashMode = FlashMode::On },
                            .extensionMode = ExtensionMode::Hdr });
        CHECK(hdr.State().type == CameraState::Type::Opening && extended == 1 && regular == 0);
        CHECK(hdr.GetRealtimeCaptureLatencyEstimate() == ImageCaptureLatencyEstimate{} && estimates == 0);
        callbacks.onOpened();
        CHECK(hdr.State().type == CameraState::Type::Open);
        CHECK(hdr.GetRealtimeCaptureLatencyEstimate().TotalMs() == 73);
        latency = { -1, 0 };
        const auto partial = hdr.GetRealtimeCaptureLatencyEstimate();
        CHECK(!partial.captureMs && partial.processingMs == 0 && !partial.TotalMs() && estimates == 2);
        const ImageCaptureLatencyEstimate overflow{ std::numeric_limits<std::int64_t>::max(), 1 };
        CHECK(!overflow.TotalMs());
        CHECK(hdr.State().extensionStrength == 100 && hdr.State().currentExtensionMode == ExtensionMode::Hdr);
        CHECK(!hdr.SetExtensionStrength(-1) && !hdr.SetExtensionStrength(101) && requestedStrength == -1);
        CHECK(hdr.SetExtensionStrength(50) && requestedStrength == 50 && hdr.State().extensionStrength == 100);
        callbacks.onExtensionResult(48, ExtensionMode::Night);
        callbacks.onExtensionResult(101, std::nullopt);
        CHECK(hdr.State().extensionStrength == 48 && hdr.State().currentExtensionMode == ExtensionMode::Night);
        CHECK((hdr.PreviewSize() == ui::IntSize{ 1280, 960 } && selected.jpegSize == ui::IntSize{ 2560, 1920 } && selected.analysisSize.width == 0));
        std::optional<CameraError> zoom;
        hdr.SetZoomRatio(2, [&](auto e) { zoom = std::move(e); });
        CHECK(zoom && zoom->kind == CameraError::Kind::IllegalState && hdr.State().zoom.zoomRatio == 1);
        ImageCaptureResult photo;
        hdr.TakePicture({}, [&](auto result) { photo = std::move(result); });
        CHECK((shots == 1 && triggers == 0 && photo.error == ImageCaptureResult::Error::None && photo.jpeg == std::vector<std::uint8_t>{ 0xFF, 0xD8 }));
    }
    CHECK(closed == 1);
}

TEST(CameraExtensionCBindingReplacesTheSessionAndPreservesOptionalLatency) {
    struct Reset {
        ~Reset() { SetCameraHost({}); SetCameraExtensionQuery({}); SetCameraExtensionLatencyQuery({}); }
    } reset;
    constexpr int vendor = 79;
    SetCameraExtensionQuery([](std::string_view id, ExtensionMode mode) -> std::optional<CameraExtensionCapabilities> {
        if (id != "0" || int(mode) != vendor) return {};
        return CameraExtensionCapabilities{ .previewSizes = { { 640, 480 } }, .jpegSizes = { { 640, 480 } },
                                            .strengthAvailable = true, .currentModeAvailable = true, .postviewAvailable = true };
    });
    SetCameraExtensionLatencyQuery([](std::string_view, ExtensionMode, ui::IntSize) {
        return std::optional(CaptureLatencyRange{ 0, 4'000'000'000LL });
    });
    int live = 0, closed = 0, strength = -1;
    CameraHost::Callbacks events;
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{{ .id = "0", .jpegSizes = { { 640, 480 } } }}; },
        .open = [&](const std::string& id, CameraHost::Callbacks cb) {
            CHECK(id == "0" && live == 0);
            events = std::move(cb);
            live = 1;
            return std::uint64_t(1);
        },
        .configure = [](std::uint64_t, const CameraOutputs& out, const CameraRequest&) { CHECK(!out.postviewEnabled); return true; },
        .close = [&](std::uint64_t id) { CHECK(int(id) == live); live = 0; ++closed; },
        .openExtension = [&](const std::string& id, ExtensionMode mode, CameraHost::Callbacks cb) {
            CHECK(id == "0" && int(mode) == vendor && live == 0);
            events = std::move(cb);
            live = 2;
            return std::uint64_t(2);
        },
        .setExtensionStrength = [&](std::uint64_t id, int value) { CHECK(id == 2); strength = value; return true; },
        .realtimeCaptureLatency = [](std::uint64_t) { return ImageCaptureLatencyEstimate{ 0, {} }; },
    });
    CHECK(!kiln_camera_extension_of("0", KILN_EXTENSION_MODE_NIGHT));
    kiln_extension_controls has;
    kiln_extension_controls_init(&has);
    kiln_camera_extension_controls(kiln_camera_extension_of("0", kiln_extension_mode(vendor)), &has);
    CHECK(has.min_latency_ms.set && has.min_latency_ms.value == 0 && has.max_latency_ms.value == 4'000'000'000LL);
    struct Root : rt::TreeNode { void SetChildren(std::vector<rt::TreeNode*>) override {} } root;
    rt::State<bool> useExtension(false);
    kiln_camera* handle = nullptr;
    {
        rt::Composition composition(root);
        composition.SetContent([&] {
            kiln_camera_options options;
            kiln_camera_options_init(&options);
            kiln_image_capture_options images;
            kiln_image_capture_options_init(&images);
            options.images = &images;
            options.extension = kiln_extension_mode(vendor);
            // A caller built before the extensions did not have the field.
            if (!useExtension.Get()) options.size = offsetof(kiln_camera_options, extension);
            handle = kiln_remember_camera(kiln_key_i64(5), "0", &options, kiln_key_i64(useExtension.Get()));
        });
        composition.Recompose();
        CHECK(handle != nullptr && live == 1);
        if (!handle) return;
        auto* initial = handle;
        events.onOpened();
        kiln_camera_state effect;
        kiln_camera_state_init(&effect);
        kiln_camera_status(handle, &effect);
        CHECK(!effect.extension_strength.set && !effect.extension_mode.set);
        useExtension.Set(true);
        composition.Recompose();
        CHECK(handle == initial && live == 2 && closed == 1);
        events.onOpened();
        CHECK(kiln_camera_set_extension_strength(handle, 25) && strength == 25);
        events.onExtensionResult(25, ExtensionMode(vendor));
        kiln_camera_status(handle, &effect);
        CHECK(effect.extension_strength.set && effect.extension_strength.value == 25 && effect.extension_mode.set && effect.extension_mode.value == vendor);
        kiln_image_latency latency;
        kiln_image_latency_init(&latency);
        kiln_camera_image_latency(handle, &latency);
        CHECK(latency.capture_ms.set && latency.capture_ms.value == 0 && !latency.processing_ms.set);
    }
    CHECK(live == 0 && closed == 2);
}

TEST(CameraExtensionCEventsPreserveDeclaredSizesAndShotPayloads) {
    struct Reset { ~Reset() { SetCameraHost({}); SetCameraExtensionQuery({}); } } reset;
    int queries = 0;
    SetCameraExtensionQuery([&](std::string_view, ExtensionMode) {
        ++queries;
        return CameraExtensionCapabilities{ .previewSizes = { { 640, 480 } }, .jpegSizes = { { 800, 600 } },
            .yuvSizes = { { 1280, 960 } }, .jpegRSizes = { { 1600, 1200 } }, .strengthAvailable = true,
            .postviewAvailable = true, .captureProcessProgressAvailable = true, .controls = { .flash = true } };
    });
    auto* extension = kiln_camera_extension_of("0", KILN_EXTENSION_MODE_HDR);
    const auto size = [&](kiln_camera_sizes_of of) { kiln_int_size one{}; CHECK(kiln_camera_extension_sizes(extension, of, &one, 1) == 1); return one; };
    CHECK(size(KILN_CAMERA_SIZES_OF_PREVIEW).width == 640 && size(KILN_CAMERA_SIZES_OF_JPEG).height == 600);
    CHECK(size(KILN_CAMERA_SIZES_OF_YUV).width == 1280 && size(KILN_CAMERA_SIZES_OF_JPEG_ULTRA_HDR).width == 1600);
    kiln_extension_controls c0;
    kiln_extension_controls_init(&c0);
    kiln_camera_extension_controls(extension, &c0);
    CHECK(c0.postview && c0.progress && c0.strength && c0.flash && !c0.current_mode && !c0.zoom_ratio);
    CHECK(queries == 1);
    CameraHost::Callbacks device;
    CameraHost::StillCallbacks shot;
    struct FilterCounts { int call = 0, drop = 0; } filter;
    SetCameraHost({
        .configure = [](std::uint64_t, const CameraOutputs& out, const CameraRequest&) {
            CHECK((out.postviewEnabled && out.stillBufferFormat == StillBufferFormat::JpegR &&
                out.selectedPostview == CameraPostviewOutput{{200,150},StillBufferFormat::JpegR}));
            return true;
        },
        .openExtension = [&](const std::string&, ExtensionMode, CameraHost::Callbacks cb) {
            device = std::move(cb);
            return std::uint64_t(2);
        },
        .captureExtension = [&](std::uint64_t, const CameraRequest&, int, int, CameraHost::StillCallbacks cb) {
            shot = std::move(cb);
        },
        .queryPostviewSizes = [](const auto&, auto, ui::IntSize size, auto format) -> std::optional<CameraHost::PostviewSizes> {
            CHECK((size == ui::IntSize{1600,1200} && format == StillBufferFormat::JpegR));
            return CameraHost::PostviewSizes{format,{{400,300},{200,150}}};
        },
    });
    struct Root : rt::TreeNode { void SetChildren(std::vector<rt::TreeNode*>) override {} } root;
    rt::Composition c(root);
    kiln_camera* camera = nullptr;
    c.SetContent([&] {
        kiln_camera_options options;
        kiln_camera_options_init(&options);
        options.extension = KILN_EXTENSION_MODE_HDR;
        kiln_image_capture_options images;
        kiln_image_capture_options_init(&images);
        images.format = KILN_IMAGE_CAPTURE_FORMAT_JPEG_ULTRA_HDR;
        images.postview = true;
        options.images = &images;
        kiln_camera_size_choice choice;
        kiln_camera_size_choice_init(&choice);
        choice.rank = {
            .call=[](void* user, kiln_int_size size, int32_t) -> int32_t {
                ++static_cast<FilterCounts*>(user)->call;
                return size.width == 200 ? 1 : 0;
            }, .user=&filter, .drop=[](void* user) { ++static_cast<FilterCounts*>(user)->drop; },
        };
        images.postview_size = &choice;
        camera = kiln_remember_camera(kiln_key_i64(91), "0", &options, {});
    });
    c.Recompose();
    CHECK(camera && bool(device.onOpened) && filter.call >= 1 && filter.drop == 0);
    if (!camera || !device.onOpened) return;
    device.onOpened();
    struct ShotResult {
        std::vector<int> events, progress;
        std::vector<std::uint8_t> bytes;
        int errors = 0, dropped = 0;
        kiln_image_bitmap* retained = nullptr;
        ~ShotResult() { kiln_image_bitmap_free(retained); }
    } result;
    enum { Started, Progress, Postview, Finished };
    const auto drop = [](void* user) { ++static_cast<ShotResult*>(user)->dropped; };
    kiln_take_image_events events;
    kiln_take_image_events_init(&events);
    events.on_started = { [](void* user) { static_cast<ShotResult*>(user)->events.push_back(Started); }, &result, drop };
    events.on_progress = { [](void* user, int32_t percent) {
        auto& r = *static_cast<ShotResult*>(user);
        r.events.push_back(Progress);
        r.progress.push_back(percent);
    }, &result, drop };
    events.on_postview = { [](void* user, const kiln_image_bitmap* image) {
        auto& r = *static_cast<ShotResult*>(user);
        r.events.push_back(Postview);
        r.retained = kiln_image_bitmap_keep(image);
    }, &result, drop };
    events.on_done = { [](void* user, kiln_taken_image* image) {
        auto& r = *static_cast<ShotResult*>(user);
        r.events.push_back(Finished);
        if (!kiln_taken_image_is_ok(image)) ++r.errors;
        CHECK(kiln_taken_image_format(image) == KILN_IMAGE_CAPTURE_FORMAT_JPEG_ULTRA_HDR && !*kiln_taken_image_saved_uri(image));
        r.bytes.resize(kiln_taken_image_jpeg(image, nullptr, 0));
        kiln_taken_image_jpeg(image, r.bytes.data(), r.bytes.size());
    }, &result, drop };
    kiln_camera_take_image(camera, nullptr, &events);
    CHECK(shot.onStarted && shot.onProgress && shot.onPostview && shot.onJpeg);
    if (!shot.onStarted || !shot.onProgress || !shot.onPostview || !shot.onJpeg) return;
    shot.onStarted();
    shot.onProgress(23);
    const std::array<std::uint8_t, 8> rgba{ 255, 0, 0, 255, 0, 0, 255, 255 };
    shot.onPostview(gfx::ImageBitmap::FromPixels(2, 1, rgba));
    shot.onJpeg({ 0xFF, 0xD8, 0xFF, 0xD9 }, {});
    shot = {};
    CHECK((result.events == std::vector<int>{ Started, Progress, Postview, Progress, Finished }));
    CHECK((result.progress == std::vector<int>{ 23, 100 } && result.bytes == std::vector<std::uint8_t>{ 0xFF, 0xD8, 0xFF, 0xD9 }));
    CHECK(result.retained && kiln_image_bitmap_width(result.retained) == 2 && result.dropped == 4 && result.errors == 0);
}

TEST(CameraExtensionVideoSharesOneStableProcessedPreview) {
    struct Reset { ~Reset() { SetCameraHost({}); SetCameraExtensionQuery({}); } } reset;
    CameraExtensionCapabilities caps{ .previewSizes = { { 640, 480 }, { 1280, 720 } }, .yuvSizes = { { 1600, 1200 } } };
    int queries = 0;
    SetCameraExtensionQuery([&](std::string_view, ExtensionMode) { ++queries; return std::optional(caps); });
    struct Processor : media::detail::CameraCompositor {
        mutable int upstream = 0;
        std::vector<ui::PlatformSurface> previews;
        ui::PlatformSurface Input(int index) const override { return index == 0 ? ui::PlatformSurface{ &upstream } : ui::PlatformSurface{}; }
        bool SetPreview(ui::PlatformSurface surface, const media::detail::CameraLayerTransforms&) override { previews.push_back(surface); return true; }
        bool SetEncoder(ui::PlatformSurface, const media::detail::CameraLayerTransforms&) override { return true; }
        bool SetComposition(std::span<const CameraCompositionSettings> settings) override { return settings.size() == 1; }
        void Close() override {}
    };
    auto processor = std::make_shared<Processor>();
    CameraHost::Callbacks callbacks;
    CameraOutputs configured;
    RecordingCallbacks recorder;
    kiln::Function<void()> compositorError;
    int opens = 0, normalOpens = 0, configurations = 0, closed = 0, stopped = 0;
    bool cropped = false;
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{{ .id = "back", .facing = LensFacing::Back, .sensorOrientation = 90,
                                                        .previewSizes = { { 1920, 1080 }, { 640, 480 } }, .activeArray={0,0,4000,3000} }}; },
        .open = [&](const std::string&, CameraHost::Callbacks) { ++normalOpens; return std::uint64_t(1); },
        .configure = [&](std::uint64_t id, const CameraOutputs& outputs, const CameraRequest&) {
            CHECK(id == 7 && outputs.preview == processor->Input(0) && outputs.streamSharing == processor);
            configured = outputs;
            ++configurations;
            return true;
        },
        .close = [&](std::uint64_t id) { CHECK(id == 7); ++closed; },
        .startRecording = [&](std::uint64_t id, const RecordingConfig& config, RecordingCallbacks cb) {
            const ui::IntSize expected = cropped ? ui::IntSize{1078,1080} : ui::IntSize{1920,1080};
            CHECK(id == 7 && config.compositor == processor && config.size == expected && config.orientationHint == 90);
            if (cropped) CHECK((config.sensorInputSize == ui::IntSize{1280,720} &&
                config.encoderTransforms[0].sensorCrop == ui::IntRect{1,0,719,720} && !config.processor));
            recorder = std::move(cb);
            return std::uint64_t(8);
        },
        .stopRecording = [&](std::uint64_t id) { CHECK(id == 8); ++stopped; },
        .openExtension = [&](const std::string&, ExtensionMode mode, CameraHost::Callbacks cb) {
            CHECK(mode == ExtensionMode::Hdr);
            ++opens;
            callbacks = std::move(cb);
            return std::uint64_t(7);
        },
        .createCompositor = [&](std::span<const ui::IntSize> sizes, kiln::Function<void()> error) {
            CHECK((sizes.size() == 1 && sizes[0] == ui::IntSize{ 1280, 720 }));
            compositorError = std::move(error);
            return processor;
        },
        .encodeJpeg = [](const gfx::ImageBitmap&, int) { return std::vector<std::uint8_t>{}; },
        .selectRecordingCrop = [](auto type, ui::IntSize desired, ui::IntSize maximum, int fps) {
            CHECK((type == "video/avc" && desired == ui::IntSize{1080,1080} && maximum == ui::IntSize{1920,1080} && fps == 30));
            return CameraHost::RecordingCropEncoder{"named.avc", {1078,1080}};
        },
    });
    const CameraOptions options{ .videoCapture = VideoCaptureOptions{}, .extensionMode = ExtensionMode::Hdr };
    {
        int visible = 0;
        Camera camera("back", options);
        CHECK(opens == 1 && configurations == 0 && queries == 1);
        camera.SetPreviewSurface({ &visible }, camera.PreviewSize());
        CHECK(processor->previews.empty());
        callbacks.onOpened();
        CHECK((camera.State().type == CameraState::Type::Open && configured.jpegSize == ui::IntSize{ 1600, 1200 } &&
               configured.stillBufferFormat == StillBufferFormat::Yuv420));
        CHECK((processor->previews == std::vector<ui::PlatformSurface>{ { &visible } }));
        bool unavailable = false;
        camera.TakePicture({}, [&](const auto& r) { unavailable = r.error == ImageCaptureResult::Error::InvalidCamera; });
        CHECK(unavailable); // The paired placeholder still must not expose app captures.
        auto recording = camera.StartRecording({ .file = "effect.mp4" }, false, {});
        CHECK(recording.Active() && bool(recorder.onFinished));
        camera.SetPreviewSurface({}, {});
        CHECK(configurations == 1 && processor->previews.size() == 2 && !processor->previews.back().nativeWindow);
        if (compositorError) compositorError();
        CHECK(camera.State().error == CameraState::Error::StreamConfig && closed == 1 && stopped == 1);
        if (recorder.onFinished) recorder.onFinished(VideoRecordEvent::Error::SourceInactive, "effect lost", {});
    }
    CHECK(closed == 1 && normalOpens == 0);
    cropped = true;
    {
        auto withView = options;
        withView.viewPort = CameraViewPort{.aspectRatio={1,1},.targetRotationDegrees=90,.scale=ViewPortScale::FillStart};
        Camera camera("back",withView);
        CHECK(opens == 2 && callbacks.onOpened);
        callbacks.onOpened();
        CHECK((camera.PreviewCropFlow().Value() == ui::IntRect{0,0,720,720}));
        auto clip = camera.StartRecording({.file="vendor-view.mp4"}, false, {});
        CHECK(clip.Active() && configurations == 2);
        clip.Stop();
        if (recorder.onFinished) recorder.onFinished(VideoRecordEvent::Error::None, {}, "vendor-view.mp4");
    }
    CHECK(closed == 2 && stopped == 2 && normalOpens == 0);
    caps.previewSizes.clear();
    Camera unsupported("back", options);
    CHECK(unsupported.State().error == CameraState::Error::StreamConfig && opens == 2 && normalOpens == 0);
}

TEST(CameraExtensionCaptureProgressIsOrderedAndScopedToTheShot) {
    struct Reset { ~Reset() { SetCameraHost({}); SetCameraExtensionQuery({}); } } reset;
    bool progressSupported = true;
    SetCameraExtensionQuery([&](std::string_view, ExtensionMode) {
        return CameraExtensionCapabilities{ .previewSizes = { { 640, 480 } }, .jpegSizes = { { 640, 480 } },
                                            .captureProcessProgressAvailable = progressSupported };
    });
    CameraHost::Callbacks session;
    std::deque<CameraHost::StillCallbacks> captures;
    SetCameraHost({
        .openExtension = [&](const std::string&, ExtensionMode, CameraHost::Callbacks callbacks) {
            session = std::move(callbacks);
            return std::uint64_t(19);
        },
        .captureExtension = [&](std::uint64_t id, const CameraRequest&, int, int, auto callbacks) {
            CHECK(id == 19);
            captures.push_back(std::move(callbacks));
        },
    });
    const auto options = CameraOptions{ .imageCapture = ImageCaptureOptions{}, .extensionMode = ExtensionMode::Hdr };
    std::vector<int> events;
    auto camera = std::make_unique<Camera>("back", options);
    session.onOpened();
    auto pop = [&] {
        auto capture = std::move(captures.front());
        captures.pop_front();
        return capture;
    };
    auto update = [&](int value) { events.push_back(value); };
    camera->TakePictureWithCallbacks({}, {
        .onCaptureStarted = [&] { events.push_back(-1); },
        .onCaptureProcessProgressed = update,
        .onFinished = [&](auto result) { CHECK(result.error == ImageCaptureResult::Error::None); events.push_back(101); },
    });
    camera->TakePictureWithCallbacks({}, { .onCaptureProcessProgressed = update }); // No final callback.
    camera->TakePictureWithCallbacks({}, {
        .onCaptureProcessProgressed = update,
        .onFinished = [&](auto result) { CHECK(result.error == ImageCaptureResult::Error::CaptureFailed); events.push_back(102); },
    });
    CHECK(captures.size() == 1);
    if (captures.size() != 1) return;
    auto first = pop();
    first.onStarted();
    first.onStarted();
    first.onProgress(20);
    first.onProgress(20);
    first.onProgress(10);
    first.onProgress(101);
    first.onJpeg({ 0xFF }, {});
    first.onProgress(100); // Late callbacks belong to the old shot.
    first.onStarted();
    first.onJpeg({ 0xFF }, {});
    CHECK((events == std::vector<int>{ -1, 20, 100, 101 }));
    CHECK(captures.size() == 1);
    if (captures.size() != 1) return;
    auto second = pop();
    second.onJpeg({ 0xFF }, {}); // No progress was reported; don't invent 100.
    CHECK((events == std::vector<int>{ -1, 20, 100, 101 }));
    CHECK(captures.size() == 1);
    if (captures.size() != 1) return;
    auto failed = pop();
    failed.onProgress(30);
    failed.onJpeg({}, "vendor failed");
    CHECK((events == std::vector<int>{ -1, 20, 100, 101, 30, 102 }));
    camera->TakePictureWithCallbacks({}, {
        .onCaptureProcessProgressed = [&](int value) { if (value == 100) camera.reset(); },
        .onFinished = [&](auto result) { CHECK(result.error == ImageCaptureResult::Error::CameraClosed); events.push_back(103); },
    });
    CHECK(captures.size() == 1);
    if (captures.size() != 1) return;
    auto closing = pop();
    closing.onProgress(80);
    closing.onJpeg({ 0xFF }, {});
    CHECK(!camera && !events.empty() && events.back() == 103);
    closing.onJpeg({}, "late failure");
    CHECK(events.size() == 7);
    progressSupported = false;
    camera = std::make_unique<Camera>("back", options);
    session.onOpened();
    camera->TakePictureWithCallbacks({}, { .onCaptureProcessProgressed = update });
    CHECK(captures.size() == 1);
    if (captures.size() != 1) return;
    auto unsupported = pop();
    CHECK(!unsupported.onProgress);
    unsupported.onJpeg({ 0xFF }, {});
}

TEST(CameraExtensionPostviewNeedsOptInAndArrivesBeforeTheJpeg) {
    struct Reset { ~Reset() { SetCameraHost({}); SetCameraExtensionQuery({}); } } reset;
    CameraHost::Callbacks session;
    CameraHost::StillCallbacks shot;
    bool configured = false, supported = false, asked = false;
    SetCameraExtensionQuery([&](std::string_view, ExtensionMode) {
        return CameraExtensionCapabilities{ .previewSizes = { { 640, 480 } }, .jpegSizes = { { 640, 480 } }, .postviewAvailable = supported };
    });
    SetCameraHost({
        .configure = [&](std::uint64_t, const CameraOutputs& outputs, const CameraRequest&) {
            CHECK(outputs.postviewEnabled == (asked && supported));
            configured = true;
            return true;
        },
        .openExtension = [&](const std::string&, ExtensionMode, CameraHost::Callbacks callbacks) {
            session = std::move(callbacks);
            return std::uint64_t(37);
        },
        .captureExtension = [&](std::uint64_t, const CameraRequest&, int, int, auto callbacks) {
            CHECK(configured); // StateFlow observers may capture inside the Open notification.
            CHECK(bool(callbacks.onPostview) == (asked && supported));
            shot = std::move(callbacks);
        },
    });
    auto& dispatcher = rt::Dispatcher::Main();
    const std::array<std::uint8_t, 8> pixels{ 0, 0, 0, 255, 0, 0, 0, 255 };
    const auto bitmap = gfx::ImageBitmap::FromPixels(2, 1, pixels);
    for (auto [supportsPostview, requestsPostview] : { std::pair{ true, true }, std::pair{ false, true }, std::pair{ true, false } }) {
        configured = false;
        supported = supportsPostview;
        asked = requestsPostview;
        std::vector<int> events;
        Camera camera("back", { .imageCapture = ImageCaptureOptions{ .postviewEnabled = asked }, .extensionMode = ExtensionMode::Hdr });
        auto observer = rt::Launch(dispatcher, camera.StateFlow().Collect([&](const CameraState& state) {
            if (state.type != CameraState::Type::Open) return;
            camera.TakePictureWithCallbacks({}, {
                .onPostviewBitmapAvailable = [&](const gfx::ImageBitmap& view) {
                    CHECK(view.Width() == 2 && view.Height() == 1);
                    events.push_back(1);
                },
                .onFinished = [&](auto result) { CHECK(result.error == ImageCaptureResult::Error::None); events.push_back(2); },
            });
        }));
        session.onOpened();
        CHECK(bool(shot.onJpeg));
        if (shot.onJpeg) {
            if (shot.onPostview) { shot.onPostview({}); shot.onPostview(bitmap); shot.onPostview(bitmap); }
            shot.onJpeg({ 0xFF }, {});
            if (shot.onPostview) shot.onPostview(bitmap);
            CHECK((events == (asked && supported ? std::vector<int>{ 1, 2 } : std::vector<int>{ 2 })));
        }
        shot = {};
        observer.Cancel();
    }
}

TEST(CameraExtensionPostviewSelectorUsesTheAdvertisedFormatAndSelectedStillSize) {
    struct Reset { ~Reset() { SetCameraHost({}); SetCameraExtensionQuery({}); } } reset;
    using Sizes = CameraHost::PostviewSizes;
    CameraHost::Callbacks session;
    CameraOutputs configured;
    int queries = 0, filters = 0, opens = 0;
    bool available = true, reject = false;
    SetCameraExtensionQuery([](auto, auto) {
        return CameraExtensionCapabilities{.previewSizes={{640,480}}, .jpegRSizes={{960,720},{640,480}}, .postviewAvailable=true};
    });
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{{.id="0",.sensorOrientation=90,.activeArray={0,0,4000,3000}}}; },
        .configure = [&](auto, const auto& outputs, const auto&) { configured = outputs; return true; },
        .close = [](auto) {},
        .openExtension = [&](auto, auto, auto callbacks) { ++opens; session = std::move(callbacks); return std::uint64_t(9); },
        .queryPostviewSizes = [&](const std::string& id, ExtensionMode mode, ui::IntSize still, StillBufferFormat format) -> std::optional<Sizes> {
            ++queries;
            CHECK((id == "0" && mode == ExtensionMode::Hdr && still == ui::IntSize{640,480} && format == StillBufferFormat::JpegR));
            if (!available) return {};
            return Sizes{StillBufferFormat::Yuv420,{{160,120},{320,240}}};
        },
    });
    CameraOptions options{.imageCapture=ImageCaptureOptions{.postviewEnabled=true,.outputFormat=ImageCaptureFormat::JpegUltraHdr,
        .resolutionSelector=ResolutionSelector{.strategy=ResolutionStrategy{{640,480},ResolutionFallback::None}},
        .postviewResolutionSelector=ResolutionSelector{.filter=[&](std::span<const ui::IntSize> sizes, int rotation) {
            ++filters;
            CHECK((sizes.size() == 2 && sizes[0] == ui::IntSize{320,240} && sizes[1] == ui::IntSize{160,120} && rotation == 0));
            return reject ? std::vector<ui::IntSize>{} : std::vector<ui::IntSize>{{160,120}};
        }}}, .extensionMode=ExtensionMode::Hdr,.resolutionTargetRotationDegrees=90};
    {
        Camera camera("0", options);
        CHECK(queries == 1 && filters == 1 && opens == 1 && session.onOpened);
        if (!session.onOpened) return;
        session.onOpened();
        CHECK((configured.postviewEnabled && configured.selectedPostview == CameraPostviewOutput{{160,120},StillBufferFormat::Yuv420}));
    }
    reject = true;
    {
        Camera camera("0", options);
        CHECK(queries == 2 && filters == 2 && opens == 1 && camera.State().error == CameraState::Error::StreamConfig);
    }
    available = false;
    {
        Camera camera("0", options);
        CHECK(queries == 3 && filters == 2 && opens == 2);
        session.onOpened();
        CHECK(!configured.postviewEnabled && !configured.selectedPostview);
    }
    options.imageCapture->postviewEnabled = false;
    {
        Camera camera("0", options);
        CHECK(queries == 3 && filters == 2 && opens == 3);
        session.onOpened();
        CHECK(!configured.postviewEnabled && !configured.selectedPostview);
    }
}

TEST(CameraExtensionControlsUseDeclaredKeysAndCurrentRequestResults) {
    struct Reset { ~Reset() { SetCameraHost({}); SetCameraExtensionQuery({}); } } reset;
    const auto caps = CameraExtensionCapabilities{
        .previewSizes = { { 640, 480 } }, .jpegSizes = { { 640, 480 } },
        .controls = { .cropRegion = true, .autofocus = true, .afRegions = true, .aeRegions = true, .torch = true,
                      .exposureCompensation = true },
    };
    SetCameraExtensionQuery([&](std::string_view, ExtensionMode) { return caps; });
    CameraHost::Callbacks session;
    CameraRequest active;
    std::vector<CameraTrigger> triggers;
    int submitted = 0;
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{ { .id = "back", .hasFlashUnit = true, .minZoomRatio = .5f,
            .maxZoomRatio = 4, .zoomRatioControl = true, .activeArray = { 0, 0, 4000, 3000 },
            .exposureCompensationMin = -4, .exposureCompensationMax = 4, .exposureCompensationStepNumerator = 1,
            .exposureCompensationStepDenominator = 2, .maxAfRegions = 1, .maxAeRegions = 1, .maxAwbRegions = 1,
            .afModes = { 1, 4 }, .aeModes = { 1, 2, 3 }, .aeLockAvailable = true } }; },
        .configure = [&](std::uint64_t, const CameraOutputs&, const CameraRequest& r) { active = r; return true; },
        .setRequest = [&](std::uint64_t, const CameraRequest& r) { active = r; ++submitted; },
        .trigger = [&](std::uint64_t, const CameraRequest& r, CameraTrigger trigger) {
            CHECK(r.revision == active.revision);
            triggers.push_back(trigger);
        },
        .openExtension = [&](const std::string&, ExtensionMode, CameraHost::Callbacks callbacks) {
            session = std::move(callbacks);
            return std::uint64_t(42);
        },
    });
    int zoomDone = 0, torchDone = 0, evDone = 0, focused = 0;
    Camera camera("back", { .imageCapture = ImageCaptureOptions{ .flashMode = FlashMode::Auto }, .extensionMode = ExtensionMode::Hdr });
    const auto af = FocusMeteringAction::Of({ .x = .75f, .y = .5f }, kMeteringAf | kMeteringAwb);
    CHECK(!camera.Info().hasFlashUnit && camera.GetFlashMode() == FlashMode::Off);
    CHECK(camera.State().zoom.minZoomRatio == 1 && camera.State().zoom.maxZoomRatio == 4);
    CHECK(camera.State().exposure.isExposureCompensationSupported);
    CHECK(camera.IsFocusMeteringSupported(af));
    CHECK(!camera.IsFocusMeteringSupported(FocusMeteringAction::Of({}, kMeteringAwb)));
    camera.SetZoomRatio(2, [&](auto e) { CHECK(e && e->kind == CameraError::Kind::OperationCanceled); });
    CHECK(submitted == 0);
    session.onOpened();
    camera.SetPreviewSurface({ reinterpret_cast<void*>(1) }, { 640, 480 });
    const auto initial = active.revision;
    camera.SetZoomRatio(2, [&](auto error) { CHECK(!error); ++zoomDone; });
    CHECK((active.revision > initial && active.cropRegion == ui::IntRect{ 1000, 750, 3000, 2250 }));
    camera.EnableTorch(true, [&](auto error) { CHECK(!error); ++torchDone; });
    camera.SetExposureCompensationIndex(2, [&](auto error) { CHECK(!error); ++evDone; });
    CHECK(active.torch && active.aeCompensation == 2 && active.aeMode == 1);
    session.onResult({ .aeState = kAeStateConverged, .requestRevision = initial, .exposureCompensation = 2 });
    CHECK(zoomDone == 0 && torchDone == 0 && evDone == 0);
    session.onResult({ .aeState = kAeStateSearching, .requestRevision = active.revision, .exposureCompensation = 2 });
    CHECK(zoomDone == 1 && torchDone == 1 && evDone == 0);
    session.onResult({ .aeState = kAeStateConverged, .requestRevision = active.revision, .exposureCompensation = 1 });
    CHECK(evDone == 0);
    session.onResult({ .aeState = -1, .requestRevision = active.revision, .exposureCompensation = 2 });
    CHECK(evDone == 1);
    camera.StartFocusAndMetering(af, [&](auto result, auto error) { CHECK(result && result->isFocusSuccessful && !error); ++focused; });
    CHECK(active.afRegions && !active.awbRegions && active.afMode == 1);
    CHECK((triggers == std::vector{ CameraTrigger::AfStart }));
    session.onResult({ .afState = -1, .requestRevision = active.revision });
    CHECK(focused == 0);
    session.onResult({ .afState = kAfStateFocusedLocked, .requestRevision = active.revision });
    CHECK(focused == 1);
    camera.SetZoomRatio(3, [&](auto error) { CHECK(error && error->message == "vendor rejected"); });
    const auto rejected = active.revision;
    session.onExtensionRequestError(rejected, "vendor rejected");
    camera.SetZoomRatio(3, [&](auto error) { CHECK(!error); ++zoomDone; });
    CHECK(active.revision > rejected);
    session.onExtensionRequestError(rejected, "stale");
    session.onResult({ .requestRevision = active.revision });
    CHECK(zoomDone == 2);
    camera.EnableTorch(false, [&](auto error) { CHECK(error && error->kind == CameraError::Kind::OperationCanceled); ++torchDone; });
    camera.SetPreviewSurface({}, {});
    CHECK(torchDone == 2);
}

TEST(CameraOrdinaryUltraHdrUsesOnlyTheSelectedCameraJpegRStream) {
    struct Reset { ~Reset() { SetCameraHost({}); } } reset;
    CameraHost::Callbacks session;
    CameraOutputs configured;
    int opens = 0;
    const std::vector<std::uint8_t> bytes{ 0xFF, 0xD8, 7, 8, 0xFF, 0xD9 };
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{
            { .id = "back", .jpegSizes = { { 4000, 3000 } }, .jpegRSizes = { { 1280, 720 }, { 1600, 1200 } } },
            { .id = "sdr", .jpegSizes = { { 4000, 3000 } } },
        }; },
        .open = [&](const std::string&, CameraHost::Callbacks callbacks) { session = std::move(callbacks); return std::uint64_t(++opens); },
        .configure = [&](std::uint64_t, const CameraOutputs& outputs, const CameraRequest&) { configured = outputs; return true; },
        .physicalCameras = [](const std::string&) { return std::vector<PhysicalCameraInfo>{
            { .id = "hdr-sensor", .jpegRSizes = { { 1024, 768 } } },
            { .id = "sdr-sensor", .jpegSizes = { { 1920, 1440 } } },
        }; },
        .captureWithEvents = [&](std::uint64_t, const CameraRequest&, int, int, auto callbacks) { callbacks.onJpeg(bytes, {}); },
    });
    const auto hdr = ImageCaptureOptions{ .outputFormat = ImageCaptureFormat::JpegUltraHdr };
    {
        Camera camera("back", { .imageCapture = hdr });
        session.onOpened();
        CHECK((configured.jpegSize == ui::IntSize{ 1600, 1200 } && configured.stillBufferFormat == StillBufferFormat::JpegR));
        int completed = 0;
        camera.TakePicture({}, [&](auto result) {
            CHECK(result.error == ImageCaptureResult::Error::None && result.format == hdr.outputFormat && result.jpeg == bytes);
            ++completed;
        });
        CHECK(completed == 1);
    }
    {
        Camera camera("back", { .imageCapture = hdr, .physicalCameras = { .imageCapture = "hdr-sensor" } });
        session.onOpened();
        CHECK((configured.jpegSize == ui::IntSize{ 1024, 768 } && configured.stillBufferFormat == StillBufferFormat::JpegR));
        CHECK(configured.physicalCameras.imageCapture == "hdr-sensor");
    }
    {
        Camera camera("back", { .imageCapture = ImageCaptureOptions{} });
        session.onOpened();
        CHECK((configured.jpegSize == ui::IntSize{ 4000, 3000 } && configured.stillBufferFormat == StillBufferFormat::Jpeg));
    }
    Camera unsupported("sdr", { .imageCapture = hdr });
    Camera unsupportedRoute("back", { .imageCapture = hdr, .physicalCameras = { .imageCapture = "sdr-sensor" } });
    CHECK(unsupported.State().type == CameraState::Type::Closed && unsupported.State().error == CameraState::Error::StreamConfig);
    CHECK(unsupportedRoute.State().type == CameraState::Type::Closed && unsupportedRoute.State().error == CameraState::Error::StreamConfig);
    CHECK(opens == 3);
}

TEST(CameraStabilizationMergesPreviewAndVideoAndReportsActualMode) {
    FakeCamera fake;
    fake.info.previewStabilizationAvailable = true;
    fake.info.videoStabilizationAvailable = true;
    fake.Install();
    using Mode = StabilizationMode;
    const std::optional<bool> values[]{ std::nullopt, false, true };
    for (const auto preview : values) for (const auto video : values) {
        Camera camera("0", { .videoCapture = VideoCaptureOptions{ .stabilizationEnabled = video },
                              .previewStabilizationEnabled = preview });
        fake.callbacks.onOpened();
        std::optional<Mode> expected;
        if (preview == false || video == false) expected = Mode::Off;
        else if (preview == true) expected = Mode::Preview;
        else if (video == true) expected = Mode::Video;
        CHECK(fake.request.stabilization == expected && !camera.State().stabilization);
        fake.callbacks.onResult({ .stabilization = Mode::Off });
        CHECK(camera.State().stabilization == (expected ? std::optional(Mode::Off) : std::nullopt));
        if (expected) {
            fake.callbacks.onResult({ .stabilization = expected });
            CHECK(camera.State().stabilization == expected);
            camera.SetPreviewSurface({ reinterpret_cast<void*>(1) }, { 640, 480 });
            CHECK(!camera.State().stabilization && fake.request.stabilization == expected);
        }
    }
    fake.info.previewStabilizationAvailable = false;
    const auto opens = fake.opens;
    Camera unsupported("0", { .previewStabilizationEnabled = true });
    CHECK(fake.opens == opens && unsupported.State().error == CameraState::Error::StreamConfig);
    Camera videoOnly("0", { .videoCapture = VideoCaptureOptions{ .stabilizationEnabled = true } });
    fake.callbacks.onOpened();
    CHECK(fake.request.stabilization == Mode::Video);
}

TEST(CameraIntrinsicZoomTracksReportedPhysicalLensIndependentlyOfDigitalZoom) {
    FakeCamera fake;
    fake.Install();
    std::vector<std::string> queried;
    auto host = GetCameraHost();
    host.physicalCameras = [](const std::string& id) {
        CHECK(id == "0");
        return std::vector<PhysicalCameraInfo>{{ .id = "wide" }, { .id = "tele" }};
    };
    host.intrinsicZoomRatio = [&](const std::string& id) {
        queried.push_back(id);
        if (id == "wide") return .64f;
        if (id == "tele") return 1.87f;
        return std::numeric_limits<float>::quiet_NaN();
    };
    SetCameraHost(std::move(host));
    const auto* logical = kiln_camera_details_of("0");
    CHECK(kiln_camera_details_intrinsic_zoom_ratio(kiln_camera_details_physical_camera(logical, "wide")) == .64f);
    CHECK(PhysicalCameraInfo{ .id = "tele" }.IntrinsicZoomRatio() == 1.87f);
    CHECK(IntrinsicZoomRatio("missing") == 1);
    queried.clear();

    Camera camera("0");
    int preview = 0;
    camera.SetPreviewSurface({ &preview }, {640, 480});
    fake.callbacks.onOpened();
    auto lens = [&](const char* id) {
        fake.callbacks.onResult({ .requestRevision = fake.request.revision, .activePhysicalCameraId = id });
    };
    CHECK(camera.State().zoom.activeIntrinsicZoomRatio == 1 && queried.empty());
    camera.SetZoomRatio(3);
    fake.Frame();
    CHECK(camera.State().zoom.zoomRatio == 3 && camera.State().zoom.activeIntrinsicZoomRatio == 1 && queried.empty());
    lens("wide");
    lens("wide");
    CHECK(camera.State().zoom.activeIntrinsicZoomRatio == .64f && queried.size() == 1);
    camera.SetZoomRatio(2);
    fake.Frame();
    CHECK(camera.State().zoom.zoomRatio == 2 && camera.State().zoom.activeIntrinsicZoomRatio == .64f);
    lens("tele");
    CHECK(camera.State().zoom.activeIntrinsicZoomRatio == 1.87f && queried.size() == 2);
    lens("missing");
    CHECK(camera.State().zoom.activeIntrinsicZoomRatio == 1 && queried.size() == 3);
    lens("tele");
    camera.SetPreviewSurface({}, {});
    lens("wide");
    CHECK(camera.State().zoom.activeIntrinsicZoomRatio == 1 && queried.size() == 4);
    camera.SetPreviewSurface({ &preview }, {640, 480});
    lens("tele");
    CHECK(camera.State().zoom.activeIntrinsicZoomRatio == 1.87f && queried.size() == 5);
    fake.callbacks.onError(CameraState::Error::CameraFatal, "camera lost");
    lens("wide");
    CHECK(camera.State().zoom.activeIntrinsicZoomRatio == 1 && queried.size() == 5);
}

TEST(CameraNightModeIndicatorFollowsPresentResultsUntilTheStreamDetaches) {
    using enum NightModeIndicator;
    FakeCamera fake;
    fake.info.nightModeIndicatorAvailable = true;
    fake.Install();
    CHECK(CameraNumbersOf("0").night_mode_indicator && !kiln_camera_details_of("other"));
    Camera camera("0");
    int preview = 0;
    camera.SetPreviewSurface({ &preview }, {640, 480});
    CHECK(camera.State().nightModeIndicator == Unknown);
    fake.callbacks.onOpened();
    auto report = [&](int indicator) {
        fake.callbacks.onResult({ .requestRevision = fake.request.revision, .nightModeIndicator = indicator });
    };
    report(2);
    CHECK(camera.State().nightModeIndicator == Recommended && camera.State().lowLightBoost == LowLightBoostState::Off);
    fake.Frame();
    CHECK(camera.State().nightModeIndicator == Recommended);
    report(1);
    CHECK(camera.State().nightModeIndicator == NotRecommended);
    report(0);
    CHECK(camera.State().nightModeIndicator == Unknown);
    report(2);
    report(-3);
    CHECK(camera.State().nightModeIndicator == Unknown);
    report(2);
    camera.SetPreviewSurface({}, {});
    CHECK(camera.State().nightModeIndicator == Unknown);
    report(2);
    CHECK(camera.State().nightModeIndicator == Unknown);
    camera.SetPreviewSurface({ &preview }, {640, 480});
    report(2);
    CHECK(camera.State().nightModeIndicator == Recommended);
    fake.callbacks.onError(CameraState::Error::CameraFatal, "camera lost");
    report(2);
    CHECK(camera.State().type == CameraState::Type::Closed && camera.State().nightModeIndicator == Unknown);
}

TEST(CameraNightModeIndicatorRequiresSupportAndSoundPolicyDoesNotOpenCamera) {
    FakeCamera fake;
    fake.Install();
    CHECK(!kiln_camera_must_play_shutter_sound());
    bool required = true;
    auto host = GetCameraHost();
    host.mustPlayShutterSound = [&] { return required; };
    SetCameraHost(std::move(host));
    CHECK(MustPlayShutterSound() && kiln_camera_must_play_shutter_sound());
    required = false;
    CHECK(!kiln_camera_must_play_shutter_sound());
    CHECK(fake.opens == 0);
    CHECK(!CameraNumbersOf("0").night_mode_indicator);
    Camera camera("0");
    int preview = 0;
    camera.SetPreviewSurface({ &preview }, {640, 480});
    fake.callbacks.onOpened();
    fake.callbacks.onResult({ .requestRevision = fake.request.revision, .nightModeIndicator = 2 });
    CHECK(camera.State().nightModeIndicator == NightModeIndicator::Unknown);
}

TEST(CameraLowLightBoostMatchesActualAeResultsAndYieldsToTorch) {
    FakeCamera fake;
    fake.info.lowLightBoostAvailable = true;
    fake.info.aeModes.push_back(6);
    fake.info.defaultTorchStrengthLevel = 5;
    fake.info.maxTorchStrengthLevel = 15;
    fake.Install();
    Outcome pendingStrength, boost, superseded;
    auto camera = std::make_unique<Camera>("0");
    int preview = 0, replacement = 0;
    camera->SetPreviewSurface({ &preview }, { 640, 480 });
    fake.callbacks.onOpened();
    camera->EnableTorch(true);
    camera->SetTorchStrengthLevel(12, pendingStrength.Done());
    camera->EnableLowLightBoost(true, boost.Done());
    CHECK(pendingStrength.Failed(CameraError::Kind::OperationCanceled));
    CHECK(!boost.called && fake.request.aeMode == 6 && !fake.request.torch && camera->State().torchStrengthLevel == 12);
    CHECK(camera->State().torch == TorchState::Off && camera->State().lowLightBoost == LowLightBoostState::Inactive);
    fake.callbacks.onResult({ .requestRevision = fake.request.revision - 1, .requestAeMode = 6, .resultAeMode = 6, .lowLightBoost = 1 });
    CHECK(!boost.called && camera->State().lowLightBoost == LowLightBoostState::Inactive);
    fake.callbacks.onResult({ .requestRevision = fake.request.revision, .requestAeMode = 6, .resultAeMode = 6, .lowLightBoost = 1 });
    CHECK(boost.Ok() && camera->State().lowLightBoost == LowLightBoostState::Active);
    fake.callbacks.onResult({ .requestRevision = fake.request.revision, .requestAeMode = 6, .resultAeMode = 6 });
    CHECK(camera->State().lowLightBoost == LowLightBoostState::Active); // Absent boost result is not off.
    fake.callbacks.onResult({ .requestRevision = fake.request.revision, .requestAeMode = 6, .lowLightBoost = 0 });
    CHECK(camera->State().lowLightBoost == LowLightBoostState::Inactive);
    camera->EnableLowLightBoost(true, boost.Done());
    fake.callbacks.onResult({ .requestRevision = fake.request.revision, .requestAeMode = 6, .resultAeMode = 1 });
    CHECK(boost.Failed(CameraError::Kind::IllegalState) && camera->State().lowLightBoost == LowLightBoostState::Off);
    camera->EnableLowLightBoost(true, superseded.Done());
    camera->EnableTorch(true);
    CHECK(superseded.Failed(CameraError::Kind::OperationCanceled) && fake.request.aeMode == 1 && fake.request.torch);
    camera->EnableTorch(false);
    CHECK(fake.request.aeMode == 1 && !fake.request.torch); // No revival of boost.
    camera->EnableLowLightBoost(true, boost.Done());
    const auto stale = fake.request.revision;
    camera->SetPreviewSurface({ &replacement }, { 640, 480 });
    fake.callbacks.onResult({ .requestRevision = stale, .requestAeMode = 6, .resultAeMode = 6, .lowLightBoost = 1 });
    CHECK(!boost.called && stale < fake.request.revision);
    fake.callbacks.onRepeatingRequestError(fake.request.revision, "The camera rejected it.");
    CHECK(boost.Failed(CameraError::Kind::OperationCanceled));
    camera->EnableLowLightBoost(true, boost.Done());
    camera.reset();
    CHECK(boost.Failed(CameraError::Kind::OperationCanceled));
}

TEST(CameraLowLightBoostPausesForFlashWithoutFlickeringOrRevivingThePreference) {
    FakeCamera fake;
    fake.info.lowLightBoostAvailable = true;
    fake.info.aeModes.push_back(6);
    fake.Install();
    Camera camera("0", { .imageCapture = ImageCaptureOptions{ .flashMode = FlashMode::On } });
    camera.SetPreviewSurface({ reinterpret_cast<void*>(1) }, { 640, 480 });
    fake.callbacks.onOpened();
    camera.EnableLowLightBoost(true);
    fake.callbacks.onResult({ .requestRevision = fake.request.revision, .requestAeMode = 6, .resultAeMode = 6, .lowLightBoost = 1 });
    CHECK(camera.State().lowLightBoost == LowLightBoostState::Active);
    camera.TakePicture({}, {});
    CHECK(fake.request.aeMode == 3 && camera.State().lowLightBoost == LowLightBoostState::Active);
    fake.Frame();
    CHECK(fake.captures.size() == 1);
    if (fake.captures.empty()) return;
    CHECK(fake.captures.front().request.aeMode == 3);
    auto done = std::move(fake.captures.front().done);
    fake.captures.pop_front();
    done({ 0xff }, {});
    CHECK(fake.request.aeMode == 6 && camera.State().lowLightBoost == LowLightBoostState::Active);
    camera.TakePicture({}, {});
    camera.EnableLowLightBoost(false);
    fake.Frame();
    CHECK(fake.captures.size() == 1);
    if (fake.captures.empty()) return;
    fake.captures.front().done({ 0xff }, {});
    CHECK(fake.request.aeMode == 3 && camera.State().lowLightBoost == LowLightBoostState::Off);
}

TEST(CameraTorchStrengthRetainsOffSelectionAndWaitsForMatchedRepeatingFrame) {
    FakeCamera fake;
    fake.info.defaultTorchStrengthLevel = 5;
    fake.info.maxTorchStrengthLevel = 15;
    fake.Install();
    Outcome first, current;
    auto camera = std::make_unique<Camera>("0");
    const ui::PlatformSurface preview{ reinterpret_cast<void*>(1) };
    camera->SetPreviewSurface(preview, { 640, 480 });
    fake.callbacks.onOpened();
    CHECK(camera->Info().SupportsTorchStrength() && camera->State().torchStrengthLevel == 5);
    camera->SetTorchStrengthLevel(0, first.Done());
    CHECK(first.Failed(CameraError::Kind::IllegalArgument) && camera->State().torchStrengthLevel == 5);
    camera->SetTorchStrengthLevel(16, first.Done());
    CHECK(first.Failed(CameraError::Kind::IllegalArgument));
    camera->SetTorchStrengthLevel(9, first.Done());
    CHECK(first.Ok() && !fake.updates && !fake.request.torch && fake.request.torchStrengthLevel == 0);
    camera->EnableTorch(true);
    CHECK(fake.request.torch && fake.request.aeMode == 1 && fake.request.torchStrengthLevel == 9);
    camera->SetTorchStrengthLevel(3, first.Done());
    const auto old = fake.request.revision;
    camera->SetTorchStrengthLevel(12, current.Done());
    CHECK(first.Failed(CameraError::Kind::OperationCanceled) && !current.called);
    CHECK(fake.request.torchStrengthLevel == 12 && camera->State().torchStrengthLevel == 12);
    fake.callbacks.onRepeatingRequestError(old, "stale error");
    fake.callbacks.onResult({ .requestRevision = old, .requestTorchStrength = 3 });
    fake.callbacks.onResult({ .requestRevision = fake.request.revision }); // e.g. a trigger frame
    CHECK(!current.called);
    const auto beforeRebind = fake.request.revision;
    camera->SetPreviewSurface({ reinterpret_cast<void*>(2) }, { 640, 480 });
    CHECK(fake.request.revision > beforeRebind && fake.request.torchStrengthLevel == 12);
    fake.callbacks.onResult({ .requestRevision = beforeRebind, .requestTorchStrength = 12 });
    CHECK(!current.called);
    fake.callbacks.onResult({ .requestRevision = fake.request.revision, .requestTorchStrength = 12 });
    CHECK(current.Ok());

    camera->SetTorchStrengthLevel(8, current.Done());
    fake.callbacks.onRepeatingRequestError(fake.request.revision, "rejected");
    CHECK(current.Failed(CameraError::Kind::OperationCanceled) && camera->State().torchStrengthLevel == 8);
    camera->SetTorchStrengthLevel(8, current.Done());
    camera->EnableTorch(false);
    CHECK(current.Failed(CameraError::Kind::OperationCanceled) && !fake.request.torch && fake.request.torchStrengthLevel == 0);
    camera->EnableTorch(true);
    CHECK(fake.request.torchStrengthLevel == 8);
    camera->SetTorchStrengthLevel(10, current.Done());
    camera->SetPreviewSurface({}, {});
    CHECK(current.Failed(CameraError::Kind::OperationCanceled));
    camera->SetTorchStrengthLevel(4, current.Done());
    CHECK(current.Failed(CameraError::Kind::OperationCanceled));
    camera->SetPreviewSurface(preview, { 640, 480 });
    CHECK(fake.request.torchStrengthLevel == 4);
    camera->SetTorchStrengthLevel(11, current.Done());
    fake.acceptsOutputs = false;
    camera->SetPreviewSurface({ reinterpret_cast<void*>(3) }, { 640, 480 });
    CHECK(current.Failed(CameraError::Kind::OperationCanceled));
    fake.acceptsOutputs = true;
    camera->SetPreviewSurface(preview, { 640, 480 });
    camera->SetTorchStrengthLevel(15, current.Done());
    CHECK(!current.called);
    camera.reset();
    CHECK(current.Failed(CameraError::Kind::OperationCanceled));
    fake.callbacks.onResult({ .requestRevision = fake.request.revision, .requestTorchStrength = 15 });
    CHECK(current.Failed(CameraError::Kind::OperationCanceled));
}

TEST(CameraTorchStrengthUsesDefaultForScreenFlashAndAcceptsNewer3aRevision) {
    FakeCamera fake;
    fake.info.facing = LensFacing::Front;
    fake.info.defaultTorchStrengthLevel = 5;
    fake.info.maxTorchStrengthLevel = 15;
    fake.info.torchForScreenFlash3a = true;
    fake.Install();
    kiln::Function<void()> ready;
    Outcome strength;
    Camera camera("0", { .imageCapture = ImageCaptureOptions{ .flashMode = FlashMode::Screen, .screenFlash = {
        .apply = [&](std::int64_t, kiln::Function<void()> signal) { ready = std::move(signal); },
        .clear = [] {},
    } } });
    fake.callbacks.onOpened();
    camera.SetPreviewSurface({ reinterpret_cast<void*>(1) }, { 640, 480 });
    camera.SetTorchStrengthLevel(12);
    camera.EnableTorch(true);
    camera.TakePicture({}, {});
    CHECK(fake.request.torch && fake.request.torchStrengthLevel == 5 && camera.State().torchStrengthLevel == 12);
    if (!ready) return;
    ready();
    rt::Dispatcher::Main().RunPending();
    const auto screenRevision = fake.request.revision;
    camera.SetTorchStrengthLevel(14, strength.Done());
    CHECK(fake.request.revision > screenRevision && fake.request.torchStrengthLevel == 5);
    fake.callbacks.onResult({ .aeState = kAeStateConverged, .awbState = kAwbStateConverged, .requestRevision = screenRevision - 1 });
    CHECK(fake.captures.empty());
    fake.callbacks.onResult({ .aeState = kAeStateConverged, .awbState = kAwbStateConverged,
                              .requestRevision = fake.request.revision, .requestTorchStrength = 5 });
    CHECK(fake.captures.size() == 1 && !strength.called);
    if (fake.captures.empty()) return;
    CHECK(fake.captures.front().request.torchStrengthLevel == 5);
    fake.captures.front().done({ 0xff }, {});
    CHECK(fake.request.torchStrengthLevel == 14);
    fake.callbacks.onResult({ .requestRevision = fake.request.revision, .requestTorchStrength = 14 });
    CHECK(strength.Ok());
}

TEST(CameraScreenFlashWaitsForUiAndAwbAndRestoresAfterEveryShot) {
    FakeCamera fake;
    fake.info.facing = LensFacing::Front;
    fake.info.hasFlashUnit = false;
    fake.info.aeModes.push_back(5); // ON_EXTERNAL_FLASH
    fake.info.torchForScreenFlash3a = true; // External AE takes precedence over the workaround.
    fake.Install();
    auto& dispatcher = rt::Dispatcher::Main();
    std::vector<kiln::Function<void()>> ready;
    int cleared = 0, finished = 0;
    auto light = ScreenFlash{
        .apply = [&](std::int64_t deadline, kiln::Function<void()> done) {
            CHECK(deadline > 0);
            ready.push_back(std::move(done));
        },
        .clear = [&] { ++cleared; },
    };
    Camera camera("0", { .imageCapture = ImageCaptureOptions{ .flashMode = FlashMode::Screen, .screenFlash = light } });
    fake.callbacks.onOpened();
    const auto done = [&](ImageCaptureResult r) {
        CHECK(r.error == ImageCaptureResult::Error::None && cleared == finished + 1);
        ++finished;
    };
    camera.TakePicture({}, done);
    camera.TakePicture({}, done);
    CHECK(ready.size() == 1 && fake.triggers.empty() && fake.captures.empty());
    CHECK(fake.request.aeMode == 5 && !fake.request.torch && camera.State().torch == TorchState::Off);
    if (ready.empty()) return;
    ready[0](); ready[0]();
    dispatcher.RunPending();
    CHECK((fake.triggers == std::vector{ CameraTrigger::AePrecaptureStart }));
    fake.callbacks.onResult({ .aeState = kAeStateConverged, .awbState = kAwbStateConverged, .requestRevision = 0 });
    fake.callbacks.onResult({ .aeState = kAeStateConverged, .awbState = kAwbStateSearching, .requestRevision = fake.request.revision });
    CHECK(fake.captures.empty());
    fake.callbacks.onResult({ .aeState = kAeStateConverged, .awbState = kAwbStateConverged, .requestRevision = fake.request.revision });
    CHECK(fake.captures.size() == 1 && fake.captures.front().request.aeMode == 5);
    if (fake.captures.empty()) return;
    auto first = std::move(fake.captures.front()); fake.captures.pop_front();
    first.done({ 0xff }, {});
    CHECK(finished == 1 && cleared == 1 && ready.size() == 2);
    ready[0]();
    dispatcher.RunPending();
    CHECK(fake.triggers.size() == 2);
    dispatcher.AdvanceTimeBy(std::chrono::milliseconds(3000));
    dispatcher.RunPending();
    CHECK(fake.triggers.size() == 3);
    dispatcher.AdvanceTimeBy(std::chrono::milliseconds(2000));
    dispatcher.RunPending();
    CHECK(fake.captures.size() == 1);
    if (!fake.captures.empty()) fake.captures.front().done({ 0xff }, {});
    CHECK(finished == 2 && cleared == 2 && fake.request.aeMode == 1 && !fake.request.torch);
}

TEST(CameraScreenFlashValidatesFrontAndClearsOnPreviewRebindAndClose) {
    FakeCamera fake;
    fake.Install();
    kiln::Function<void()> late;
    int applies = 0, clears = 0, failed = 0;
    const ScreenFlash flash{ .apply = [&](std::int64_t, kiln::Function<void()> ready) { ++applies; late = std::move(ready); },
        .clear = [&] { ++clears; } };
    Camera back("0", { .imageCapture = ImageCaptureOptions{ .flashMode = FlashMode::Screen, .screenFlash = flash } });
    CHECK(back.State().error == CameraState::Error::StreamConfig && fake.opens == 0);
    fake.info.facing = LensFacing::Front;
    fake.info.hasFlashUnit = false;
    fake.info.torchForScreenFlash3a = true;
    auto front = std::make_unique<Camera>("0", CameraOptions{ .imageCapture = ImageCaptureOptions{} });
    fake.callbacks.onOpened();
    CHECK_THROWS(front->SetFlashMode(FlashMode::Screen));
    front->SetScreenFlash(flash);
    front->SetFlashMode(FlashMode::Screen);
    front->SetPreviewSurface({ reinterpret_cast<void*>(1) }, { 640, 480 });
    front->TakePicture({}, [&](auto r) { CHECK(r.error == ImageCaptureResult::Error::CaptureFailed); ++failed; });
    CHECK(applies == 1 && fake.request.torch && front->State().torch == TorchState::Off);
    front->SetPreviewSurface({}, {});
    CHECK(clears == 1 && failed == 1 && !fake.request.torch);
    if (late) late();
    rt::Dispatcher::Main().RunPending();
    CHECK(fake.triggers.empty() && fake.captures.empty());
    front->TakePicture({}, [&](auto r) { CHECK(r.error == ImageCaptureResult::Error::CameraClosed); ++failed; });
    front.reset();
    if (late) late();
    rt::Dispatcher::Main().RunPending();
    CHECK(applies == 2 && clears == 2 && failed == 2 && fake.triggers.empty());
}

TEST(CameraScreenFlashDisposesCaptureCallbacksOnUiThreadDuringReadinessRace) {
    FakeCamera fake;
    fake.info.facing = LensFacing::Front;
    fake.Install();
    auto& dispatcher = rt::Dispatcher::Main();
    kiln::Function<void()> ready;
    auto camera = std::make_unique<Camera>("0", CameraOptions{ .imageCapture = ImageCaptureOptions{
        .flashMode = FlashMode::Screen, .screenFlash = {
            .apply = [&](std::int64_t, kiln::Function<void()> signal) { ready = std::move(signal); },
            .clear = [] {},
        },
    } });
    fake.callbacks.onOpened();
    std::thread::id released;
    const auto main = std::this_thread::get_id();
    auto recorded = std::shared_ptr<int>(new int, [&](int* p) {
        delete p;
        released = std::this_thread::get_id();
    });
    camera->TakePictureWithCallbacks({}, { .onCaptureStarted = [owner = std::move(recorded)] {} });
    CHECK(bool(ready));
    if (!ready) { camera.reset(); return; }
    // Hold the worker inside PostFromAnyThread while the UI closes the camera. The ready
    // signal must not own capture callbacks, which can hold UI-thread-only data.
    std::binary_semaphore queued{ 0 }, proceed{ 0 };
    dispatcher.SetRemoteWake([&] { queued.release(); proceed.acquire(); });
    std::thread worker([&] { ready(); });
    CHECK(queued.try_acquire_for(std::chrono::seconds(2)));
    camera.reset();
    proceed.release();
    worker.join();
    dispatcher.SetRemoteWake({});
    dispatcher.RunPending();
    CHECK(released == main);
    CHECK(fake.captures.empty());
}

TEST(CameraRawSelectsDeclaredOutputsAndReturnsBothFormatsFromOneShot) {
    struct Reset { ~Reset() { SetCameraHost({}); } } reset;
    CameraHost::Callbacks session;
    CameraHost::RawCallbacks shot;
    CameraOutputs outputs;
    int opens = 0, ordinary = 0, captures = 0, closes = 0;
    bool accepts = true;
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{
            { .id = "dual", .jpegSizes = { { 1600, 1200 } }, .rawSizes = { { 2048, 1536 } }, .rawJpegAvailable = true },
            { .id = "raw-only", .jpegSizes = { { 1600, 1200 } }, .rawSizes = { { 2048, 1536 } } },
            { .id = "jpeg-only", .jpegSizes = { { 1600, 1200 } } },
        }; },
        .open = [&](const std::string&, CameraHost::Callbacks) { return std::uint64_t(++ordinary); },
        .configure = [&](std::uint64_t, const CameraOutputs& o, const CameraRequest&) { outputs = o; return accepts; },
        .close = [&](std::uint64_t) { ++closes; },
        .openRaw = [&](const std::string&, CameraHost::Callbacks c) { session = std::move(c); return std::uint64_t(++opens); },
        .captureRaw = [&](std::uint64_t, const CameraRequest&, int, int, CameraHost::RawCallbacks callbacks) {
            shot = std::move(callbacks);
            ++captures;
        },
    });
    const auto raw = ImageCaptureOptions{ .outputFormat = ImageCaptureFormat::Raw };
    const auto both = ImageCaptureOptions{ .outputFormat = ImageCaptureFormat::RawJpeg };
    const std::vector<std::uint8_t> dng{ 'I', 'I', 42, 0 }, jpeg{ 255, 216, 255, 217 };
    {
        Camera camera("raw-only", { .imageCapture = raw });
        session.onOpened();
        CHECK((outputs.rawSize == ui::IntSize{ 2048, 1536 } && outputs.jpegSize.width == 0));
        int done = 0;
        camera.TakePicture({}, [&](auto r) {
            CHECK(r.error == ImageCaptureResult::Error::None && r.format == ImageCaptureFormat::Raw && r.jpeg.empty() && r.dng == dng);
            ++done;
        });
        CHECK(bool(shot.onFinished));
        if (shot.onFinished) shot.onFinished(dng, {}, {});
        CHECK(done == 1);
    }
    {
        Camera camera("dual", { .imageCapture = both });
        session.onOpened();
        CHECK((outputs.rawSize == ui::IntSize{ 2048, 1536 } && outputs.jpegSize == ui::IntSize{ 1600, 1200 }));
        int started = 0, done = 0;
        camera.TakePictureWithCallbacks({}, { .onCaptureStarted = [&] { ++started; }, .onFinished = [&](auto r) {
            CHECK(started == 1 && r.error == ImageCaptureResult::Error::None && r.format == ImageCaptureFormat::RawJpeg);
            CHECK(r.dng == dng && r.jpeg == jpeg);
            ++done;
        } });
        CHECK(bool(shot.onStarted) && bool(shot.onFinished));
        if (shot.onStarted && shot.onFinished) {
            shot.onStarted(); shot.onStarted();
            shot.onFinished(dng, jpeg, {}); shot.onFinished(dng, jpeg, {});
        }
        CHECK(done == 1);
        camera.TakePicture({ .file = "same", .rawFile = "same" }, [&](auto r) { CHECK(r.error == ImageCaptureResult::Error::FileIo); });
        const auto dir = kiln::test::MakeTempDir("kiln-raw");
        CHECK(!dir.empty());
        if (!dir.empty()) {
            const auto rawPath = dir + "/capture.dng";
            const auto jpegPath = rawPath + ".tmp"; // Would collide with the second output's old staging name.
            camera.TakePicture({ .file = jpegPath, .rawFile = rawPath }, [&](auto r) {
                CHECK(r.error == ImageCaptureResult::Error::None && r.savedUri == jpegPath && r.savedRawUri == rawPath);
            });
            if (shot.onFinished) shot.onFinished(dng, jpeg, {});
            const auto read = [](const auto& path) {
                std::ifstream in(path, std::ios::binary);
                return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), {});
            };
            CHECK(captures == 3 && read(rawPath) == dng && read(jpegPath) == jpeg);
        }
    }
    Camera absent("jpeg-only", { .imageCapture = raw });
    Camera disallowed("raw-only", { .imageCapture = both });
    CHECK(absent.State().error == CameraState::Error::StreamConfig && disallowed.State().error == CameraState::Error::StreamConfig);
    CHECK(opens == 2 && ordinary == 0 && closes == 2);
    accepts = false;
    Camera failed("dual", { .imageCapture = both });
    session.onOpened();
    CHECK(failed.State().type == CameraState::Type::Closed && failed.State().error == CameraState::Error::StreamConfig && closes == 3);
}

TEST(CameraExtensionStillFormatUsesDeclaredBuffersWithoutDowngradingHdr) {
    struct Reset { ~Reset() { SetCameraHost({}); SetCameraExtensionQuery({}); } } reset;
    SetCameraExtensionQuery([](std::string_view, ExtensionMode mode) {
        return CameraExtensionCapabilities{
            .previewSizes = { { 640, 480 } },
            .jpegSizes = mode == ExtensionMode::Night ? std::vector<ui::IntSize>{} : std::vector<ui::IntSize>{ { 640, 480 } },
            .yuvSizes = { { 1280, 960 } },
            .jpegRSizes = mode == ExtensionMode::Hdr ? std::vector<ui::IntSize>{ { 1920, 1440 } } : std::vector<ui::IntSize>{},
        };
    });
    CameraHost::Callbacks session;
    CameraOutputs configured;
    int opens = 0, ordinary = 0;
    const std::vector<std::uint8_t> bytesAsDelivered{ 0xFF, 0xD8, 7, 8, 0xFF, 0xD9 };
    SetCameraHost({
        .open = [&](const std::string&, CameraHost::Callbacks) { ++ordinary; return std::uint64_t(1); },
        .configure = [&](std::uint64_t, const CameraOutputs& outputs, const CameraRequest&) { configured = outputs; return true; },
        .openExtension = [&](const std::string&, ExtensionMode, CameraHost::Callbacks callbacks) {
            session = std::move(callbacks);
            ++opens;
            return std::uint64_t(50);
        },
        .captureExtension = [&](std::uint64_t, const CameraRequest&, int, int, auto callbacks) { callbacks.onJpeg(bytesAsDelivered, {}); },
    });
    const auto jpeg = ImageCaptureFormat::Jpeg, hdr = ImageCaptureFormat::JpegUltraHdr;
    struct Choice { ExtensionMode extension; ImageCaptureFormat output; StillBufferFormat input; ui::IntSize size; };
    for (auto c : { Choice{ ExtensionMode::Hdr, jpeg, StillBufferFormat::Jpeg, { 640, 480 } },
                    Choice{ ExtensionMode::Night, jpeg, StillBufferFormat::Yuv420, { 1280, 960 } },
                    Choice{ ExtensionMode::Hdr, hdr, StillBufferFormat::JpegR, { 1920, 1440 } } }) {
        Camera camera("back", { .imageCapture = ImageCaptureOptions{ .outputFormat = c.output }, .extensionMode = c.extension });
        session.onOpened();
        CHECK(configured.jpegSize == c.size && configured.stillBufferFormat == c.input);
        camera.TakePicture({}, [&](auto result) {
            CHECK(result.error == ImageCaptureResult::Error::None && result.format == c.output && result.jpeg == bytesAsDelivered);
        });
    }
    Camera yuvHdr("back", { .imageCapture = ImageCaptureOptions{ .outputFormat = hdr }, .extensionMode = ExtensionMode::Night });
    Camera normalHdr("back", { .imageCapture = ImageCaptureOptions{ .outputFormat = hdr } });
    CHECK(yuvHdr.State().type == CameraState::Type::Closed && yuvHdr.State().error == CameraState::Error::StreamConfig);
    CHECK(normalHdr.State().type == CameraState::Type::Closed && normalHdr.State().error == CameraState::Error::StreamConfig);
    CHECK(opens == 3 && ordinary == 0);
}

TEST(CameraExtensionViewPortKeepsDeclaredStillRasterAndHiddenPreview) {
    struct Reset { ~Reset() { SetCameraHost({}); SetCameraExtensionQuery({}); } } reset;
    SetCameraExtensionQuery([](auto, ExtensionMode mode) {
        return CameraExtensionCapabilities{
            .previewSizes={{640,480}},
            .jpegSizes=mode == ExtensionMode::Night ? std::vector<ui::IntSize>{} : std::vector<ui::IntSize>{{640,480}},
            .yuvSizes={{1280,960}},
            .jpegRSizes={{1920,1440}},
        };
    });
    CameraHost::Callbacks device;
    CameraOutputs requested;
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{{.id="0",.sensorOrientation=90,.activeArray={0,0,4000,3000}}}; },
        .configure = [&](auto,const CameraOutputs& output,const auto&) { requested=output;return true; },
        .close = [](auto) {},
        .openExtension = [&](auto, auto, auto callbacks) { device=std::move(callbacks);return std::uint64_t(5); },
        .captureExtension = [&](auto, const CameraRequest&, int, int rotation, CameraHost::StillCallbacks shot) {
            CHECK(rotation == 0);
            const auto [w,h]=requested.jpegSize;
            shot.onJpeg({0xff,0xd8, 0xff,0xc0, 0,8, 8,std::uint8_t(h>>8),std::uint8_t(h),
                std::uint8_t(w>>8),std::uint8_t(w),0, 0xff,0xd9},{});
        },
        .encodeJpeg = [](const gfx::ImageBitmap&,int) { return std::vector<std::uint8_t>{}; },
        .cropUltraHdrJpeg = [](auto,auto,int) { return std::vector<std::uint8_t>{}; },
    });
    for (const auto source : {StillBufferFormat::Jpeg,StillBufferFormat::Yuv420,StillBufferFormat::JpegR}) {
        const auto mode=source == StillBufferFormat::Yuv420 ? ExtensionMode::Night : ExtensionMode::Hdr;
        const auto format=source == StillBufferFormat::JpegR ? ImageCaptureFormat::JpegUltraHdr : ImageCaptureFormat::Jpeg;
        Camera camera("0",{.imageCapture=ImageCaptureOptions{.outputFormat=format}, .extensionMode=mode,
            .viewPort=CameraViewPort{.aspectRatio={1,1},.targetRotationDegrees=90}});
        CHECK(device.onOpened);
        if (!device.onOpened) return;
        device.onOpened();
        CHECK((!requested.preview.nativeWindow && requested.extensionPreviewFallbackSize == ui::IntSize{640,480} &&
            requested.stillBufferFormat == source));
        std::optional<ImageCaptureResult> image;
        camera.TakePicture({},[&](auto result){image=std::move(result);},90);
        const auto [w,h]=requested.jpegSize;
        CHECK((image && image->error==ImageCaptureResult::Error::None && image->format==format && image->rotationDegrees==0 &&
            image->cropRect==ui::IntRect{(w-h)/2,0,(w+h)/2,h} && image->jpeg.size()==14));
        device={};
    }
}

TEST(CameraExtensionPairsStandaloneUseCasesWithDeclaredOutputs) {
    struct Reset { ~Reset() { SetCameraHost({}); SetCameraExtensionQuery({}); } } reset;
    CameraExtensionCapabilities caps{ .previewSizes = { { 640, 480 }, { 1280, 960 } }, .yuvSizes = { { 1600, 1200 } } };
    SetCameraExtensionQuery([&](std::string_view, ExtensionMode) { return caps; });
    CameraHost::Callbacks session;
    CameraOutputs configured;
    int opened = 0, closed = 0, configuredCount = 0;
    SetCameraHost({
        .configure = [&](std::uint64_t, const CameraOutputs& outputs, const CameraRequest&) {
            configured = outputs;
            ++configuredCount;
            return true;
        },
        .close = [&](std::uint64_t id) { CHECK(id == 42); ++closed; },
        .openExtension = [&](const std::string&, ExtensionMode, CameraHost::Callbacks callbacks) {
            session = std::move(callbacks);
            ++opened;
            return std::uint64_t(42);
        },
    });
    const CameraOptions preview{ .extensionMode = ExtensionMode::Hdr };
    {
        Camera camera("extension", preview);
        session.onOpened();
        CHECK((camera.State().type == CameraState::Type::Open && configuredCount == 1 &&
               configured.extensionPreviewFallbackSize == ui::IntSize{ 1280, 960 } && !configured.preview.nativeWindow));
        CHECK((configured.jpegSize == ui::IntSize{ 1600, 1200 } && configured.stillBufferFormat == StillBufferFormat::Yuv420));
        camera.TakePicture({}, [](const auto& r) { CHECK(r.error == ImageCaptureResult::Error::InvalidCamera); });
        int window = 0;
        camera.SetPreviewSurface({ &window }, { 640, 480 });
        CHECK(configuredCount == 2 && configured.preview.nativeWindow == &window);
        camera.SetPreviewSurface({}, {});
        CHECK((configuredCount == 3 && !configured.preview.nativeWindow && configured.extensionPreviewFallbackSize == ui::IntSize{ 1280, 960 }));
    }
    CHECK(opened == 1 && closed == 1);
    caps.yuvSizes.clear();
    Camera noStill("extension", preview);
    CHECK(noStill.State().error == CameraState::Error::StreamConfig && opened == 1);
    caps.jpegSizes = { { 640, 480 } };
    caps.previewSizes.clear();
    Camera noPreview("extension", { .imageCapture = ImageCaptureOptions{}, .extensionMode = ExtensionMode::Hdr });
    CHECK(noPreview.State().error == CameraState::Error::StreamConfig && opened == 1);
}

TEST(CameraExtensionHiddenPreviewCompletesControlsFromActualResults) {
    struct Reset { ~Reset() { SetCameraHost({}); SetCameraExtensionQuery({}); } } reset;
    SetCameraExtensionQuery([](std::string_view, ExtensionMode) {
        return CameraExtensionCapabilities{ .previewSizes = { { 1280, 960 } }, .jpegSizes = { { 640, 480 } },
                                            .controls = { .zoomRatio = true, .exposureCompensation = true } };
    });
    CameraHost::Callbacks session;
    CameraRequest latest;
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{ { .id = "back", .maxZoomRatio = 4, .zoomRatioControl = true,
            .exposureCompensationMin = -3, .exposureCompensationMax = 3 } }; },
        .configure = [](std::uint64_t, const CameraOutputs& o, const CameraRequest&) {
            CHECK((!o.preview.nativeWindow && o.extensionPreviewFallbackSize == ui::IntSize{ 1280, 960 }));
            return true;
        },
        .setRequest = [&](std::uint64_t, const CameraRequest& r) { latest = r; },
        .openExtension = [&](const std::string&, ExtensionMode, CameraHost::Callbacks callbacks) {
            session = std::move(callbacks);
            return std::uint64_t(51);
        },
        .captureExtension = [&](std::uint64_t, const CameraRequest& r, int, int, auto callbacks) {
            CHECK(r.revision == latest.revision && r.zoomRatio == 2 && r.aeCompensation == 1);
            session.onResult({ .aeState = -1, .requestRevision = r.revision, .exposureCompensation = 1 });
            callbacks.onJpeg({ 0xFF }, {});
        },
    });
    int completed = 0;
    Camera camera("back", { .imageCapture = ImageCaptureOptions{}, .extensionMode = ExtensionMode::Hdr });
    session.onOpened();
    camera.SetZoomRatio(2, [&](auto e) { CHECK(!e); ++completed; });
    const auto prior = latest.revision;
    camera.SetExposureCompensationIndex(1, [&](auto e) { CHECK(!e); ++completed; });
    session.onResult({ .aeState = kAeStateConverged, .requestRevision = prior, .exposureCompensation = 1 });
    CHECK(completed == 0);
    session.onResult({ .aeState = kAeStateSearching, .requestRevision = latest.revision, .exposureCompensation = 1 });
    CHECK(completed == 1); // matching hidden repeating frame reaches zoom, but AE is not converged
    camera.TakePicture({}, [&](auto r) { CHECK(r.error == ImageCaptureResult::Error::None); });
    CHECK(completed == 2);
}

TEST(CameraConcurrentDiscoveryUsesDeclaredAvailablePairs) {
    struct Reset { ~Reset() { SetCameraHost({}); SetConcurrentCameraQuery({}); } } reset;
    CHECK(AvailableConcurrentCameraInfos().empty());
    std::vector<CameraInfo> available{ { .id = "back" }, { .id = "front", .facing = LensFacing::Front }, { .id = "external", .facing = LensFacing::External } };
    int queries = 0;
    SetCameraHost({ .cameras = [&] { return available; } });
    SetConcurrentCameraQuery([&] {
        ++queries;
        return std::vector<std::vector<std::string>>{ { "front", "back" }, { "back", "front" },
            { "external", "front" }, { "back", "back" }, { "back", "gone" }, {}, { "back" },
            { "front", "back", "external" }, { "", "external" } };
    });
    const auto groups = AvailableConcurrentCameraInfos();
    CHECK((groups == std::vector<ConcurrentCameraInfo>{ { available[0], available[1] }, { available[2], available[1] } }));
    CHECK(queries == 1);
    available.erase(available.begin() + 1);
    CHECK(AvailableConcurrentCameraInfos().empty() && queries == 2);
}

TEST(CameraConcurrentCompositionSharesOneRecorderAndClosesBothProducers) {
    struct Reset { ~Reset() { SetCameraHost({}); SetConcurrentCameraQuery({}); } } reset;
    SetConcurrentCameraQuery([] { return std::vector<std::vector<std::string>>{ { "0", "1" } }; });
    std::vector<int> released;
    std::array<int, 3> windows{};
    struct Compositor : media::detail::CameraCompositor {
        std::vector<int>& released;
        std::array<int, 3>& windows;
        int updates = 0;
        media::detail::CameraLayerTransforms previewTransforms;
        ui::PlatformSurface preview;
        Compositor(std::vector<int>& r, std::array<int, 3>& w) : released(r), windows(w) {}
        ui::PlatformSurface Input(int i) const override { return { &windows[i] }; }
        bool SetPreview(ui::PlatformSurface s, const media::detail::CameraLayerTransforms& t) override {
            preview = s; previewTransforms = t; return true;
        }
        bool SetEncoder(ui::PlatformSurface, const media::detail::CameraLayerTransforms&) override { return true; }
        bool SetComposition(std::span<const CameraCompositionSettings> settings) override {
            ++updates; return settings.size() == 2;
        }
        void Close() override { released.push_back(3); }
    };
    auto compositor = std::make_shared<Compositor>(released, windows);
    std::array<CameraHost::Callbacks, 2> callbacks;
    std::vector<std::uint64_t> configured;
    std::array<std::shared_ptr<void>, 2> producerLeases;
    std::optional<RecordingConfig> recording;
    kiln::Function<void()> compositorFailed;
    int opens = 0;
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{
            { .id = "0", .facing = LensFacing::Back, .sensorOrientation = 90, .previewSizes = {{640,480}}, .activeArray={0,0,4000,3000} },
            { .id = "1", .facing = LensFacing::Front, .sensorOrientation = 270, .previewSizes = { { 640, 480 } } },
        }; },
        .open = [&](const std::string& id, CameraHost::Callbacks c) {
            const int slot = id == "0" ? 0 : 1;
            callbacks[slot] = std::move(c);
            ++opens;
            return std::uint64_t(slot + 1);
        },
        .configure = [&](std::uint64_t id, const CameraOutputs& outputs, const CameraRequest&) {
            CHECK(outputs.preview.nativeWindow == &windows[id - 1] && outputs.concurrentLease);
            producerLeases[id - 1] = outputs.concurrentLease;
            configured.push_back(id);
            return true;
        },
        .close = [&](std::uint64_t id) { released.push_back(int(id)); },
        .startRecording = [&](std::uint64_t id, const RecordingConfig& config, RecordingCallbacks) {
            CHECK(id == 2);
            recording = config;
            return std::uint64_t(4);
        },
        .stopRecording = [&](std::uint64_t id) { released.push_back(int(id)); },
        .createCompositor = [&](std::span<const ui::IntSize> sizes, kiln::Function<void()> error) {
            CHECK((sizes.size() == 2 && sizes[0] == ui::IntSize{ 640, 480 } && sizes[1] == sizes[0]));
            compositorFailed = std::move(error);
            return compositor;
        },
        .selectRecordingCrop = [](auto type, ui::IntSize desired, ui::IntSize maximum, int rate) {
            CHECK((type == "video/avc" && desired == ui::IntSize{320,640} && maximum == ui::IntSize{480,640} && rate == 30));
            return CameraHost::RecordingCropEncoder{"viewport.avc",{320,638}};
        },
    });
    ConcurrentCompositionOptions settings;
    settings.layers[1].alpha = -1;
    CHECK(!ConcurrentCameraComposition::Open({ "0", "1" }, settings) && opens == 0);
    settings.layers[1] = { .scaleX = -.5f, .scaleY = .5f, .zOrder = 1 };
    settings.viewPort = CameraViewPort{.aspectRatio={2,1},.targetRotationDegrees=90};
    auto pair = ConcurrentCameraComposition::Open({ "0", "1" }, settings);
    CHECK(pair && opens == 2 && compositor->updates == 1);
    if (!pair) return;
    callbacks[0].onOpened();
    CHECK(configured.empty());
    callbacks[1].onOpened();
    CHECK((configured == std::vector<std::uint64_t>{ 1, 2 } && pair->State().type == CameraState::Type::Open));
    CHECK((pair->PreviewSize() == ui::IntSize{320,640}));
    CHECK(pair->SetPreviewSurface({ &windows[2] }, 90) && compositor->preview.nativeWindow == &windows[2]);
    CHECK((compositor->previewTransforms == media::detail::CameraLayerTransforms{{
        {.rotation=0,.mirror=false,.sensorCrop={0,80,640,400},.outputRaster={640,320}},
        {.rotation=0,.mirror=true,.sensorCrop={0,80,640,400}}
    }}));
    settings.layers[1].offsetX = .4f;
    CHECK(pair->SetCompositionSettings(settings.layers) && compositor->updates == 2);
    auto video = pair->StartRecording(FileOutputOptions{ .file = "shared.mp4" }, {}, {});
    CHECK(video.Active() && recording && recording->compositor == compositor);
    if (!recording || !compositorFailed) return;
    CHECK((recording->size == ui::IntSize{320,638} && recording->orientationHint == 0 && recording->viewportEncoder == "viewport.avc"));
    CHECK((recording->encoderTransforms == media::detail::CameraLayerTransforms{{
        {.rotation=90,.mirror=false,.sensorCrop={1,80,639,400},.outputRaster={320,638}},
        {.rotation=270,.mirror=false,.sensorCrop={1,80,639,400}}
    }}));
    CHECK(configured.size() == 2);
    compositorFailed();
    CHECK((released == std::vector<int>{ 1, 2, 4 } && pair->State().error == CameraState::Error::StreamConfig));
    CHECK(!compositor->preview.nativeWindow);
    pair.reset();
    producerLeases[1].reset();
    CHECK(released.size() == 3);
    producerLeases[0].reset();
    CHECK((released == std::vector<int>{ 1, 2, 4, 3 }));
}

// Another input opens another mix after the first is closed. The preview of the first lets go of its window
// without it, and the second gets a window of its own.
TEST(CameraMixPreviewFollowsAReplacedMix) {
    struct Reset { ~Reset() { SetCameraHost({}); SetConcurrentCameraQuery({}); } } reset;
    struct Stage final : media::detail::CameraCompositor {
        int window = 0;
        void* preview = nullptr;
        ui::PlatformSurface Input(int) const override { return { const_cast<int*>(&window) }; }
        bool SetPreview(ui::PlatformSurface s, const media::detail::CameraLayerTransforms&) override { preview = s.nativeWindow; return true; }
        bool SetEncoder(ui::PlatformSurface, const media::detail::CameraLayerTransforms&) override { return true; }
        bool SetComposition(std::span<const CameraCompositionSettings>) override { return true; }
        void Close() override {}
    };
    std::vector<std::shared_ptr<Stage>> stages;
    SetConcurrentCameraQuery([] { return std::vector<std::vector<std::string>>{ { "0", "1" } }; });
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{
            { .id = "0", .facing = LensFacing::Back, .sensorOrientation = 90, .previewSizes = { { 640, 480 } } },
            { .id = "1", .facing = LensFacing::Front, .sensorOrientation = 270, .previewSizes = { { 640, 480 } } },
        }; },
        .open = [](const std::string& id, CameraHost::Callbacks) { return std::uint64_t(id == "0" ? 1 : 2); },
        .configure = [](std::uint64_t, const CameraOutputs&, const CameraRequest&) { return true; },
        .close = [](std::uint64_t) {},
        .createCompositor = [&](std::span<const ui::IntSize>, kiln::Function<void()>) { return stages.emplace_back(std::make_shared<Stage>()); },
    });
    std::vector<int> made, released;
    rt::State<int> input{ 0 };
    kiln::test::ComposeUiTest rule({ .windowSize = { 400, 800 } });
    ui::ExternalSurfaceHost surfaces;
    surfaces.create = [&](int id, const ui::ExternalSurfaceConfig&) { made.push_back(id); };
    surfaces.update = [](int, const ui::ExternalSurfaceConfig&) {};
    surfaces.release = [&](int id) { released.push_back(id); };
    rule.Owner().SetExternalSurfaceHost(surfaces);
    rule.SetContent([&] {
        rt::Composition::Current()->Provide(ui::LocalOwner, &rule.Owner(), [&] {
            auto* mix = kiln_remember_camera_mix(KILN_HERE, "0", "1", nullptr, kiln_key_i64(input.Get()));
            kiln_camera_mix_viewfinder(KILN_HERE, nullptr, mix);
        });
    });
    std::array<int, 3> windows{};
    for (int i = 0; i < 3; ++i) {
        input.Set(i);
        rule.WaitForIdle();
        CHECK_EQ(stages.size(), std::size_t(i + 1));
        CHECK_EQ(made.size(), std::size_t(i + 1));
        CHECK_EQ(released.size(), std::size_t(i));
        if (stages.size() != std::size_t(i + 1) || made.size() != stages.size()) return;
        rule.Owner().DispatchExternalSurfaceCreated(made.back(), ui::PlatformSurface{ &windows[i] }, 400, 300);
        rule.WaitForIdle();
        CHECK(stages.back()->preview == &windows[i]);
    }
}

// The cameras of a screen that goes are let go after the next one is composed, or after its exit
// animation: what the next one asked for opens then.
TEST(CameraScreensWithOneAndTwoCamerasFollowEachOther) {
    struct Reset { ~Reset() { SetCameraHost({}); SetConcurrentCameraQuery({}); } } reset;
    struct Stage final : media::detail::CameraCompositor {
        int window = 0;
        ui::PlatformSurface Input(int) const override { return { const_cast<int*>(&window) }; }
        bool SetPreview(ui::PlatformSurface, const media::detail::CameraLayerTransforms&) override { return true; }
        bool SetEncoder(ui::PlatformSurface, const media::detail::CameraLayerTransforms&) override { return true; }
        bool SetComposition(std::span<const CameraCompositionSettings>) override { return true; }
        void Close() override {}
    };
    SetConcurrentCameraQuery([] { return std::vector<std::vector<std::string>>{ { "0", "1" } }; });
    int opened = 0, closed = 0;
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{
            { .id = "0", .facing = LensFacing::Back, .sensorOrientation = 90, .previewSizes = { { 640, 480 } } },
            { .id = "1", .facing = LensFacing::Front, .sensorOrientation = 270, .previewSizes = { { 640, 480 } } },
        }; },
        .open = [&](const std::string&, CameraHost::Callbacks) { return std::uint64_t(++opened); },
        .configure = [](std::uint64_t, const CameraOutputs&, const CameraRequest&) { return true; },
        .close = [&](std::uint64_t) { ++closed; },
        .createCompositor = [&](std::span<const ui::IntSize>, kiln::Function<void()>) { return std::make_shared<Stage>(); },
    });
    enum { None, One, Pair, Mix };
    rt::State<int> screen{ None }, leaving{ None };
    std::array<std::string, 4> error;
    int composed = 0;
    kiln::test::ComposeUiTest rule({ .windowSize = { 400, 800 } });
    rule.SetContent([&] {
        for (int s : { One, Pair, Mix }) {
            if (screen.Get() != s && leaving.Get() != s) continue;
            rt::Composition::Current()->Section([&, s] {
                ++composed;
                if (s == One) error[s] = foundation::capture::RememberCamera("0").Status().errorMessage;
                if (s == Pair) error[s] = foundation::capture::RememberCameraPair("0", {}, "1", {}).Error();
                if (s == Mix) error[s] = foundation::capture::RememberCameraMix("0", "1", {}).Error();
            }, s);
        }
    });
    int from = None;
    for (int to : { One, Pair, Mix, Pair, One, Mix, One }) {
        for (bool animated : { false, true }) {
            if (animated && from == None) continue;
            if (animated) {           // there and back, with both screens there for a while
                leaving.Set(to);
                screen.Set(from);
                rule.WaitForIdle();
                CHECK(!error[from].empty());
                const int before = composed;
                rule.WaitForIdle();
                CHECK_EQ(composed, before);
                leaving.Set(None);
            } else {
                screen.Set(to);
            }
            rule.WaitForIdle();
            CHECK_EQ(error[animated ? from : to], std::string());
            CHECK_EQ(opened - closed, (animated ? from : to) == One ? 1 : 2);
        }
        screen.Set(to);
        rule.WaitForIdle();
        CHECK_EQ(error[to], std::string());
        from = to;
    }
    screen.Set(None);
    rule.WaitForIdle();
    CHECK_EQ(opened, closed);
}

TEST(CameraConcurrentEffectsRouteOnlyTheirTargetWithSingleRotation) {
    struct Reset { ~Reset() { SetCameraHost({}); SetConcurrentCameraQuery({}); } } reset;
    SetConcurrentCameraQuery([] { return std::vector<std::vector<std::string>>{{"0", "1"}}; });
    using enum CameraEffectTargets;
    using Transforms = media::detail::CameraLayerTransforms;
    struct Stage final : media::detail::CameraCompositor {
        int windows[2]{}, closes = 0, timestamped = 0;
        ui::PlatformSurface preview, encoder;
        Transforms previewTransforms, encoderTransforms;
        ui::PlatformSurface Input(int i) const override { return {const_cast<int*>(&windows[i])}; }
        bool SetPreview(ui::PlatformSurface s, const Transforms& t) override { preview = s; previewTransforms = t; return true; }
        bool SetTimestampedPreview(ui::PlatformSurface s, const Transforms& t) override { ++timestamped; return SetPreview(s, t); }
        bool SetEncoder(ui::PlatformSurface s, const Transforms& t) override { encoder = s; encoderTransforms = t; return true; }
        bool SetComposition(std::span<const CameraCompositionSettings>) override { return true; }
        void Close() override { ++closes; }
    };
    struct Effect final : SurfaceProcessor {
        int inputs[3]{}, started = 0, stopped = 0;
        std::vector<Stream> streams;
        ui::PlatformSurface Start(const Stream& s) override { streams.push_back(s); return {&inputs[started++]}; }
        void Stop(const Stream&) override { ++stopped; }
    };
    int view = 0, codec = 0;
    std::vector<std::shared_ptr<Stage>> stages;
    std::array<CameraHost::Callbacks, 2> callbacks;
    std::shared_ptr<media::detail::CameraCompositor> recordingStage;
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{
            {.id="0", .sensorOrientation=90, .previewSizes={{640,480}}},
            {.id="1", .facing=LensFacing::Front, .sensorOrientation=270, .previewSizes={{640,480}}},
        }; },
        .open = [&](const std::string& id, auto cb) {
            const int i = id == "0" ? 0 : 1;
            callbacks[i] = std::move(cb);
            return std::uint64_t(i+1);
        },
        .configure = [&](auto handle, const CameraOutputs& outputs, const auto&) {
            CHECK(outputs.preview == stages[0]->Input(int(handle)-1));
            return true;
        },
        .close = [](auto) {},
        .startRecording = [&](auto, const RecordingConfig& config, auto) {
            recordingStage = config.compositor;
            CHECK(recordingStage && recordingStage->SetEncoder({&codec}, config.encoderTransforms));
            return std::uint64_t(10);
        },
        .stopRecording = [&](auto) { CHECK(recordingStage->SetEncoder({}, {})); },
        .createCompositor = [&](std::span<const ui::IntSize> sizes, auto) {
            CHECK(sizes.size() == (stages.empty() ? 2u : 1u));
            return stages.emplace_back(std::make_shared<Stage>());
        },
    });
    auto forPreview = std::make_shared<Effect>();
    auto forVideo = std::make_shared<Effect>();
    ConcurrentCompositionOptions options{ .effects = {
        std::make_shared<CameraEffect>(CameraEffect{.targets = Preview, .surfaceProcessor = forPreview}),
        std::make_shared<CameraEffect>(CameraEffect{.targets = VideoCapture, .surfaceProcessor = forVideo}),
    } };
    auto pair = ConcurrentCameraComposition::Open({"0", "1"}, options);
    CHECK(pair && stages.size() == 1);
    if (!pair) return;
    callbacks[0].onOpened();
    callbacks[1].onOpened();
    CHECK(pair->SetPreviewSurface({&view}, 90));
    CHECK(stages.size() == 2 && forPreview->started == 1 && forVideo->started == 0);
    CHECK((forPreview->streams[0].size == ui::IntSize{640,480} && forPreview->streams[0].targets == Preview));
    CHECK((stages[0]->preview.nativeWindow == &forPreview->inputs[0] && stages[0]->timestamped == 1 && stages[0]->previewTransforms[1].mirror));
    CHECK((stages[1]->preview.nativeWindow == &view && stages[1]->previewTransforms == Transforms{}));
    auto recording = pair->StartRecording(FileOutputOptions{.file = "dual-effect.mp4"}, {}, {});
    CHECK(recording.Active() && stages.size() == 3 && forVideo->started == 1);
    CHECK((forVideo->streams[0].size == ui::IntSize{480,640} && forVideo->streams[0].targets == VideoCapture));
    CHECK((stages[0]->encoder.nativeWindow == &forVideo->inputs[0] && stages[0]->encoderTransforms[1].rotation == 270));
    CHECK((stages[2]->encoder.nativeWindow == &codec && stages[2]->encoderTransforms == Transforms{}));
    CHECK(pair->SetPreviewSurface({&view}, 0) && stages.size() == 4);
    CHECK((forPreview->streams[1].size == ui::IntSize{480,640} && !stages[1]->preview.nativeWindow && forPreview->stopped == 1));
    CHECK(forVideo->stopped == 0 && stages[2]->encoder.nativeWindow == &codec);
    recording.Stop();
    CHECK(forVideo->stopped == 1 && !stages[0]->encoder.nativeWindow && stages[3]->preview.nativeWindow == &view);
    pair.reset();
    CHECK(stages[0]->closes == 1 && forPreview->stopped == 2 && forVideo->stopped == 1);
}

TEST(CameraConcurrentGroupWaitsForBothDevicesAndClosesTogether) {
    struct Reset { ~Reset() { SetCameraHost({}); SetConcurrentCameraQuery({}); } } reset;
    SetConcurrentCameraQuery([] { return std::vector<std::vector<std::string>>{ { "0", "1" } }; });
    std::array<CameraHost::Callbacks, 2> callbacks;
    std::vector<int> opens, configures, closes;
    bool rejectSecond = false;
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{{.id="0",.jpegSizes={{640,480}},.activeArray={0,0,640,480}},
                                                      {.id="1",.jpegSizes={{1280,960}},.activeArray={0,0,1280,960}}}; },
        .open = [&](const std::string& id, CameraHost::Callbacks c) {
            const int i = id == "0" ? 0 : 1;
            callbacks[i] = std::move(c);
            opens.push_back(i);
            return std::uint64_t(i + 1);
        },
        .configure = [&](std::uint64_t id, const CameraOutputs& outputs, const CameraRequest&) {
            configures.push_back(int(id - 1));
            CHECK(outputs.jpegSize.width == (id == 1 ? 640 : 1280));
            return !(rejectSecond && id == 1);
        },
        .capture = [](auto id, const CameraRequest&, int, int, auto done) {
            const int w=id==1?640:1280, h=id==1?480:960;
            done({0xff,0xd8, 0xff,0xc0, 0,8, 8,std::uint8_t(h>>8),std::uint8_t(h),
                  std::uint8_t(w>>8),std::uint8_t(w),0, 0xff,0xd9},{});
        },
        .close = [&](std::uint64_t id) { closes.push_back(int(id - 1)); },
        .encodeJpeg = [](const gfx::ImageBitmap&,int) { return std::vector<std::uint8_t>{}; },
    });
    const CameraOptions still{.imageCapture=ImageCaptureOptions{}, .viewPort=CameraViewPort{.aspectRatio={1,1}}};
    auto wide = still;
    wide.viewPort->aspectRatio = {2,1};
    const std::array pair{ ConcurrentCameraConfig{ "1", still }, ConcurrentCameraConfig{ "0", wide } };
    CameraError e;
    CHECK(!ConcurrentCamera::Open({ pair[0], pair[0] }, &e) && e.kind == CameraError::Kind::IllegalArgument && opens.empty());
    {
        Camera single("0", still);
        CHECK(!ConcurrentCamera::Open(pair, &e) && e.kind == CameraError::Kind::IllegalState);
    }
    opens.clear();
    closes.clear();
    auto group = ConcurrentCamera::Open(pair, &e);
    CHECK(group && (opens == std::vector{ 1, 0 }));
    if (!group) return;
    Camera blocked("0");
    CHECK(blocked.State().error == CameraState::Error::CameraInUse && opens.size() == 2);
    CHECK(!ConcurrentCamera::Open(pair, &e) && e.kind == CameraError::Kind::IllegalState);
    callbacks[0].onOpened();
    callbacks[0].onOpened();
    CHECK(configures.empty() && group->At(0).State().type == CameraState::Type::Opening && group->At(1).State().type == CameraState::Type::Opening);
    callbacks[1].onOpened();
    CHECK((configures == std::vector{ 1, 0 }));
    CHECK(group->At(0).Info().id == "1" && group->At(0).State().type == CameraState::Type::Open && group->At(1).State().type == CameraState::Type::Open);
    const std::array expected{ui::IntRect{160,0,1120,960},ui::IntRect{0,80,640,400}};
    for (int i=0; i<2; ++i) group->At(i).TakePicture({},[&](const ImageCaptureResult& result) {
        CHECK(result.error==ImageCaptureResult::Error::None && result.cropRect==expected[i]);
    });
    callbacks[0].onError(CameraState::Error::CameraDisabled, "camera disabled");
    CHECK((closes == std::vector{ 1, 0 }));
    CHECK(group->At(0).State().errorMessage == "camera disabled" && group->At(1).State().type == CameraState::Type::Closed);
    callbacks[1].onOpened();
    CHECK(configures.size() == 2);
    group.reset();
    CHECK(closes.size() == 2);
    rejectSecond = true;
    group = ConcurrentCamera::Open(pair);
    CHECK(bool(group));
    if (!group) return;
    callbacks[1].onOpened();
    callbacks[0].onOpened();
    CHECK(group->At(0).State().type == CameraState::Type::Closed && group->At(1).State().error == CameraState::Error::StreamConfig);
    CHECK(configures.size() == 4 && closes.size() == 4);
}

TEST(CameraConcurrentRetryRetiresBothGenerationsBeforeConfiguringEitherReplacement) {
    auto& clock = kiln::rt::Dispatcher::Main();
    struct Reset {
        kiln::rt::Dispatcher& clock;
        bool wasVirtual;
        ~Reset() { clock.SetVirtualTime(wasVirtual); SetCameraHost({}); SetConcurrentCameraQuery({}); }
    } reset{clock, clock.VirtualTime()};
    clock.SetVirtualTime(true);
    auto advance = [&] { clock.AdvanceTimeBy(std::chrono::milliseconds(500)); clock.RunPending(); };
    SetConcurrentCameraQuery([] { return std::vector<std::vector<std::string>>{{"0", "1"}}; });
    std::array<CameraHost::Callbacks, 2> callbacks;
    std::array<std::shared_ptr<void>, 2> active, retired;
    std::array<int, 2> windows{};
    std::vector<std::uint64_t> closed;
    int opens = 0, configures = 0, frames = 0;
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{{.id="0", .previewSizes={{640,480}}, .yuvSizes={{640,480}}},
            {.id="1", .previewSizes={{640,480}}, .yuvSizes={{640,480}}}}; },
        .open = [&](const std::string& id, CameraHost::Callbacks c) {
            const int slot = id == "0" ? 0 : 1;
            CHECK(slot == opens % 2);
            callbacks[slot] = std::move(c);
            return std::uint64_t(++opens);
        },
        .configure = [&](std::uint64_t handle, const CameraOutputs& outputs, const auto&) {
            const int slot = (handle - 1) % 2;
            CHECK(outputs.preview.nativeWindow == &windows[slot] && outputs.concurrentLease);
            active[slot] = outputs.concurrentLease;
            ++configures;
            return true;
        },
        .close = [&](std::uint64_t handle) {
            const int slot = (handle - 1) % 2;
            closed.push_back(handle);
            retired[slot] = std::exchange(active[slot], {});
        },
    });
    const CameraOptions options{.imageAnalysis = ImageAnalysisOptions{}};
    auto group = ConcurrentCamera::Open({{{"0", options}, {"1", options}}});
    CHECK(group && opens == 2);
    if (!group) return;
    for (int i = 0; i < 2; ++i) {
        group->At(i).SetPreviewSurface({&windows[i]}, {640,480});
        group->At(i).SetAnalyzer([&](const ImageFrame&) { ++frames; });
    }
    const auto old = callbacks;
    old[0].onOpened(); old[1].onOpened();
    CHECK(configures == 2 && group->At(0).State().type == CameraState::Type::Open);
    old[0].onDeviceFailure("injected concurrent device failure");
    CHECK((closed == std::vector<std::uint64_t>{1,2}));
    CHECK(group->At(0).State().type == CameraState::Type::PendingOpen && group->At(1).State().type == CameraState::Type::PendingOpen);
    old[1].onAnalysisFrame(ImageFrame{.width=640,.height=480});
    CHECK(frames == 0);
    advance();
    CHECK(opens == 2 && retired[0] && retired[1]);
    retired[1].reset();
    advance();
    CHECK(opens == 2 && configures == 2);
    retired[0].reset();
    advance();
    CHECK(opens == 4 && configures == 2);
    callbacks[1].onOpened();
    old[0].onOpened();
    CHECK(configures == 2 && group->At(1).State().type == CameraState::Type::Opening);
    callbacks[0].onOpened();
    CHECK(configures == 4 && group->At(1).State().type == CameraState::Type::Open);
    callbacks[1].onAnalysisFrame(ImageFrame{.width=640,.height=480});
    old[0].onDeviceFailure("old device");
    CHECK(frames == 1 && closed.size() == 2);
    callbacks[1].onError(CameraState::Error::CameraInUse, "concurrent contention");
    CHECK(group->At(0).State().type == CameraState::Type::PendingOpen && closed.size() == 4);
    group.reset();
    retired = {};
    advance();
    CHECK(opens == 4 && configures == 4 && closed.size() == 4);

    auto shorter = options;
    shorter.openRetryCeilingMs = 750;
    group = ConcurrentCamera::Open({{{"0", options}, {"1", shorter}}});
    CHECK(group && opens == 6);
    if (!group) return;
    for (int i = 0; i < 2; ++i) group->At(i).SetPreviewSurface({&windows[i]}, {640,480});
    callbacks[0].onOpened(); callbacks[1].onOpened();
    callbacks[0].onDeviceFailure("unreleased pair input");
    advance();
    clock.AdvanceTimeBy(std::chrono::milliseconds(249)); clock.RunPending();
    CHECK(opens == 6 && group->At(1).State().type == CameraState::Type::PendingOpen);
    clock.AdvanceTimeBy(std::chrono::milliseconds(1)); clock.RunPending();
    CHECK(group->At(0).State().type == CameraState::Type::Closed && group->At(1).State().error == CameraState::Error::CameraFatal);
    retired = {};
    advance();
    CHECK(opens == 6 && closed.size() == 6);
}

TEST(CameraPhysicalOutputsUseDeclaredSensorsOnTheLogicalDevice) {
    struct Reset { ~Reset() { SetCameraHost({}); } } reset;
    CameraHost::Callbacks session;
    CameraOutputs configured;
    int opens = 0, closes = 0, configureCount = 0, captures = 0;
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{ { .id = "logical", .sensorOrientation = 90,
            .previewSizes = { { 1920, 1080 } }, .jpegSizes = { { 4000, 3000 } }, .yuvSizes = { { 640, 480 } },
            .hasFlashUnit = true, .maxZoomRatio = 5 } }; },
        .open = [&](const std::string& id, CameraHost::Callbacks cb) {
            CHECK(id == "logical");
            session = std::move(cb);
            ++opens;
            return std::uint64_t(81);
        },
        .configure = [&](std::uint64_t id, const CameraOutputs& o, const CameraRequest&) {
            CHECK(id == 81);
            configured = o;
            ++configureCount;
            return true;
        },
        .capture = [&](std::uint64_t id, const CameraRequest&, int quality, int orientation, auto done) {
            CHECK(id == 81 && quality == 95 && orientation == 180);
            ++captures;
            done({ 0xFF, 0xD8 }, {});
        },
        .close = [&](std::uint64_t id) { CHECK(id == 81); ++closes; },
        .physicalCameras = [](const std::string& id) {
            if (id != "logical") return std::vector<PhysicalCameraInfo>{};
            return std::vector<PhysicalCameraInfo>{ { .id = "wide", .sensorOrientation = 270, .previewSizes = { { 1280, 720 } },
                .jpegSizes = { { 1600, 1200 } }, .yuvSizes = { { 320, 240 } } },
                { .id = "front", .facing = LensFacing::Front, .sensorOrientation = 90, .previewSizes = { { 640, 480 } } },
                { .id = "logical" }, { .id = "" } };
        },
    });
    const auto physical = PhysicalCameraInfos("logical");
    CHECK(PhysicalCameraInfos("").empty() && PhysicalCameraInfos("wide").empty());
    CHECK(physical.size() == 2 && physical[0].id == "front" && physical[1].id == "wide");
    {
        Camera nonexistent("logical", { .physicalCameras = { .preview = "missing" } });
        Camera wrongFormat("logical", { .imageCapture = ImageCaptureOptions{}, .physicalCameras = { .imageCapture = "front" } });
        Camera unbound("logical", { .physicalCameras = { .imageAnalysis = "wide" } });
        Camera extended("logical", { .extensionMode = ExtensionMode::Hdr, .physicalCameras = { .preview = "front" } });
        for (const auto* camera : { &nonexistent, &wrongFormat, &unbound, &extended })
            CHECK(camera->State().type == CameraState::Type::Closed && camera->State().error == CameraState::Error::StreamConfig);
        CHECK(opens == 0);
    }
    {
        const auto routes = PhysicalCameraOutputs{ "front", "wide", "wide", "wide" };
        Camera camera("logical", { .imageCapture = ImageCaptureOptions{}, .imageAnalysis = ImageAnalysisOptions{},
            .videoCapture = VideoCaptureOptions{}, .physicalCameras = routes });
        CHECK(camera.Info().id == "logical" && camera.Info().hasFlashUnit && camera.State().zoom.maxZoomRatio == 5);
        CHECK((camera.PreviewSize() == ui::IntSize{ 640, 480 }));
        CHECK(camera.PreviewLensFacing() == LensFacing::Front && camera.PreviewRotationDegrees(90) == 180);
        CHECK((camera.VideoSize() == ui::IntSize{ 1280, 720 }));
        camera.SetPreviewSurface({ reinterpret_cast<void*>(1) }, camera.PreviewSize());
        CHECK(configureCount == 0 && opens == 1);
        session.onOpened();
        CHECK((configured.physicalCameras == routes && configured.previewSize == ui::IntSize{ 640, 480 } &&
            configured.jpegSize == ui::IntSize{ 1600, 1200 } && configured.analysisSize == ui::IntSize{ 320, 240 }));
        int rotation = -1;
        camera.SetAnalyzer([&](const ImageFrame& f) { rotation = f.rotationDegrees; });
        session.onAnalysisFrame({});
        CHECK(rotation == 270);
        camera.SetTargetRotation(90);
        session.onAnalysisFrame({});
        CHECK(rotation == 180);
        camera.SetAnalyzer({});
        camera.TakePicture({}, [&](auto r) { CHECK(r.error == ImageCaptureResult::Error::None && r.rotationDegrees == 180); }, 90);
        CHECK(captures == 1);
        camera.SetPreviewSurface({ reinterpret_cast<void*>(2) }, { 1920, 1080 });
        CHECK(camera.State().error == CameraState::Error::StreamConfig && closes == 1);
        session.onOpened();
        CHECK(camera.State().type == CameraState::Type::Closed && configureCount == 1);
    }
    CHECK(closes == 1);
}

TEST(CameraViewPortProjectsDualPhysicalPreviewIntoSeparateRasters) {
    FakeCamera fake;
    fake.info.activeArray = {0,0,4000,3000};
    fake.Install();
    auto host = GetCameraHost();
    host.physicalCameras = [](const auto&) {
        return std::vector<PhysicalCameraInfo>{
            {.id="front",.facing=LensFacing::Front,.sensorOrientation=270,.previewSizes={{640,480}},.activeArray={0,0,2000,1500}},
            {.id="wide",.sensorOrientation=90,.previewSizes={{1280,720}},.yuvSizes={{320,240}},.activeArray={0,0,3840,2160}},
        };
    };
    SetCameraHost(std::move(host));
    Camera camera("0", {.physicalCameras={.preview="front",.secondaryPreview="wide"},
        .viewPort=CameraViewPort{.aspectRatio={1,1},.targetRotationDegrees=90,.scale=ViewPortScale::FillStart}});
    CHECK(fake.callbacks.onOpened);
    if (!fake.callbacks.onOpened) return;
    const auto primary = camera.PreviewBinding(CameraPreviewStream::Primary);
    const auto secondary = camera.PreviewBinding(CameraPreviewStream::Secondary);
    int preview = 0, alternate = 0;
    primary.update({&preview},camera.PreviewSize(CameraPreviewStream::Primary),true);
    secondary.update({&alternate},camera.PreviewSize(CameraPreviewStream::Secondary),true);
    fake.callbacks.onOpened();
    CHECK((fake.outputs.physicalCameras.preview == "front" && fake.outputs.physicalCameras.secondaryPreview == "wide" &&
        fake.outputs.preview.nativeWindow == &preview && fake.outputs.secondaryPreview.nativeWindow == &alternate));
    CHECK((fake.outputs.previewSize == ui::IntSize{640,480} && fake.outputs.secondaryPreviewSize == ui::IntSize{1280,720}));
    CHECK((camera.PreviewCropFlow().Value() == ui::IntRect{280,60,640,420} &&
        camera.PreviewCropFlow(CameraPreviewStream::Secondary).Value() == ui::IntRect{560,0,1280,720}));
    CHECK((camera.ResolutionInfo(CameraResolutionOutput::SecondaryPreview,90) == CameraResolutionInfo{{1280,720},{560,0,1280,720},0}));
    secondary.update({&alternate},{},false);
    CHECK((camera.PreviewCropFlow().Value() == ui::IntRect{160,0,640,480} &&
        camera.PreviewCropFlow(CameraPreviewStream::Secondary).Value().Empty()));
}

TEST(CameraDualPhysicalPreviewUsesOneDeviceAndIndependentSurfaces) {
    struct Reset { ~Reset() { SetCameraHost({}); } } reset;
    CameraHost::Callbacks session;
    CameraOutputs current;
    int opens = 0, configures = 0, closes = 0;
    SetCameraHost({
        .open = [&](const std::string& id, CameraHost::Callbacks cb) {
            CHECK(id == "logical");
            session = std::move(cb);
            ++opens;
            return std::uint64_t(40);
        },
        .configure = [&](std::uint64_t id, const CameraOutputs& outputs, const CameraRequest&) {
            CHECK(id == 40);
            current = outputs;
            ++configures;
            return true;
        },
        .close = [&](std::uint64_t id) { CHECK(id == 40); ++closes; },
        .physicalCameras = [](const std::string&) {
            return std::vector<PhysicalCameraInfo>{
                { .id = "wide", .facing = LensFacing::Front, .sensorOrientation = 90, .previewSizes = { { 1280, 960 } } },
                { .id = "ultrawide", .facing = LensFacing::Front, .sensorOrientation = 270, .previewSizes = { { 640, 480 } } },
            };
        },
    });
    const auto secondary = CameraPreviewStream::Secondary;
    {
        Camera onlySecond("logical", { .physicalCameras = { .secondaryPreview = "wide" } });
        Camera duplicate("logical", { .physicalCameras = { .preview = "wide", .secondaryPreview = "wide" } });
        Camera unknown("logical", { .physicalCameras = { .preview = "wide", .secondaryPreview = "missing" } });
        CHECK(onlySecond.State().error == CameraState::Error::StreamConfig && duplicate.State().error == CameraState::Error::StreamConfig &&
              unknown.State().error == CameraState::Error::StreamConfig && opens == 0);
    }
    {
        Camera camera("logical", { .physicalCameras = { .preview = "wide", .secondaryPreview = "ultrawide" } });
        CHECK((camera.PreviewSize() == ui::IntSize{ 1280, 960 } && camera.PreviewSize(secondary) == ui::IntSize{ 640, 480 }));
        CHECK(camera.PreviewRotationDegrees(90) == 180 && camera.PreviewRotationDegrees(90, secondary) == 0 &&
              camera.PreviewLensFacing(secondary) == LensFacing::Front);
        const ui::PlatformSurface a{ reinterpret_cast<void*>(1) }, b{ reinterpret_cast<void*>(2) };
        camera.SetPreviewSurface(a, camera.PreviewSize());
        camera.SetPreviewSurface(b, camera.PreviewSize(secondary), secondary);
        CHECK(opens == 1 && configures == 0);
        session.onOpened();
        CHECK(configures == 1 && current.preview == a && current.secondaryPreview == b &&
              current.physicalCameras.preview == "wide" && current.physicalCameras.secondaryPreview == "ultrawide");
        camera.SetPreviewSurface({}, {});
        CHECK(configures == 2 && !current.preview.nativeWindow && current.secondaryPreview == b);
        camera.SetPreviewSurface(a, camera.PreviewSize());
        camera.SetPreviewSurface({}, {}, secondary);
        CHECK(configures == 4 && current.preview == a && !current.secondaryPreview.nativeWindow);
        camera.SetPreviewSurface(a, camera.PreviewSize(secondary), secondary);
        CHECK(configures == 4 && closes == 1 && camera.State().error == CameraState::Error::StreamConfig);
    }
    CHECK(closes == 1);
}

TEST(RecordingCodecInputRetriesEmptyEosAndStopsOnFailure) {
    using media::detail::QueueRecordingCodecInput;
    using Step = media::detail::RecordingCodecInputStep;
    using State = Step::State;
    int attempts = 0;
    CHECK(QueueRecordingCodecInput(0, true, [&](std::size_t offset, std::size_t remaining, bool end) -> Step {
        CHECK(offset == 0 && remaining == 0 && end);
        return {++attempts < 3 ? State::Retry : State::Queued};
    }));
    CHECK(attempts == 3);
    attempts = 0;
    CHECK(!QueueRecordingCodecInput(0, true, [&](auto, auto, bool) -> Step {
        return {++attempts == 1 ? State::Retry : State::Stopped};
    }));
    CHECK(attempts == 2);
    attempts = 0;
    CHECK(QueueRecordingCodecInput(8, false, [&](std::size_t offset, std::size_t remaining, bool end) -> Step {
        CHECK(!end && offset + remaining == 8);
        if (++attempts == 2) return {State::Retry};
        return {State::Queued, 4};
    }));
    CHECK(attempts == 3);
}

TEST(RecordingAudioQueuePreservesPacketTimingAndDropsTheOldestOnOverflow) {
    kiln::media::detail::RecordingAudioQueue queue;
    for (int i = 0; i <= 500; ++i) {
        auto packet = queue.Acquire(1);
        packet.pcm[0] = std::int16_t(i);
        packet.timeUs = i * 20'000;
        queue.Push(std::move(packet));
    }
    auto first = queue.Take();
    CHECK(first && first->pcm[0] == 1 && first->timeUs == 20'000);
    if (!first) return;
    queue.Recycle(std::move(*first));
    auto changed = queue.Acquire(3);
    CHECK(changed.pcm.size() == 3);
    queue.Close();
    queue.Push(std::move(changed));
    int next = 2;
    while (auto packet = queue.Take()) {
        if (packet->pcm.size() != 1 || packet->pcm[0] != next || packet->timeUs != next * 20'000) break;
        ++next;
    }
    CHECK(next == 501);
    CHECK(!queue.Take());
}

TEST(RecordedAudioTimesLoseTheEncodersPrimingDelay) {
    // AudioEncoderDelayCompensatorTest.
    using kiln::media::detail::AudioEncoderDelay;
    constexpr std::int64_t delay = 2048 * 1'000'000ll / 48'000;
    AudioEncoderDelay plain("c2.android.aac.encoder", 48'000);
    plain.Input(1'000'000);
    plain.Input(1'020'000);   // only the first counts
    CHECK(plain.Output(1'000'000) == 1'000'000 - delay && plain.Output(1'021'333) == 1'021'333 - delay);
    // Another encoder, and one that already shifts its times: as they are.
    AudioEncoderDelay other("c2.qti.aac.encoder", 48'000);
    CHECK(!other.Reported(1024) && other.Output(500) == 500);
    AudioEncoderDelay fixed("OMX.google.aac.encoder", 48'000);
    fixed.Input(1'000'000);
    CHECK(fixed.Output(1'000'000 - delay) == 1'000'000 - delay && fixed.Output(1'021'333 - delay) == 1'021'333 - delay);
    // A delay the encoder reports is the one used, at the rate it reports.
    AudioEncoderDelay reported("c2.android.aac.encoder", 48'000);
    reported.Input(0);
    CHECK(reported.Reported(1024, 24'000) && reported.Output(100'000) == 100'000 - 1024 * 1'000'000ll / 24'000);
    AudioEncoderDelay none("c2.android.aac.encoder", 48'000);
    CHECK(none.Reported(0) && none.Output(700) == 700);
    // Times that don't follow the input are still corrected.
    AudioEncoderDelay unrelated("c2.android.aac.encoder", 48'000);
    unrelated.Input(10'000'000);
    CHECK(unrelated.Output(5'000'000) == 5'000'000 - delay);
}

TEST(RecordingAudioClockFallsBackOnlyForUnavailableOrDriftingInput) {
    using kiln::media::detail::RecordingAudioClock;
    constexpr std::int64_t now = 10'000'000'000;
    RecordingAudioClock clock;
    CHECK(clock.PresentationNs(now, 0, 48'000, false, 0, 0) == now);
    CHECK(clock.UseTimestamp());
    CHECK(clock.PresentationNs(now, 960, 48'000, true, 1920, now) == now - 20'000'000);
    CHECK(clock.PresentationNs(now, 960, 48'000, true, 0, now) == now + 20'000'000);
    for (int sign : {-1, 1}) {
        clock = {};
        const auto limit = now + sign * 500'000'000;
        CHECK(clock.PresentationNs(now, 900, 44'100, true, 900, limit) == limit);
        CHECK(clock.UseTimestamp());
        CHECK(clock.PresentationNs(now, 900, 44'100, true, 900, limit + sign) == now);
        CHECK(!clock.UseTimestamp());
        CHECK(clock.PresentationNs(now + 100, 900, 44'100, true, 900, now) == now + 100);
    }
    clock = {};
    CHECK(clock.PresentationNs(now, 0, 44'100, true, std::numeric_limits<std::int64_t>::max(), now) == now);
    CHECK(!clock.UseTimestamp());
}

TEST(RecordingFrameMatchRequiresCurrentSourceExposure) {
    kiln::media::detail::RecordingFrameMatch frames;
    CHECK(!frames.OffsetFor(0));
    frames.Started(0, 5);
    frames.Started(10'000'875, 30'000);
    CHECK(frames.OffsetFor(10'000) == 20'000 && frames.OffsetFor(10'001) == 20'000);
    frames.Started(20'000'000, 42'000);
    CHECK(frames.OffsetFor(20'000) == 20'000);
    CHECK(!frames.OffsetFor(19'999) && !frames.OffsetFor(60'000));
    frames = {};
    frames.Started(1'000'000, 50'000);
    CHECK(!frames.OffsetFor(20'000) && frames.OffsetFor(1000) == 49'000);
}

TEST(RecordingLimitsMatchCameraX) {
    using kiln::media::detail::RecordingLimits;
    const RecordingLimits limits(1000, 100);
    CHECK(limits.FitsPayload(0, 950));        // first video keyframe + pending audio
    CHECK(!limits.FitsPayload(0, 951));
    CHECK(limits.FitsPayload(900, 50));
    CHECK(!limits.FitsPayload(900, 51));
    CHECK(limits.FitsTime(0, {}));
    CHECK(limits.FitsTime(60'000, 20'000));  // exactly 100ms including its estimated length
    CHECK(!limits.FitsTime(60'001, 20'000));
    CHECK(limits.FitsTime(62'000, 42'000));  // same duration limit, independent audio history
    CHECK(!limits.FitsTime(100'001, 100'000));
    CHECK(RecordingLimits(10, 0).FitsPayload(0, 10));   // round 9.5 up
    constexpr auto max = std::numeric_limits<std::int64_t>::max();
    CHECK(RecordingLimits(0, max).FitsTime(max, 0));     // milliseconds saturate, not overflow
    CHECK(!RecordingLimits(0, 0).FitsPayload(max, 1));
    CHECK(!RecordingLimits(max, max).FitsPayload(0, max));
}

TEST(RecordingStorageReserveMatchesCameraX) {
    using kiln::media::detail::RecordingStorage;
    RecordingStorage storage;
    constexpr auto reserve = RecordingStorage::kReserve;
    CHECK(reserve == 52'428'800);
    CHECK(!storage.Update(reserve - 1));
    CHECK(storage.Update(reserve));
    CHECK(!storage.NeedsRefresh(0) && storage.NeedsRefresh(1));
    CHECK(storage.Update(reserve + 16));
    CHECK(!storage.NeedsRefresh(16) && storage.NeedsRefresh(17));
    CHECK(!storage.Update(0));
    CHECK(storage.Update(std::nullopt));   // borrowed FD, unknown volume, or unreadable capacity
    CHECK(!storage.NeedsRefresh(std::numeric_limits<std::int64_t>::max()));
}

TEST(PersistentRecordingRebindsAndFinalizesLikeCameraX) {
    auto& dispatcher = rt::Dispatcher::Main();
    struct ResetHost { ~ResetHost() { SetCameraHost({}); } } reset;
    std::vector<CameraHost::Callbacks> cameras;
    RecordingCallbacks callbacks;
    std::vector<std::uint64_t> sources, closed;
    int stops = 0, starts = 0;
    bool allowBind = true;
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{
            { .id = "back", .previewSizes = { { 640, 480 } } },
            { .id = "front", .facing = LensFacing::Front, .previewSizes = { { 640, 480 } } },
            { .id = "large", .previewSizes = { { 1280, 720 } } },
        }; },
        .open = [&](const std::string&, CameraHost::Callbacks cb) {
            cameras.push_back(std::move(cb));
            return std::uint64_t(cameras.size());
        },
        .close = [&](std::uint64_t camera) { closed.push_back(camera); },
        .startRecording = [&](std::uint64_t camera, const RecordingConfig& config, RecordingCallbacks cb) {
            CHECK(config.persistent && config.audio);
            ++starts;
            sources.push_back(camera);
            callbacks = std::move(cb);
            return std::uint64_t(23);
        },
        .stopRecording = [&](std::uint64_t id) { CHECK(id == 23); ++stops; },
        .bindRecordingSource = [&](std::uint64_t id, std::uint64_t camera) {
            CHECK(id == 23);
            if (camera && !allowBind) return false;
            sources.push_back(camera);
            return true;
        },
    });
    std::vector<VideoRecordEvent> events;
    const auto listen = [&](const VideoRecordEvent& event) { events.push_back(event); };
    const CameraOptions options{ .videoCapture = VideoCaptureOptions{} };
    auto back = std::make_unique<Camera>("back", options);
    cameras[0].onOpened();
    auto r = back->StartRecordingWithOptions(FileOutputOptions{ .file = "persistent.mp4" }, { .withAudio = true, .persistent = true }, listen);
    CHECK(r.Active() && r.IsPersistent() && starts == 1);
    callbacks.onStarted();
    back.reset();
    CHECK(r.Active() && stops == 0 && events.size() == 1);
    CHECK((sources == std::vector<std::uint64_t>{ 1, 0 } && closed == std::vector<std::uint64_t>{ 1 }));

    Camera front("front", options);
    CHECK(r.BindSource(front).has_value()); // not open yet
    cameras[1].onOpened();
    r.Pause();
    allowBind = false;
    CHECK(r.BindSource(front).has_value() && r.Active() && stops == 0);
    allowBind = true;
    CHECK(!r.BindSource(front));
    CHECK(!r.BindSource(front));   // same source is a no-op
    CHECK(events.back().type == VideoRecordEvent::Type::Pause);
    r.Resume();
    CHECK(events.back().type == VideoRecordEvent::Type::Resume);
    CHECK(!r.DetachSource());
    CHECK((sources == std::vector<std::uint64_t>{ 1, 0, 2, 0 }));
    r.Stop();
    r.Stop();
    CHECK(r.Active() && stops == 1 && r.BindSource(front).has_value());
    callbacks.onFinalStats({ .recordedDurationNanos = 200'000'000, .numBytesRecorded = 2222, .audioState = RecordingStats::AudioState::Active });
    callbacks.onFinished(VideoRecordEvent::Error::None, {}, "persistent.mp4");
    CHECK(events.back().stats.numBytesRecorded == 2222 && events.back().stats.recordedDurationNanos == 200'000'000);
    CHECK(!r.Active() && events.size() == 4 && events.back().error == VideoRecordEvent::Error::None && events.back().outputUri == "persistent.mp4");

    auto changed = front.StartRecordingWithOptions(FileOutputOptions{ .file = "changed.mp4" }, { .withAudio = true, .persistent = true }, listen);
    CHECK(changed.Active() && starts == 2 && !changed.DetachSource());
    Camera large("large", options);
    cameras[2].onOpened();
    CHECK(changed.BindSource(large).has_value() && stops == 2);
    callbacks.onFinished(VideoRecordEvent::Error::None, {}, "changed.mp4");
    CHECK(!changed.Active() && events.back().error == VideoRecordEvent::Error::SourceInactive && events.back().outputUri == "changed.mp4");
    dispatcher.RunPending();
}

TEST(CameraViewportPersistentRecordingKeepsCodecGeometryAcrossARebind) {
    struct Reset { ~Reset() { SetCameraHost({}); } } reset;
    const ui::IntSize hd{1280,720}, fhd{1920,1080};
    std::vector<CameraHost::Callbacks> owners;
    RecordingCallbacks events;
    int attempts = 0, starts = 0, stops = 0;
    bool producerRetired = false;
    RecordingSourceGeometry applied;
    std::vector<VideoRecordEvent::Type> notifications;
    SetCameraHost({
        .cameras = [&] { return std::vector<CameraInfo>{
            {.id="rear", .sensorOrientation=90, .previewSizes={hd}, .activeArray={0,0,4000,3000}},
            {.id="front", .facing=LensFacing::Front, .sensorOrientation=270, .previewSizes={fhd},
             .activeArray={0,0,4000,3000}, .targetFrameRateRanges={{60,60}}},
        }; },
        .open = [&](auto, auto cb) { owners.push_back(std::move(cb)); return std::uint64_t(owners.size()); },
        .configure = [](auto, const auto&, const auto&) { return true; },
        .close = [](auto) {},
        .startRecording = [&](auto camera, const RecordingConfig& config, RecordingCallbacks cb) {
            CHECK((camera == 1 && config.persistent && config.audio && config.sensorInputSize == hd && config.size == ui::IntSize{720,720} &&
                config.sensorCrop == ui::IntRect{0,0,720,720} && config.orientationHint == 90));
            ++starts;
            events = std::move(cb);
            return std::uint64_t(7);
        },
        .stopRecording = [&](auto id) { CHECK(id == 7); ++stops; },
        .bindRecordingSource = [](auto id, auto camera) { CHECK(id == 7 && !camera); return true; },
        .createCompositor = [](auto, auto) { return std::make_shared<FakeStage>(); },
        .selectRecordingCrop = [](auto, auto desired, auto, int) { return CameraHost::RecordingCropEncoder{"crop", desired}; },
        .bindRecordingSourceWithGeometry = [&](auto id, auto camera, const RecordingSourceGeometry& geometry) {
            CHECK(id == 7 && (camera == 2 || camera == 4));
            ++attempts;
            if (!producerRetired) return false;
            applied = geometry;
            return true;
        },
    });
    const CameraViewPort viewport{.aspectRatio={1,1},.targetRotationDegrees=90,.scale=ViewPortScale::FillStart};
    CameraOptions options{.videoCapture=VideoCaptureOptions{},.viewPort=viewport};
    Camera rear("rear", options);
    owners.back().onOpened();
    auto clip = rear.StartRecordingWithOptions(FileOutputOptions{.file="persistent-crop.mp4"}, {.withAudio=true,.persistent=true},
        [&](const VideoRecordEvent& e) { notifications.push_back(e.type); });
    CHECK(clip.Active() && clip.IsPersistent() && starts == 1 && events.onStarted);
    if (!events.onStarted) return;
    events.onStarted();
    CHECK(!clip.DetachSource());
    options.videoCapture->mirrorMode = MirrorMode::OnFrontOnly;
    Camera front("front", options);
    owners.back().onOpened();
    CHECK(clip.BindSource(front) && attempts == 1 && clip.Active() && !stops);
    producerRetired = true;
    CHECK(!clip.BindSource(front) && attempts == 2 && clip.Active() && starts == 1);
    CHECK((front.VideoSize() == ui::IntSize{720,720} && applied.size == fhd && !applied.crop.Empty() &&
        applied.crop.GetSize() == ui::IntSize{1080,1080} && applied.pixelRotation == 180 && applied.displayMirrored));
    const auto input = front.ResolutionInfo(CameraResolutionOutput::Video);
    CHECK(input && input->size == applied.size && input->crop == applied.crop && input->rotationDegrees == 270);
    CHECK(!clip.BindSource(front) && attempts == 2);
    CHECK(!clip.DetachSource());
    options.targetFrameRate = std::pair{60,60};
    Camera wrongRate("front", options);
    owners.back().onOpened();
    CHECK(clip.BindSource(wrongRate) && attempts == 2 && clip.Active() && !stops);
    options.targetFrameRate.reset();
    options.viewPort.reset();
    Camera ordinary("front", options);
    owners.back().onOpened();
    CHECK(!clip.BindSource(ordinary) && attempts == 3 && applied.crop.GetSize() == fhd && clip.Active());
    CHECK(!clip.DetachSource());
    clip.Stop();
    CHECK(stops == 1 && starts == 1);
    events.onFinished(VideoRecordEvent::Error::None, {}, "persistent-crop.mp4");
    CHECK((!clip.Active() && notifications == std::vector{VideoRecordEvent::Type::Start, VideoRecordEvent::Type::Finalize}));
}

TEST(CameraVideoCaptureAsCameraX) {
    // QualitySelector.getPrioritizedQualities.
    const std::vector<Quality> supported{ Quality::Uhd, Quality::Fhd, Quality::Hd, Quality::Sd };
    CHECK((QualitySelector{}.PrioritizedQualities(supported) == std::vector<Quality>{ Quality::Fhd, Quality::Hd, Quality::Sd, Quality::Uhd }));
    CHECK((QualitySelector{ { Quality::Qhd }, FallbackRule::None }.PrioritizedQualities(supported).empty()));
    CHECK((QualitySelector{ { Quality::Qhd }, FallbackRule::Lower, Quality::Qhd }.PrioritizedQualities(supported) ==
           std::vector<Quality>{ Quality::Fhd, Quality::Hd, Quality::Sd }));
    CHECK((QualitySelector{ { Quality::Qhd }, FallbackRule::LowerOrHigher, Quality::Qhd }.PrioritizedQualities(supported) ==
           std::vector<Quality>{ Quality::Fhd, Quality::Hd, Quality::Sd, Quality::Uhd }));
    CHECK((QualitySelector{ { Quality::Lowest } }.PrioritizedQualities(supported) ==
           std::vector<Quality>{ Quality::Sd, Quality::Hd, Quality::Fhd, Quality::Uhd }));
    CHECK((QualitySelector{ { Quality::Highest } }.PrioritizedQualities(supported).front() == Quality::Uhd));
    // Bitrates: 4 Mbps at 720p30, scaled; AAC 156 kbps at stereo 48 kHz.
    CHECK(DefaultVideoBitrate({ 1280, 720 }) == 4'000'000 && DefaultVideoBitrate({ 1920, 1080 }) == 9'000'000);
    CHECK(DefaultAudioBitrate(2, 48'000) == 156'000 && DefaultAudioBitrate(1, 44'100) == 71'662);

    auto& d = rt::Dispatcher::Main();
    FakeCamera fake;
    fake.info.previewSizes = { { 1920, 1080 }, { 1440, 1080 }, { 1280, 720 }, { 640, 480 } };
    std::optional<RecordingConfig> config;
    RecordingCallbacks recording;
    int stops = 0, pauses = 0, mutes = 0;
    fake.Install();
    auto host = GetCameraHost();
    host.startRecording = [&](std::uint64_t, const RecordingConfig& c, RecordingCallbacks cb) {
        config = c;
        recording = std::move(cb);
        return std::uint64_t(3);
    };
    host.pauseRecording = [&](std::uint64_t, bool) { ++pauses; };
    host.muteRecording = [&](std::uint64_t, bool) { ++mutes; };
    host.stopRecording = [&](std::uint64_t) { ++stops; };
    SetCameraHost(std::move(host));
    {
        Camera camera("0", { .videoCapture = VideoCaptureOptions{} });
        CHECK((camera.VideoSize() == ui::IntSize{ 1920, 1080 }));
        std::vector<VideoRecordEvent> events;
        auto listen = [&](const VideoRecordEvent& e) { events.push_back(e); };
        // Not open: finalized (after start returns) as the source is inactive.
        Recording early = camera.StartRecording({ .file = "/tmp/a.mp4" }, false, listen);
        CHECK(events.empty());
        d.RunPending();
        CHECK(events.size() == 1 && events[0].type == VideoRecordEvent::Type::Finalize && events[0].error == VideoRecordEvent::Error::SourceInactive);
        fake.callbacks.onOpened();
        events.clear();
        Recording invalid = camera.StartMediaStoreRecording({ .collectionUri = "file:///tmp/video.mp4" }, false, listen);
        invalid.Stop();
        CHECK(events.empty() && !config);
        d.RunPending();
        CHECK(events.size() == 1 && events[0].type == VideoRecordEvent::Type::Finalize &&
              events[0].error == VideoRecordEvent::Error::InvalidOutputOptions && events[0].outputUri.empty());
        CHECK(!invalid.Active() && stops == 0);
        events.clear();
        Recording r = camera.StartRecording({ .file = "/tmp/a.mp4", .durationLimitMs = 2000 }, true, listen, 90, true);
        CHECK(config && (config->size == ui::IntSize{ 1920, 1080 }) && config->videoBitrate == 9'000'000 && config->audio && config->muted);
        CHECK(config->orientationHint == 0 && config->sampleRate == 44'100 && config->channels == 1 && config->audioBitrate == 71'662);
        CHECK(config->durationLimitMs == 2000 && config->fileSizeLimitBytes == 0);
        // A second one while it runs: refused.
        Recording second = camera.StartRecording({ .file = "/tmp/b.mp4" }, false, listen);
        d.RunPending();
        CHECK(events.size() == 1 && events[0].error == VideoRecordEvent::Error::RecorderError);
        events.clear();
        recording.onStarted();
        recording.onStatus({ .recordedDurationNanos = 500'000'000, .numBytesRecorded = 1000, .audioState = RecordingStats::AudioState::Active });
        CHECK(events.size() == 2 && events[0].type == VideoRecordEvent::Type::Start && events[1].type == VideoRecordEvent::Type::Status);
        CHECK(events[1].stats.audioState == RecordingStats::AudioState::Muted && events[1].stats.numBytesRecorded == 1000);
        r.Mute(false);
        r.Pause();
        r.Pause();
        r.Resume();
        CHECK(mutes == 1 && pauses == 2 && events[2].type == VideoRecordEvent::Type::Pause && events[3].type == VideoRecordEvent::Type::Resume);
        // The host finishes at the limit; a status event doesn't ask it to stop again.
        recording.onStatus({ .recordedDurationNanos = 1'980'000'000, .numBytesRecorded = 5000 });
        CHECK(stops == 0 && events.back().stats.audioState == RecordingStats::AudioState::Active);
        recording.onFinished(VideoRecordEvent::Error::DurationLimitReached, {}, "/tmp/a.mp4");
        CHECK(events.back().type == VideoRecordEvent::Type::Finalize && events.back().error == VideoRecordEvent::Error::DurationLimitReached);
        CHECK(events.back().outputUri == "/tmp/a.mp4" && !r.Active());
        r.Stop();
        CHECK(stops == 0);
        // Destroying a recording stops it.
        {
            Recording scoped = camera.StartRecording({ .file = "/tmp/c.mp4" }, false, listen);
            CHECK(scoped.Active());
        }
        CHECK(stops == 1);
        recording.onFinished(VideoRecordEvent::Error::NoValidData, "No valid data was recorded.", {});
        CHECK(events.back().error == VideoRecordEvent::Error::NoValidData && events.back().outputUri.empty());
        // OutputOptions rejects bad limits and coordinates before it starts a host recording.
        config.reset();
        events.clear();
        const auto badFile = camera.StartRecording({ .file = "/tmp/d.mp4", .fileSizeLimitBytes = -1 }, false, listen);
        const auto badLocation = camera.StartMediaStoreRecording({ .location = RecordingLocation{ 0, std::numeric_limits<double>::quiet_NaN() } },
                                                                  false, listen);
        const auto badFd = camera.StartFileDescriptorRecording({}, false, listen);
        CHECK(events.empty() && !config);
        d.RunPending();
        CHECK(events.size() == 3);
        for (const auto& event : events)
            CHECK(event.type == VideoRecordEvent::Type::Finalize && event.error == VideoRecordEvent::Error::InvalidOutputOptions && event.outputUri.empty());
        CHECK(!badFile.Active() && !badLocation.Active() && !badFd.Active() && !config);

        events.clear();
        const RecordingLocation loc{ -90, 180 };
        Recording fd = camera.StartFileDescriptorRecording({ .fileDescriptor = 9, .fileSizeLimitBytes = 1200, .location = loc }, false, listen);
        CHECK(config && config->fileDescriptor == 9 && config->fileSizeLimitBytes == 1200 &&
              config->file.empty() && !config->mediaStore && config->location == loc);
        recording.onStarted();
        recording.onStatus({ .numBytesRecorded = 1100 });
        CHECK(stops == 1 && fd.Active());
        recording.onFinished(VideoRecordEvent::Error::FileSizeLimitReached, {}, {});
        CHECK(!fd.Active() && events.back().error == VideoRecordEvent::Error::FileSizeLimitReached && events.back().outputUri.empty());

        // The camera closing ends a recording as its source going.
        events.clear();
        const MediaStoreOutputOptions options{ .contentValues = { { "_display_name", std::string("A test video") } } };
        Recording last = camera.StartMediaStoreRecording(options, false, listen);
        CHECK(config && config->file.empty() && config->mediaStore == options);
        fake.callbacks.onError(CameraState::Error::CameraFatal, "gone");
        CHECK(stops == 2 && events.empty());
        last.Stop();
        CHECK(stops == 2);
        recording.onFinished(VideoRecordEvent::Error::None, {}, "content://media/external/video/media/7");
        CHECK(events.size() == 1 && events[0].type == VideoRecordEvent::Type::Finalize && events[0].error == VideoRecordEvent::Error::SourceInactive);
        CHECK(!last.Active() && events.back().outputUri == "content://media/external/video/media/7");
    }
    d.RunPending();
}

TEST(CameraFindsAnyCamera) {
    struct Reset { ~Reset() { SetCameraHost({}); } } reset;
    SetCameraHost({});
    CHECK(!FindCamera());
    CameraInfo external;
    external.id = "4";
    external.facing = LensFacing::External;
    SetCameraHost({ .cameras = [=] { return std::vector<CameraInfo>{ external }; } });
    CHECK(!FindCamera(LensFacing::Back));
    CHECK(FindCamera() && FindCamera()->id == "4");
}

TEST(RecordingFramesAreTimedByUptimeAsCameraX) {
    using media::detail::RecordingTimebase;
    constexpr std::int64_t kSecond = 1'000'000, kAsleep = 3600 * kSecond;
    const RecordingTimebase::Clock awake{ 100 * kSecond, 101 * kSecond }, slept{ 100 * kSecond, 100 * kSecond + kAsleep };

    // While the clocks are close, the camera is believed.
    CHECK(RecordingTimebase(false).ToUptime(101 * kSecond, awake) == 101 * kSecond);
    CHECK(RecordingTimebase(true).ToUptime(101 * kSecond, awake) == 100 * kSecond);
    // A device with a known inconsistent camera is checked anyway.
    CHECK(RecordingTimebase(false, true).ToUptime(101 * kSecond, awake) == 100 * kSecond);
    CHECK(RecordingTimebase(true, true).ToUptime(100 * kSecond, awake) == 100 * kSecond);
    // After sleeping, the first frame tells, whatever the camera says.
    for (const bool realtime : { false, true }) {
        CHECK(RecordingTimebase(realtime).ToUptime(99 * kSecond, slept) == 99 * kSecond);
        CHECK(RecordingTimebase(realtime).ToUptime(99 * kSecond + kAsleep, slept) == 99 * kSecond);
    }
    // Later frames keep the first one's answer and offset, also when the device sleeps meanwhile.
    RecordingTimebase base(true);
    CHECK(base.ToUptime(99 * kSecond + kAsleep, slept) == 99 * kSecond);
    CHECK(base.ToUptime(100 * kSecond + kAsleep, { 101 * kSecond, 200 * kSecond + kAsleep }) == 100 * kSecond);
    // A realtime sensor's capture time next to frames the encoder got on uptime.
    RecordingTimebase direct(false);
    CHECK(direct.ToUptime(99 * kSecond, slept) == 99 * kSecond);
    CHECK(direct.SensorToUptime(99 * kSecond + kAsleep, true) == 99 * kSecond);
    CHECK(direct.SensorToUptime(99 * kSecond, false) == 99 * kSecond);
}

TEST(CameraBoundPreviewTimesOutWithoutSurfaceAndKeepsItsStreamConfigError) {
    auto& main = rt::Dispatcher::Main();
    struct Clock {
        rt::Dispatcher& d;
        bool prior = d.VirtualTime();
        explicit Clock(rt::Dispatcher& dispatcher) : d(dispatcher) { d.SetVirtualTime(true); }
        ~Clock() { d.RunPending(); d.SetVirtualTime(prior); }
        void Advance(int ms) { d.RunPending(); d.AdvanceTimeBy(std::chrono::milliseconds(ms)); d.RunPending(); }
    } clock(main);
    FakeCamera fake;
    fake.Install();
    int surface = 0;
    {
        Camera camera("0");
        auto binding = camera.PreviewBinding(CameraPreviewStream::Primary);
        auto first = binding.beginSurfaceSetup();
        auto second = binding.beginSurfaceSetup();
        CHECK(first && second);
        fake.callbacks.onOpened();
        CHECK(camera.State().type == CameraState::Type::Opening && !fake.configures);
        first.reset();
        clock.Advance(4999);
        CHECK(camera.State().error == CameraState::Error::None && !fake.closes);
        clock.Advance(1);
        CHECK(camera.State().type == CameraState::Type::Opening && camera.State().error == CameraState::Error::StreamConfig &&
            camera.State().errorMessage.find("5000 ms") != std::string::npos && fake.closes == 1);
        fake.callbacks.onError(CameraState::Error::OtherRecoverable, "old graph");
        fake.callbacks.onOpened();
        binding.update({&surface}, camera.PreviewSize(), true);
        CHECK(camera.State().error == CameraState::Error::StreamConfig && !fake.configures && fake.closes == 1);
    }
    {
        Camera camera("0");
        auto binding = camera.PreviewBinding(CameraPreviewStream::Primary);
        auto waiting = binding.beginSurfaceSetup();
        fake.callbacks.onOpened();
        clock.Advance(3000);
        binding.update({&surface}, camera.PreviewSize(), true);
        CHECK(camera.State().type == CameraState::Type::Open && camera.State().error == CameraState::Error::None &&
            fake.configures == 1 && fake.outputs.preview.nativeWindow == &surface);
        clock.Advance(3000);
        CHECK(camera.State().error == CameraState::Error::None && fake.closes == 1);
    }
    {
        Camera camera("0");
        auto waiting = camera.PreviewBinding(CameraPreviewStream::Primary).beginSurfaceSetup();
        fake.callbacks.onOpened();
        clock.Advance(2000);
        waiting.reset();
        main.RunPending();
        CHECK(camera.State().type == CameraState::Type::Open && fake.configures == 2);
        clock.Advance(4000);
        CHECK(camera.State().error == CameraState::Error::None && fake.closes == 2);
    }
    {
        Camera camera("0");
        // Inspecting the binding doesn't opt into a mounted viewfinder.
        auto binding = camera.PreviewBinding(CameraPreviewStream::Primary);
        fake.callbacks.onOpened();
        clock.Advance(5000);
        CHECK(camera.State().type == CameraState::Type::Open && fake.configures == 3 && fake.closes == 3);
    }
}

TEST(CameraZeroShutterLagIsOptInAndFlashDisablesBufferedCapture) {
    struct Reset { ~Reset() { SetCameraHost({}); } } reset;
    bool supported = true;
    int regular = 0;
    CameraHost::Callbacks callbacks;
    CameraRequest request;
    CameraOutputs outputs;
    SetCameraHost({
        .cameras = [&] {
            CameraInfo info{ .id = "0", .previewSizes = {{640,480}}, .jpegSizes = {{1920,1080}}, .hasFlashUnit = true };
            info.zeroShutterLagAvailable = supported;
            return std::vector{info};
        },
        .open = [](const auto&, auto) { CHECK(false); return std::uint64_t(0); },
        .configure = [&](auto, const auto& next, const auto& state) { outputs = next; request = state; return true; },
        .setRequest = [&](auto, const auto& state) { request = state; },
        .close = [](auto) {},
        .openRegularPreview = [&](const auto&, auto, const CameraOutputs&, auto, auto events) {
            ++regular;
            callbacks = std::move(events);
            return std::uint64_t(27);
        },
    });
    CHECK(CameraNumbersOf("0").zero_shutter_lag && !kiln_camera_details_of("missing"));
    CameraOptions options{ .imageCapture = ImageCaptureOptions{ .captureMode = CaptureMode::ZeroShutterLag } };
    {
        Camera camera("0", options);
        CHECK(regular == 1 && callbacks.onOpened);
        if (!callbacks.onOpened) return;
        callbacks.onOpened();
        CHECK(outputs.zeroShutterLag && request.allowZeroShutterLag);
        camera.SetFlashMode(FlashMode::Auto);
        CHECK(!request.allowZeroShutterLag);
        camera.SetFlashMode(FlashMode::On);
        CHECK(!request.allowZeroShutterLag);
        camera.SetFlashMode(FlashMode::Off);
        CHECK(request.allowZeroShutterLag);
    }
    supported = false;
    {
        Camera camera("0", options);
        CHECK(!CameraNumbersOf("0").zero_shutter_lag);
        callbacks.onOpened();
        CHECK(!outputs.zeroShutterLag && !request.allowZeroShutterLag && camera.State().type == CameraState::Type::Open);
    }
    supported = true;
    options.imageCapture->captureMode = CaptureMode::MinimizeLatency;
    Camera camera("0", options);
    callbacks.onOpened();
    CHECK(regular == 3 && !outputs.zeroShutterLag && !request.allowZeroShutterLag);
}

TEST(CameraResolutionSelectorOrdersAspectBoundAndHighResolutionBeforeFiltering) {
    using media::detail::OrderCameraResolutions;
    using Size = ui::IntSize;
    const std::vector<Size> sizes{{1920, 1088}, {1280, 720}, {1600, 1200}, {800, 600}, {640, 480}, {320, 240}, {1920, 1088}};
    const std::vector<Size> high{{4000, 3000}};
    ResolutionSelector selector;
    CHECK((OrderCameraResolutions(selector, sizes, high) == std::vector<Size>{{1600,1200},{800,600},{640,480},{320,240},{1920,1088},{1280,720}}));
    selector.preferHigherResolution = true;
    CHECK((OrderCameraResolutions(selector, sizes, high).front() == Size{4000,3000}));
    CHECK((OrderCameraResolutions(selector, sizes, high, {4,3}, {1920,1080}).front() == Size{1600,1200}));
    selector.aspectFallback = AspectRatioFallback::None;
    selector.strategy = ResolutionStrategy{{750,550}, ResolutionFallback::ClosestHigherThenLower};
    CHECK((OrderCameraResolutions(selector, sizes) == std::vector<Size>{{800,600},{1600,1200},{640,480},{320,240}}));
    selector.strategy->fallback = ResolutionFallback::ClosestLowerThenHigher;
    CHECK((OrderCameraResolutions(selector, sizes) == std::vector<Size>{{640,480},{320,240},{800,600},{1600,1200}}));
    selector.strategy->fallback = ResolutionFallback::ClosestHigher;
    CHECK((OrderCameraResolutions(selector, sizes) == std::vector<Size>{{800,600},{1600,1200}}));
    selector.strategy->fallback = ResolutionFallback::ClosestLower;
    CHECK((OrderCameraResolutions(selector, sizes) == std::vector<Size>{{640,480},{320,240}}));
    selector.strategy->fallback = ResolutionFallback::None;
    CHECK(OrderCameraResolutions(selector, sizes).empty());
    selector.strategy->bound = {640,480};
    CHECK((OrderCameraResolutions(selector, sizes) == std::vector<Size>{{640,480}}));
    selector.aspect = ResolutionAspectRatio::Ratio16By9;
    selector.strategy.reset();
    selector.filter = [](std::span<const Size> candidates, int rotation) -> std::vector<Size> {
        CHECK(rotation == 270 && candidates.size() == 2);
        if (candidates.size() != 2) return {};
        return {candidates[1]};
    };
    CHECK((OrderCameraResolutions(selector, sizes, {}, {4,3}, {}, 270) == std::vector<Size>{{1280,720}}));
    selector.filter = [](std::span<const Size>, int) { return std::vector<Size>{{6,7}}; };
    bool rejected = false;
    try { OrderCameraResolutions(selector, sizes); }
    catch (const std::invalid_argument&) { rejected = true; }
    CHECK(rejected);
}

TEST(CameraResolutionSelectorsReachTheActualPreviewStillAndAnalysisOutputs) {
    FakeCamera fake;
    fake.info.previewSizes = {{1920,1080},{1440,1080},{640,480}};
    fake.info.yuvSizes = {{800,600},{640,480}};
    fake.Install();
    int filtered = 0;
    const auto preview = ResolutionSelector{.aspect = ResolutionAspectRatio::Ratio16By9,
        .aspectFallback = AspectRatioFallback::None,
        .filter = [&](std::span<const ui::IntSize> candidates, int rotation) {
            ++filtered;
            CHECK(rotation == 270 && candidates.size() == 1);
            return std::vector<ui::IntSize>(candidates.begin(), candidates.end());
        }};
    CameraOptions options{
        .imageCapture = ImageCaptureOptions{ .resolutionSelector = ResolutionSelector{
            .strategy = ResolutionStrategy{{1600,1200}, ResolutionFallback::None} } },
        .imageAnalysis = ImageAnalysisOptions{ .resolutionSelector = ResolutionSelector{
            .strategy = ResolutionStrategy{{800,600}, ResolutionFallback::None} } },
        .previewResolutionSelector = preview,
        .resolutionTargetRotationDegrees = 180,
    };
    {
        Camera camera("0", options);
        const auto size = camera.PreviewSize();
        CHECK((size == ui::IntSize{1920,1080} && filtered == 1));
        int window = 0;
        camera.PreviewBinding(CameraPreviewStream::Primary).update({&window}, size, true);
        fake.callbacks.onOpened();
        CHECK((fake.outputs.previewSize == size && fake.outputs.jpegSize == ui::IntSize{1600,1200} && fake.outputs.analysisSize == ui::IntSize{800,600}));
    }
    options.imageAnalysis->resolutionSelector->strategy->bound = {1000,1000};
    const Camera rejected("0", options);
    CHECK(fake.opens == 1 && rejected.State().error == CameraState::Error::StreamConfig);
}

TEST(CameraResolutionSelectorsBacktrackOnlyThroughAllowedGroupCandidates) {
    struct Reset { ~Reset() { media::detail::SetCameraSessionQuery({}); } } reset;
    FakeCamera fake;
    fake.info.previewSizes = {{1440,1080},{640,480}};
    fake.info.jpegSizes = {{1600,1200},{800,600}};
    fake.info.yuvSizes = {{800,600},{640,480},{320,240}};
    fake.info.targetFrameRateRanges = {{30,30}};
    fake.Install();
    using Kind = CameraSessionStreamKind;
    using Size = ui::IntSize;
    int queries = 0;
    media::detail::SetCameraSessionQuery([&](auto, std::span<const CameraSessionStream> streams, const CameraSessionParameters& params) {
        ++queries;
        CHECK((streams.size() == 3 && params.targetFps == std::pair{30,30}));
        if (streams.size() != 3) return CameraSessionSupport::Unsupported;
        CHECK(streams[0].kind == Kind::EmbeddedPreview && streams[1].kind == Kind::Jpeg && streams[2].kind == Kind::Yuv);
        CHECK((streams[2].size != Size{320,240})); // removed by the caller's filter
        return streams[0].size == Size{640,480} && streams[1].size == Size{1600,1200} && streams[2].size == Size{640,480}
            ? CameraSessionSupport::Supported : CameraSessionSupport::Unsupported;
    });
    const ResolutionSelector selector{.aspectFallback = AspectRatioFallback::None};
    auto analysis = selector;
    analysis.filter = [](std::span<const Size> sizes, int) {
        std::vector<Size> pass;
        for (const auto size : sizes) if (size.width >= 640) pass.push_back(size);
        std::ranges::reverse(pass); // Try 800x600 first, then the supported 640x480 fallback.
        return pass;
    };
    Camera camera("0", { .imageCapture = ImageCaptureOptions{.resolutionSelector = selector},
        .imageAnalysis = ImageAnalysisOptions{.resolutionSelector = analysis},
        .featureGroup = OrdinaryCameraFeatureGroup{ .required = {std::pair{30,30}} },
        .previewResolutionSelector = selector });
    CHECK((fake.opens == 1 && queries == 4 && camera.PreviewSize() == Size{640,480}));
    if (!fake.callbacks.onOpened) return;
    int surface = 0;
    camera.PreviewBinding(CameraPreviewStream::Primary).update({&surface}, camera.PreviewSize(), true);
    fake.callbacks.onOpened();
    CHECK((fake.outputs.previewSize == Size{640,480} && fake.outputs.jpegSize == Size{1600,1200} &&
        fake.outputs.analysisSize == Size{640,480}));
}



TEST(CameraStillDestinationsWriteIndependentJpegAndRawTargetsOnIo) {
    struct Reset { ~Reset() { SetCameraHost({}); } } reset;
    const auto caller = std::this_thread::get_id();
    const std::vector<std::uint8_t> jpg{0xff,0xd8,0xff,0xd9}, dng{'I','I',42,0};
    CameraHost::Callbacks device;
    struct Writes {
        std::thread::id streamThread, storeThread, finalThread;
        std::vector<std::uint8_t> stream, store;
        bool storeWasRaw = false;
        std::string name;
        std::optional<ImageCaptureResult> result;
    };
    auto evidence = std::make_shared<Writes>();
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{{.id="0", .jpegSizes={{640,480}},
            .rawSizes={{800,600}}, .rawJpegAvailable=true}}; },
        .configure = [](auto, const auto&, const auto&) { return true; },
        .close = [](auto) {},
        .openRaw = [&](const auto&, auto cb) { device = std::move(cb); return std::uint64_t(1); },
        .captureRaw = [&](auto, const auto&, int, int, auto cb) { cb.onFinished(dng,jpg,{}); },
        .saveStillMediaStore = [evidence](const auto& target, auto bytes, bool raw) {
            evidence->storeThread = std::this_thread::get_id();
            evidence->storeWasRaw = raw;
            evidence->name = std::get<std::string>(target.contentValues.front().second);
            evidence->store.assign(bytes.begin(),bytes.end());
            return std::string("content://media/owned/23");
        },
    });
    Camera camera("0",{.imageCapture=ImageCaptureOptions{.outputFormat=ImageCaptureFormat::RawJpeg}});
    CHECK(device.onOpened);
    if (!device.onOpened) return;
    device.onOpened();
    auto done = [evidence](ImageCaptureResult r) { evidence->finalThread = std::this_thread::get_id(); evidence->result = std::move(r); };
    camera.TakePicture({.target=StillOutputStream{[evidence](auto bytes) {
        evidence->stream.assign(bytes.begin(),bytes.end()); evidence->streamThread = std::this_thread::get_id(); return true;
    }}, .rawTarget=MediaStoreStillOutput{.contentValues={{"_display_name",std::string("test.dng")}}}}, done);
    auto& result = evidence->result;
    PumpUntil([&] { return result.has_value(); });
    CHECK(result.has_value());
    if (!result) return;
    CHECK(evidence->storeThread != caller && evidence->streamThread != caller && evidence->finalThread == caller);
    CHECK(evidence->stream == jpg && evidence->store == dng && evidence->storeWasRaw && evidence->name == "test.dng");
    CHECK(result->error == ImageCaptureResult::Error::None && result->savedUri.empty());
    CHECK(result->jpeg.empty() && result->dng.empty() && result->savedRawUri == "content://media/owned/23");
    result.reset();
    camera.TakePicture({.target=StillOutputStream{[](auto) { return false; }}}, done);
    PumpUntil([&] { return result.has_value(); });
    CHECK(result && result->error == ImageCaptureResult::Error::FileIo && result->savedUri.empty());
    CHECK(result && result->dng == dng);
}

TEST(CameraStillCropKeepsTheNegotiatedStreamAndSnapshotsQueuedGeometry) {
    using Rect = ui::IntRect;
    using Size = ui::IntSize;
    FakeCamera fake;
    fake.info.jpegSizes = {{640, 480}};
    fake.info.yuvSizes = {{320, 240}};
    fake.Install();
    Camera camera("0", {.imageCapture=ImageCaptureOptions{}, .imageAnalysis=ImageAnalysisOptions{}});
    fake.callbacks.onOpened();
    const auto before = fake.configures;
    const auto preview = camera.PreviewSize();
    const std::vector<std::uint8_t> jpeg{0xff,0xd8, 0xff,0xc0,0,8,8,1,224,2,128,0, 0xff,0xd9};
    std::vector<ImageCaptureResult> results;
    auto done = [&](ImageCaptureResult r) { results.push_back(std::move(r)); };
    CHECK(camera.SetStillCropAspectRatio(4,5));
    CHECK(!camera.SetStillCropAspectRatio(4,0) && !camera.SetStillCropAspectRatio(4,5,33));
    camera.TakePicture({}, done, 0);   // 90° sensor rotation: 5:4 in the raster.
    camera.TakePicture({}, done, 90);  // Target turn swaps to 5:4; sensor already upright.
    CHECK(camera.SetStillCropAspectRatio(1,1,90));
    camera.TakePicture({}, done, 90);
    CHECK(camera.SetStillCropAspectRatio(0,0));
    camera.TakePicture({}, done, 90);
    CHECK(camera.PreviewSize() == preview && fake.configures == before);
    CHECK((fake.outputs.jpegSize == Size{640,480} && fake.outputs.analysisSize == Size{320,240}));
    for (int orientation : {90, 0, 0, 0}) {
        CHECK(fake.captures.size() == 1);
        if (fake.captures.empty()) return;
        auto next = std::move(fake.captures.front());
        fake.captures.pop_front();
        CHECK(next.orientation == orientation);
        next.done(jpeg, {});
    }
    CHECK(results.size() == 4);
    if (results.size() != 4) return;
    CHECK((results[0].cropRect == Rect{20,0,620,480} && results[0].rotationDegrees == 90));
    CHECK((results[1].cropRect == Rect{20,0,620,480} && results[1].rotationDegrees == 0));
    CHECK((results[2].cropRect == Rect{80,0,560,480}));
    CHECK(results[3].cropRect.Empty());
    for (const auto& result : results) CHECK(result.error == ImageCaptureResult::Error::None && result.jpeg == jpeg);
    CHECK((media::detail::CenteredStillCrop({7,5},{1,2}) == Rect{2,0,5,5}));
}

TEST(CameraStillCropUsesCaptureModeForSensorQualityOnlyWhenSavingACrop) {
    for (const auto mode : { CaptureMode::MinimizeLatency, CaptureMode::MaximizeQuality }) {
        FakeCamera fake;
        fake.info.jpegSizes = {{640,480}};
        fake.info.hasFlashUnit = false;
        fake.info.afModes.clear();
        fake.Install();
        Camera camera("0", {.imageCapture=ImageCaptureOptions{.captureMode=mode,.jpegQuality=50}});
        fake.callbacks.onOpened();
        CHECK(camera.SetStillCropAspectRatio(1,1));
        const auto shot = [&](OutputFileOptions output, int expectedQuality) {
            camera.TakePicture(std::move(output), {});
            CHECK(fake.captures.size() == 1);
            if (fake.captures.empty()) return;
            auto next = std::move(fake.captures.front());
            fake.captures.pop_front();
            CHECK(next.quality == expectedQuality);
            next.done({}, "injected capture failure; never write a fixture to disk");
        };
        shot({}, 50);
        shot({.file="cropped.jpg"}, mode == CaptureMode::MaximizeQuality ? 100 : 95);
        CHECK(camera.SetStillCropAspectRatio(3,4)); // current 90° JPEG turn makes this the full 4:3 raster
        shot({.file="uncropped.jpg"}, 50);
    }
}

TEST(CameraViewPortProjectsOneSensorIntersectionToAllOutputBuffers) {
    using media::detail::CameraViewPortCrops;
    using Rect = ui::IntRect;
    constexpr Rect active{20, 30, 4020, 3030};
    const std::array sizes{ui::IntSize{4000,3000}, ui::IntSize{1920,1080}, ui::IntSize{640,480}};
    CHECK((CameraViewPortCrops(active, false, 0, CameraViewPort{.aspectRatio = {1,1}, .scale = ViewPortScale::Fit}, sizes) ==
        std::vector<Rect>{{0,375,4000,2625}, {0,0,1920,1080}, {0,60,640,420}}));
    CHECK((CameraViewPortCrops(active, false, 0, CameraViewPort{.aspectRatio = {1,1}}, sizes) ==
        std::vector<Rect>{{875,375,3125,2625}, {420,0,1500,1080}, {140,60,500,420}}));
    const auto start = CameraViewPort{.aspectRatio = {1,1}, .scale = ViewPortScale::FillStart};
    CHECK((CameraViewPortCrops(active, false, 0, start, sizes).front() == Rect{0,375,2250,2625}));
    CHECK((CameraViewPortCrops(active, true, 0, start, sizes).front() == Rect{1750,375,4000,2625}));
    auto rtl = start;
    rtl.rightToLeft = true;
    CHECK(CameraViewPortCrops(active, true, 0, rtl, sizes) == CameraViewPortCrops(active, false, 0, start, sizes));
    CHECK(CameraViewPortCrops(active, false, 270, start, sizes) == CameraViewPortCrops(active, true, 0, start, sizes));
    CHECK(CameraViewPortCrops(active, true, 90, start, sizes) == CameraViewPortCrops(active, false, 0, start, sizes));
    const auto crop = CameraViewPortCrops(active, false, 90, CameraViewPort{.aspectRatio = {16,9}}, sizes);
    CHECK((crop[0].right - crop[0].left == 1266 && crop[0].bottom - crop[0].top == 2250));
}

TEST(CameraViewPortMapsTheLivePreviewAnalysisAndInMemoryJpegToTheSameCrop) {
    FakeCamera fake;
    fake.info.previewSizes = {{640,480}};
    fake.info.jpegSizes = {{1920,1080}};
    fake.info.yuvSizes = {{640,480}};
    fake.Install();
    auto host = GetCameraHost();
    host.encodeJpeg = [](const gfx::ImageBitmap&, int) { return std::vector<std::uint8_t>{}; };
    SetCameraHost(std::move(host));
    Camera camera("0", {.imageCapture = ImageCaptureOptions{}, .imageAnalysis = ImageAnalysisOptions{},
        .viewPort = CameraViewPort{.aspectRatio={1,1}, .targetRotationDegrees=90}});
    CHECK(fake.callbacks.onOpened);
    if (!fake.callbacks.onOpened) return;
    using Output = CameraResolutionOutput;
    CHECK(!camera.ResolutionInfo(Output::Preview) && !camera.ResolutionInfo(Output::Jpeg));
    int window = 0;
    camera.PreviewBinding(CameraPreviewStream::Primary).update({&window}, camera.PreviewSize(), true);
    fake.callbacks.onOpened();
    const ui::IntRect preview{140,60,500,420};
    CHECK((camera.ResolutionInfo(Output::Preview, 90) == CameraResolutionInfo{{640,480},preview,0}));
    CHECK((camera.ResolutionInfo(Output::Analysis) == CameraResolutionInfo{{640,480},preview,90}));
    CHECK((camera.ResolutionInfo(Output::Jpeg) == CameraResolutionInfo{{1920,1080},{420,0,1500,1080},90}));
    CHECK(!camera.ResolutionInfo(Output::Raw) && !camera.ResolutionInfo(Output::Video) && !camera.ResolutionInfo(Output::SecondaryPreview));
    CHECK(camera.PreviewCropFlow().Value() == preview);
    auto transform = CroppedPreviewTransform(0, false, {100,100}, {640,480}, preview);
    CHECK(std::abs(transform[0] * (140.f / 640 * 100) + transform[2]) < 1e-4f);
    CHECK(std::abs(transform[4] * (60.f / 480 * 100) + transform[5]) < 1e-4f);
    ui::IntRect analysis;
    camera.SetAnalyzer([&](const ImageFrame& f) { analysis = f.cropRect; });
    fake.callbacks.onAnalysisFrame(ImageFrame{.width=640,.height=480});
    CHECK(analysis == preview);
    std::optional<ImageCaptureResult> still;
    camera.TakePicture({}, [&](ImageCaptureResult r) { still = std::move(r); });
    CHECK(fake.captures.size() == 1);
    if (!fake.captures.empty()) fake.captures.front().done(
        {0xff,0xd8, 0xff,0xc0, 0,8, 8, 4,56, 7,128, 0, 0xff,0xd9}, {});
    CHECK((still && still->error == ImageCaptureResult::Error::None && still->cropRect == ui::IntRect{420,0,1500,1080}));
}

TEST(CameraViewPortProjectsMaximumResolutionJpegFromTheLogicalSensor) {
    FakeCamera fake;
    fake.info.previewSizes = {{640,480}};
    fake.info.activeArray = {0,0,4000,3000};
    fake.info.maximumResolutionActiveArray = {0,0,8000,4500};
    fake.info.maximumResolutionJpegSizes = {{8000,4500}};
    fake.Install();
    auto host = GetCameraHost();
    host.encodeJpeg = [](const gfx::ImageBitmap&, int) { return std::vector<std::uint8_t>{}; };
    SetCameraHost(std::move(host));
    Camera camera("0", {.imageCapture = ImageCaptureOptions{.ultraHighResolutionSensorEnabled=true},
        .viewPort = CameraViewPort{.aspectRatio={1,1}, .targetRotationDegrees=90}});
    CHECK(fake.callbacks.onOpened);
    if (!fake.callbacks.onOpened) return;
    int window = 0;
    camera.PreviewBinding(CameraPreviewStream::Primary).update({&window}, camera.PreviewSize(), true);
    fake.callbacks.onOpened();
    CHECK((camera.PreviewCropFlow().Value() == ui::IntRect{140,60,500,420}));
    CHECK((fake.outputs.jpegSize == ui::IntSize{8000,4500} && !fake.request.maximumResolution));
    std::optional<ImageCaptureResult> still;
    camera.TakePicture({}, [&](ImageCaptureResult r) { still = std::move(r); }, 90);
    CHECK(fake.captures.size() == 1);
    if (fake.captures.empty()) return;
    CHECK(fake.captures.front().request.maximumResolution);
    fake.captures.front().done({0xff,0xd8, 0xff,0xc0, 0,8, 8,17,148,31,64,0, 0xff,0xd9}, {});
    CHECK((still && still->error == ImageCaptureResult::Error::None && still->cropRect == ui::IntRect{1750,0,6250,4500}));
}

TEST(CameraViewPortOnlyIntersectsOutputsThatAreAttached) {
    FakeCamera fake;
    fake.info.previewSizes = {{1920,1080}};
    fake.info.yuvSizes = {{640,480}};
    fake.Install();
    Camera camera("0", {.imageAnalysis = ImageAnalysisOptions{},
        .viewPort = CameraViewPort{.aspectRatio={1,1}, .scale=ViewPortScale::Fit}});
    if (!fake.callbacks.onOpened) { CHECK(false); return; }
    fake.callbacks.onOpened();
    ui::IntRect crop;
    camera.SetAnalyzer([&](const ImageFrame& f) { crop = f.cropRect; });
    auto analyze = [&] { fake.callbacks.onAnalysisFrame(ImageFrame{.width=640,.height=480}); return crop; };
    CHECK((analyze() == ui::IntRect{0,0,640,480}));
    int window = 0;
    auto binding = camera.PreviewBinding(CameraPreviewStream::Primary);
    binding.update({&window}, camera.PreviewSize(), true);
    CHECK((analyze() == ui::IntRect{0,60,640,420}));
    binding.update({&window}, {}, false);
    CHECK(camera.PreviewCropFlow().Value().Empty());
    CHECK((analyze() == ui::IntRect{0,0,640,480}));
}

TEST(CameraViewPortJpegUsesTheActualRasterWhenCamera2BakesTheRotation) {
    std::vector<std::uint8_t> rotated{0xff,0xd8, 0xff,0xe1, 0,34, 'E','x','i','f',0,0,
        'I','I',42,0,8,0,0,0, 1,0, 0x12,1,3,0,1,0,0,0, 1,0,0,0, 0,0,0,0,
        0xff,0xc0, 0,8, 8, 0,4, 0,3, 0, 0xff,0xd9};
    using media::detail::MapCameraJpegViewPort;
    auto mapped = MapCameraJpegViewPort(rotated, {0,0,2,1}, {4,3}, 90);
    CHECK((mapped && mapped->crop == ui::IntRect{2,0,3,2} && mapped->rotationDegrees == 0));
    rotated[44] = 3; rotated[46] = 4;
    mapped = MapCameraJpegViewPort(rotated, {0,0,2,1}, {4,3}, 180);
    CHECK((mapped && mapped->crop == ui::IntRect{2,2,4,3} && mapped->rotationDegrees == 0));
    CHECK(!MapCameraJpegViewPort(rotated, {0,0,2,1}, {4,3}, 90));
}

TEST(CameraViewPortJpegCropsPixelsAndRepairsExifInEitherByteOrder) {
    struct Reset { ~Reset() { gfx::SetImageDecoder({}); } } reset;
    gfx::SetImageDecoder([](std::span<const std::uint8_t> bytes) -> std::optional<gfx::DecodedImage> {
        CHECK((bytes.size() == 4 && bytes[1] == 0xd8 && bytes[3] == 0xd9));
        gfx::DecodedImage image{.width=4, .height=3, .rgba=std::vector<std::uint8_t>(48,255)};
        for (int i = 0; i < 12; ++i) image.rgba[i*4] = std::uint8_t(i);
        return image;
    });
    for (const bool little : {false, true}) {
        std::vector<std::uint8_t> jpeg{0xff,0xd8,0xff,0xe1,0,58,'E','x','i','f',0,0};
        jpeg.resize(62);
        auto put = [&](int at, int count, unsigned word) {
            for (int i=0; i<count; ++i) jpeg[12+at+(little ? i : count-1-i)] = std::uint8_t(word >> (8*i));
        };
        jpeg[12] = jpeg[13] = little ? 'I' : 'M';
        put(2,2,42); put(4,4,8); put(8,2,3);
        auto tag = [&](int at, unsigned name, unsigned type, unsigned value) {
            put(at,2,name); put(at+2,2,type); put(at+4,4,1); put(at+8,type==3 ? 2 : 4,value);
        };
        tag(10,0x100,4,4); tag(22,0x101,3,3); tag(34,0x112,3,6);
        put(46,4,50);
        jpeg.insert(jpeg.end(), {0xff,0xd9});
        const auto result = media::detail::CropCameraJpeg(jpeg, {1,0,3,3}, {4,3}, 90, [](const gfx::ImageBitmap& cropped) {
            CHECK(cropped.Width() == 2 && cropped.Height() == 3);
            CHECK(cropped.Pixels()[0] == 1 && cropped.Pixels()[4] == 2 && cropped.Pixels()[20] == 10);
            return std::vector<std::uint8_t>{0xff,0xd8,0xff,0xd9};
        });
        put(18,4,2); put(46,4,0);
        CHECK(result == jpeg);
    }
}


TEST(CameraSavedJpegExifComposesBothDisplayFlipsAndPreservesRasterBytes) {
    namespace md = kiln::media::detail;
    const auto jpeg = [](std::uint8_t tag) {
        return std::vector<std::uint8_t>{0xff,0xd8, 0xff,0xe1, 0,34, 'E','x','i','f',0,0,
            'I','I',42,0,8,0,0,0, 1,0, 0x12,1,3,0,1,0,0,0, tag,0,0,0, 0,0,0,0,
            0xff,0xc0,0,8,8,0,3,0,4,0, 0xff,0xd9};
    };
    const int horizontal[]{2,1,4,3,6,5,8,7}, vertical[]{4,3,2,1,8,7,6,5}, both[]{3,4,1,2,7,8,5,6};
    for (int i = 0; i < 8; ++i) {
        const auto bytes = jpeg(std::uint8_t(i + 1));
        CHECK(md::CameraSavedJpegOrientation(bytes, {4,3}, 90, true, false) == horizontal[i]);
        CHECK(md::CameraSavedJpegOrientation(bytes, {4,3}, 90, false, true) == vertical[i]);
        CHECK(md::CameraSavedJpegOrientation(bytes, {4,3}, 90, true, true) == both[i]);
    }
    const auto src = jpeg(6);
    auto writer = jpeg(5);
    writer.back() = 0xc0; // Only the platform-written EXIF is taken; its raster bytes are ignored.
    CHECK(md::ReplaceCameraJpegExif(src,writer,false)==jpeg(5));
    const std::vector<std::uint8_t> baked{0xff,0xd8, 0xff,0xc0,0,8,8,0,4,0,3,0, 0xff,0xd9};
    CHECK(md::CameraSavedJpegOrientation(baked, {4,3}, 90, false, false) == 1);
}

TEST(CameraViewPortUltraHdrExifPreservesTheEncoderMpfOffsetBase) {
    namespace md = kiln::media::detail;
    const std::vector<std::uint8_t> exif{0xff,0xd8, 0xff,0xe1, 0,34, 'E','x','i','f',0,0,
        'I','I',42,0,8,0,0,0, 1,0, 0x12,1,3,0,1,0,0,0, 6,0,0,0, 0,0,0,0, 0xff,0xd9};
    for (const bool little : {false, true}) {
        std::vector<std::uint8_t> jpeg{0xff,0xd8,0xff,0xe2,0,64,'M','P','F',0};
        jpeg.resize(68);
        auto write = [&](int at, int count, unsigned word) {
            for (int i=0; i<count; ++i) jpeg[10+at+(little ? i : count-1-i)] = std::uint8_t(word >> (8*i));
        };
        jpeg[10] = jpeg[11] = little ? 'I' : 'M';
        write(2,2,42); write(4,4,8); write(8,2,1);
        write(10,2,0xb002); write(12,2,7); write(14,4,32); write(18,4,26);
        jpeg.insert(jpeg.end(), {0xff,0xc0, 0,8, 8,0,3,0,2,0, 0xff,0xd9});
        const auto primarySize = unsigned(jpeg.size());
        write(30,4,primarySize); write(46,4,4); write(50,4,primarySize-10);
        jpeg.insert(jpeg.end(), {0xff,0xd8,0xff,0xd9});
        auto result = md::FinishCroppedCameraJpeg(exif, jpeg, {2,3}, true);
        write(30,4,primarySize + unsigned(exif.size()-4));
        jpeg.insert(jpeg.begin()+2, exif.begin()+2, exif.end()-2);
        CHECK(result == jpeg);
        // Platform compressors may add their own EXIF after MPF. Replacing it changes
        // both the primary byte count and the auxiliary JPEG's TIFF-relative offset.
        auto encoderExif = exif;
        encoderExif[30] = 1; // orientation tag
        auto late = result;
        late.erase(late.begin()+2, late.begin()+std::ptrdiff_t(exif.size()-2));
        late.insert(late.begin()+68, encoderExif.begin()+2, encoderExif.end()-2);
        const unsigned relative = primarySize - 10 + unsigned(exif.size()-4);
        for (unsigned i=0; i<4; ++i) late[60+(little ? i : 3-i)] = std::uint8_t(relative >> (8*i));
        CHECK(md::FinishCroppedCameraJpeg(exif, std::move(late), {2,3}, true) == result);
        auto withoutGainMap = result;
        withoutGainMap.resize(withoutGainMap.size()-4);
        bool rejected = false;
        try { (void)md::FinishCroppedCameraJpeg(exif, std::move(withoutGainMap), {2,3}, true); }
        catch (const std::runtime_error&) { rejected = true; }
        CHECK(rejected);
    }
}

TEST(CameraVideoViewPortUsesSensorSizeForTheProducerAndAlignedCropForTheEncoder) {
    FakeCamera fake;
    fake.info.previewSizes = {{640,480}, {1280,720}};
    fake.Install();
    auto host = GetCameraHost();
    auto compositor = std::make_shared<FakeStage>();
    std::optional<RecordingConfig> config;
    RecordingCallbacks recorderCallbacks;
    int codecQueries = 0;
    host.createCompositor = [&](std::span<const ui::IntSize> input, kiln::Function<void()>) {
        CHECK((input.size() == 1 && input.front() == ui::IntSize{1280,720}));
        return compositor;
    };
    host.selectRecordingCrop = [&](std::string_view mime, ui::IntSize desired, ui::IntSize maximum, int rate) {
        ++codecQueries;
        CHECK((mime == "video/avc" && desired == ui::IntSize{720,720} && maximum == ui::IntSize{1280,720} && rate == 30));
        return CameraHost::RecordingCropEncoder{"viewport.encoder", {718,720}};
    };
    host.startRecording = [&](std::uint64_t, const RecordingConfig& requested, RecordingCallbacks callbacks) {
        config = requested;
        recorderCallbacks = std::move(callbacks);
        return std::uint64_t(9);
    };
    host.stopRecording = [&](std::uint64_t) { recorderCallbacks.onFinished(VideoRecordEvent::Error::None, {}, "view.mp4"); };
    SetCameraHost(std::move(host));
    const ResolutionSelector preview{.strategy=ResolutionStrategy{{640,480}, ResolutionFallback::None}};
    Camera camera("0", {.videoCapture=VideoCaptureOptions{.qualitySelector={{Quality::Hd}, FallbackRule::None}},
        .previewResolutionSelector=preview,
        .viewPort=CameraViewPort{.aspectRatio={1,1}, .targetRotationDegrees=90, .scale=ViewPortScale::FillStart}});
    CHECK(fake.callbacks.onOpened);
    if (!fake.callbacks.onOpened) return;
    int window = 0;
    const auto binding = camera.PreviewBinding(CameraPreviewStream::Primary);
    binding.update({&window}, camera.PreviewSize(), true);
    fake.callbacks.onOpened();
    const ui::IntRect previewCrop{0,60,360,420};
    CHECK(camera.PreviewCropFlow().Value() == previewCrop);
    CHECK((camera.ResolutionInfo(CameraResolutionOutput::Video,90) == CameraResolutionInfo{{1280,720},{0,0,720,720},0}));
    auto recording = camera.StartRecording({.file="view.mp4"}, false, {});
    CHECK(codecQueries == 1 && config);
    if (!config) return;
    CHECK((config->sensorInputSize == ui::IntSize{1280,720} && config->size == ui::IntSize{718,720}));
    CHECK((config->sensorCrop == ui::IntRect{1,0,719,720} && config->processor == compositor));
    CHECK(config->viewportEncoder == "viewport.encoder" && config->orientationHint == 90);
    CHECK((camera.ResolutionInfo(CameraResolutionOutput::Video,90) == CameraResolutionInfo{{1280,720},{1,0,719,720},90}));
    CHECK(camera.SelectedVideoQuality() == Quality::Hd);
    binding.update({&window}, {}, false);
    binding.update({&window}, camera.PreviewSize(), true);
    CHECK(camera.PreviewCropFlow().Value() == previewCrop && codecQueries == 1);
    recording.Stop();
}

TEST(CameraRawViewPortReturnsIndependentCropsWithoutRewritingTheBayerData) {
    struct Reset { ~Reset() { SetCameraHost({}); } } reset;
    CameraHost::Callbacks session;
    CameraOutputs outputs;
    const std::vector<std::uint8_t> dng{'I','I',42,0}, jpeg{0xff,0xd8, 0xff,0xc0,0,8,8,4,56,7,128,0, 0xff,0xd9};
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{{.id="0", .sensorOrientation=90, .previewSizes={{640,480}},
            .jpegSizes={{1920,1080}}, .activeArray={0,0,800,600}, .rawSizes={{800,600}}, .rawJpegAvailable=true}}; },
        .configure = [&](std::uint64_t, const CameraOutputs& o, const CameraRequest&) { outputs = o; return true; },
        .close = [](std::uint64_t) {},
        .openRaw = [&](const std::string&, CameraHost::Callbacks c) { session = std::move(c); return std::uint64_t(1); },
        .captureRaw = [&](std::uint64_t, const CameraRequest&, int, int, CameraHost::RawCallbacks c) { c.onFinished(dng, jpeg, {}); },
        .encodeJpeg = [](const gfx::ImageBitmap&, int) { return std::vector<std::uint8_t>{}; },
    });
    Camera camera("0", {.imageCapture=ImageCaptureOptions{.outputFormat=ImageCaptureFormat::RawJpeg},
        .viewPort=CameraViewPort{.aspectRatio={1,1},.targetRotationDegrees=90}});
    CHECK(session.onOpened);
    if (!session.onOpened) return;
    int view = 0;
    camera.PreviewBinding(CameraPreviewStream::Primary).update({&view}, camera.PreviewSize(), true);
    session.onOpened();
    CHECK((outputs.rawSize == ui::IntSize{800,600} && outputs.jpegSize == ui::IntSize{1920,1080}));
    CHECK((camera.ResolutionInfo(CameraResolutionOutput::Raw) == CameraResolutionInfo{{800,600},{175,75,625,525},90}));
    int returned = 0;
    camera.TakePicture({}, [&](ImageCaptureResult result) {
        CHECK(result.error == ImageCaptureResult::Error::None && result.dng == dng && result.jpeg == jpeg);
        CHECK((result.rawCropRect == ui::IntRect{175,75,625,525}));
        CHECK((result.cropRect == ui::IntRect{420,0,1500,1080}));
        ++returned;
    });
    CHECK(returned == 1);
}

TEST(CameraPresenceReportsDeltasAfterRetiringRemovedBindings) {
    FakeCamera fake;
    fake.Install();
    auto host = GetCameraHost();
    kiln::Function<void(std::vector<std::string>)> snapshot;
    std::weak_ptr<void> nativeWatch;
    int registrations = 0;
    host.observeCameraIds = [&](auto listener) {
        auto lease = std::make_shared<int>(++registrations);
        nativeWatch = lease;
        snapshot = std::move(listener);
        return lease;
    };
    SetCameraHost(std::move(host));
    std::vector<CameraPresenceChange> events;
    Camera* active = nullptr;
    auto watch = ListenForCameraPresence([&](const CameraPresenceChange& event) {
        events.push_back(event);
        if (event.removed == std::vector<std::string>{"0"}) {
            CHECK(active && active->State().type == CameraState::Type::Closed && active->State().error == CameraState::Error::CameraRemoved);
            CHECK(fake.closes == 1);
            snapshot({"usb", "later"}); // Queue reentrant census callbacks until this one ends.
            CHECK(events.size() == 2);
        }
    });
    CHECK(watch && snapshot && registrations == 1);
    if (!snapshot) return;
    snapshot({});
    CHECK(events.empty());
    snapshot({"usb", "0", "usb"});
    CHECK((events.size() == 1 && events[0].added == std::vector<std::string>{"0", "usb"}));
    {
        Camera camera("0", {});
        active = &camera;
        CHECK(fake.callbacks.onOpened);
        if (!fake.callbacks.onOpened) return;
        fake.callbacks.onOpened();
        CHECK(camera.State().type == CameraState::Type::Open && registrations == 1);
        snapshot({"0", "usb"}); // Same list regardless of opening/busy availability notification.
        CHECK(events.size() == 1);
        snapshot({"usb"});
        CHECK((events.size() == 3 && events[1].removed == std::vector<std::string>{"0"} && events[2].added == std::vector<std::string>{"later"}));
        fake.callbacks.onOpened();
        fake.callbacks.onError(CameraState::Error::CameraFatal, "stale error");
        CHECK(camera.State().type == CameraState::Type::Closed && camera.State().error == CameraState::Error::CameraRemoved);
    }
    CHECK(fake.closes == 1);
    watch.reset();
    CHECK(nativeWatch.expired());
    snapshot({"other"});
    CHECK(events.size() == 3);
}

TEST(CameraReopensBusyBindingAndRejectsCallbacksFromTheRetiredDevice) {
    auto& clock = rt::Dispatcher::Main();
    struct Restore { rt::Dispatcher& clock; bool wasVirtual; ~Restore() { clock.SetVirtualTime(wasVirtual); } } restore{clock, clock.VirtualTime()};
    clock.SetVirtualTime(true);
    auto advance = [&](int ms) { clock.AdvanceTimeBy(std::chrono::milliseconds(ms)); clock.RunPending(); };
    FakeCamera fake;
    fake.Install();
    {
        Camera camera("0");
        auto former = fake.callbacks;
        int view = 0;
        camera.SetPreviewSurface({&view}, camera.PreviewSize());
        former.onOpened();
        CHECK(camera.State().type == CameraState::Type::Open);
        former.onError(CameraState::Error::CameraInUse, "taken");
        CHECK(camera.State().type == CameraState::Type::PendingOpen && camera.State().error == CameraState::Error::CameraInUse);
        CHECK(fake.closes == 1);
        former.onOpened();
        former.onError(CameraState::Error::CameraFatal, "stale");
        advance(499);
        CHECK(fake.opens == 1 && camera.State().type == CameraState::Type::PendingOpen);
        advance(1);
        CHECK(fake.opens == 2 && camera.State().type == CameraState::Type::Opening);
        former.onOpened();
        CHECK(camera.State().type == CameraState::Type::Opening);
        fake.callbacks.onOpened();
        CHECK(camera.State().type == CameraState::Type::Open && camera.State().error == CameraState::Error::None);
        CHECK(fake.outputs.preview.nativeWindow == &view);
        fake.callbacks.onError(CameraState::Error::MaxCamerasInUse, "taken again");
        CHECK(camera.State().type == CameraState::Type::PendingOpen && fake.closes == 2);
    }
    advance(1000);
    CHECK(fake.opens == 2 && fake.closes == 2);
}


TEST(CameraDedicatedVideoReopensWithItsNegotiatedProfileAndMountedPreview) {
    auto& clock = rt::Dispatcher::Main();
    struct Restore {
        rt::Dispatcher& clock;
        bool wasVirtual;
        ~Restore() {
            clock.SetVirtualTime(wasVirtual);
            SetCameraHighSpeedQuery({});
            media::detail::SetHdrVideoQuery({});
            media::detail::SetCameraDynamicRangeQuery({});
        }
    } restore{clock, clock.VirtualTime()};
    clock.SetVirtualTime(true);
    FakeCamera fake;
    fake.Install();
    const HighSpeedVideoProfile fast{Quality::Fhd, {1920,1080}, {120,120}, 120, 12'000'000};
    constexpr DynamicRange hlg{DynamicRangeEncoding::Hlg, 10}, sdr{DynamicRangeEncoding::Sdr, 8};
    const HdrVideoProfile hdr{Quality::Fhd, {1920,1080}, hlg, "hevc", "video/hevc", 2, 30, 8'000'000, 1, 40'000'000};
    SetCameraHighSpeedQuery([&](auto) { return std::vector{fast}; });
    media::detail::SetCameraDynamicRangeQuery([&](auto) { return CameraDynamicRangeCapabilities{{{sdr,1,3},{hlg,2,3}}, 2}; });
    media::detail::SetHdrVideoQuery([&](auto, int, HdrVideoProfileSource) { return std::vector{hdr}; });
    auto host = GetCameraHost();
    int opened = 0;
    host.openHighSpeed = [&](const auto&, const auto& profile, bool preview, auto callbacks) {
        CHECK(profile == fast && preview);
        fake.callbacks = std::move(callbacks);
        return std::uint64_t(++opened);
    };
    host.openHdrVideo = [&](const auto&, const HdrVideoSelection& selection, bool preview, auto callbacks) {
        CHECK(selection.encoder == hdr && selection.camera.id == 2 && preview);
        fake.callbacks = std::move(callbacks);
        return std::uint64_t(++opened);
    };
    SetCameraHost(std::move(host));
    auto run = [&](CameraOptions options) {
        const int previous = opened;
        int view = 0;
        Camera camera("0", options);
        CHECK(opened == previous + 1 && fake.opens == 0 && fake.callbacks.onOpened);
        if (opened != previous + 1 || !fake.callbacks.onOpened) return;
        auto old = fake.callbacks;
        camera.PreviewBinding(CameraPreviewStream::Primary).update({&view}, camera.PreviewSize(), true);
        old.onOpened();
        CHECK(camera.State().type == CameraState::Type::Open && fake.outputs.preview.nativeWindow == &view);
        CHECK(old.onDeviceFailure);
        if (!old.onDeviceFailure) return;
        old.onDeviceFailure("camera device restarted");
        CHECK(camera.State().type == CameraState::Type::PendingOpen && camera.State().error == CameraState::Error::OtherRecoverable);
        clock.AdvanceTimeBy(std::chrono::milliseconds(500));
        clock.RunPending();
        CHECK(opened == previous + 2 && camera.State().type == CameraState::Type::Opening);
        old.onOpened();
        CHECK(camera.State().type == CameraState::Type::Opening);
        fake.callbacks.onOpened();
        CHECK(camera.State().type == CameraState::Type::Open && fake.outputs.preview.nativeWindow == &view);
        CHECK((camera.VideoSize() == ui::IntSize{1920,1080}));
    };
    run({.videoCapture=VideoCaptureOptions{}, .highSpeed=HighSpeedVideoOptions{.withPreview=true}});
    run({.videoCapture=VideoCaptureOptions{}, .hdrVideo=HdrVideoOptions{.withSdrPreview=true}});
    CHECK(opened == 4 && fake.closes == 4 && fake.opens == 0);
}


TEST(CameraExtensionRecoveryBuildsAFreshProcessorForTheRetainedPreview) {
    auto& clock = rt::Dispatcher::Main();
    struct Reset {
        rt::Dispatcher& clock;
        bool wasVirtual;
        ~Reset() { clock.SetVirtualTime(wasVirtual); SetCameraHost({}); SetCameraExtensionQuery({}); }
    } reset{clock, clock.VirtualTime()};
    clock.SetVirtualTime(true);
    SetCameraExtensionQuery([](std::string_view id, ExtensionMode mode) -> std::optional<CameraExtensionCapabilities> {
        if (id != "back" || mode != ExtensionMode::Hdr) return std::nullopt;
        return CameraExtensionCapabilities{.previewSizes={{1280,720}}, .jpegSizes={{1600,1200}}};
    });
    CameraHost::Callbacks owner;
    std::vector<std::shared_ptr<FakeStage>> stages;
    std::vector<kiln::Function<void()>> failed;
    CameraOutputs configured;
    int opened=0, closed=0, regular=0;
    SetCameraHost({
        .cameras=[] { return std::vector<CameraInfo>{{.id="back", .sensorOrientation=90,.previewSizes={{1280,720}}}}; },
        .open=[&](const auto&, auto) { ++regular; return std::uint64_t(0); },
        .configure=[&](auto handle, const CameraOutputs& outputs, const CameraRequest&) {
            CHECK(handle == std::uint64_t(opened));
            CHECK(!stages.empty() && outputs.streamSharing == stages.back() && outputs.preview == stages.back()->Input(0));
            configured=outputs; return true;
        },
        .close=[&](auto handle) { CHECK(handle == std::uint64_t(++closed)); },
        .openExtension=[&](const std::string& id, ExtensionMode mode, CameraHost::Callbacks callbacks) {
            CHECK(id == "back" && mode == ExtensionMode::Hdr);
            owner=std::move(callbacks); return std::uint64_t(++opened);
        },
        .createCompositor=[&](std::span<const ui::IntSize> sizes, kiln::Function<void()> failure) {
            CHECK((sizes.size()==1 && sizes[0]==ui::IntSize{1280,720}));
            failed.push_back(std::move(failure));
            stages.push_back(std::make_shared<FakeStage>());
            return stages.back();
        }
    });
    int localView=0;
    {
        Camera camera("back", {.videoCapture=VideoCaptureOptions{}, .extensionMode=ExtensionMode::Hdr});
        CHECK(opened == 1 && owner.onOpened && owner.onDeviceFailure);
        if (!owner.onOpened || !owner.onDeviceFailure) return;
        camera.PreviewBinding(CameraPreviewStream::Primary).update({&localView}, camera.PreviewSize(), true);
        auto old = owner;
        old.onOpened();
        CHECK(stages.size() == 1 && camera.State().type == CameraState::Type::Open);
        if (stages.empty()) return;
        CHECK(stages[0]->preview.nativeWindow == &localView);
        old.onDeviceFailure("extension device recycled");
        CHECK(closed==1 && camera.State().type == CameraState::Type::PendingOpen);
        CHECK(stages[0]->closes == 0); // the extension backend retains this processor until producer release
        clock.AdvanceTimeBy(std::chrono::milliseconds(500)); clock.RunPending();
        CHECK(opened == 2 && camera.State().type == CameraState::Type::Opening);
        old.onOpened();
        CHECK(stages.size()==1);
        owner.onOpened();
        CHECK(stages.size()==2 && camera.State().type == CameraState::Type::Open);
        if (stages.size()!=2) return;
        CHECK(stages[1] != stages[0] && stages[1]->preview.nativeWindow == &localView);
        stages[0]->Close();  // backend callback from the old producer only closes the retiring stage
        failed[0]();
        CHECK(camera.State().type == CameraState::Type::Open && configured.streamSharing == stages[1] && stages[1]->closes == 0);
    }
    CHECK(closed==2 && regular==0);
}

TEST(CameraReopenIsBoundedAndRemovalDoesNotRetryADeviceThatDisappeared) {
    auto& clock = rt::Dispatcher::Main();
    struct Restore { rt::Dispatcher& clock; bool wasVirtual; ~Restore() { clock.SetVirtualTime(wasVirtual); } } restore{clock, clock.VirtualTime()};
    clock.SetVirtualTime(true);
    auto advance = [&](int ms) { clock.AdvanceTimeBy(std::chrono::milliseconds(ms)); clock.RunPending(); };
    FakeCamera fake;
    fake.Install();
    auto host = GetCameraHost();
    kiln::Function<void(std::vector<std::string>)> snapshot;
    host.observeCameraIds = [&](auto fn) { snapshot = std::move(fn); return std::make_shared<int>(0); };
    SetCameraHost(std::move(host));
    {
        Camera camera("0");
        snapshot({"0"});
        fake.callbacks.onError(CameraState::Error::CameraInUse, "taken");
        // A stalled dispatcher must not use the elapsed budget for one more open.
        advance(10001);
        CHECK(fake.opens == 1 && fake.closes == 1 && camera.State().type == CameraState::Type::Closed);
    }
    {
        Camera camera("0");
        snapshot({"0"});
        fake.callbacks.onError(CameraState::Error::CameraInUse, "taken");
        snapshot({});
        advance(500);
        CHECK(fake.opens == 2 && fake.closes == 2 && camera.State().type == CameraState::Type::Closed);
        CHECK(camera.State().error == CameraState::Error::CameraRemoved);
    }
}

TEST(CameraReopenCeilingClampsBothPoliciesAndAppliesOnlyToNewBindings) {
    auto& clock = rt::Dispatcher::Main();
    struct Restore {
        rt::Dispatcher& clock;
        bool wasVirtual;
        ~Restore() { clock.SetVirtualTime(wasVirtual); SetDefaultCameraOpenRetryCeiling(-1); }
    } restore{clock, clock.VirtualTime()};
    clock.SetVirtualTime(true);
    auto advance = [&](int ms) { clock.AdvanceTimeBy(std::chrono::milliseconds(ms)); clock.RunPending(); };
    FakeCamera fake;
    fake.Install();
    bool activeResume = false;
    auto host = GetCameraHost();
    host.activeCameraResume = [&] { return activeResume; };
    SetCameraHost(std::move(host));
    CHECK(!kiln_camera_set_default_open_retry(-2));
    CHECK(kiln_camera_set_default_open_retry(750));
    {
        Camera camera("0");
        CHECK(kiln_camera_set_default_open_retry(0)); // Existing binding keeps 750 ms.
        fake.callbacks.onError(CameraState::Error::CameraInUse, "taken");
        advance(499);
        CHECK(fake.opens == 1 && camera.State().type == CameraState::Type::PendingOpen);
        advance(1);
        CHECK(fake.opens == 2 && camera.State().type == CameraState::Type::Opening);
        fake.callbacks.onError(CameraState::Error::CameraInUse, "still taken");
        advance(249);
        CHECK(fake.opens == 2 && camera.State().type == CameraState::Type::PendingOpen);
        advance(1);
        CHECK(fake.opens == 2 && fake.closes == 2 && camera.State().type == CameraState::Type::Closed);
    }
    {
        Camera camera("0");
        fake.callbacks.onError(CameraState::Error::CameraInUse, "taken");
        CHECK(fake.opens == 3 && fake.closes == 3 && camera.State().type == CameraState::Type::Closed);
    }
    activeResume = true;
    {
        Camera camera("0", {.openRetryCeilingMs=200});
        fake.callbacks.onError(CameraState::Error::CameraInUse, "taken while resumed");
        advance(199);
        CHECK(fake.opens == 4 && camera.State().type == CameraState::Type::PendingOpen);
        advance(1);
        CHECK(fake.opens == 4 && fake.closes == 4 && camera.State().type == CameraState::Type::Closed);
    }
    {
        Camera camera("0", {.openRetryCeilingMs=std::numeric_limits<std::int64_t>::max()});
        fake.callbacks.onError(CameraState::Error::CameraInUse, "taken while resumed");
        advance(12000); // Valid within the stock active-resume budget, unlike the ordinary budget.
        CHECK(fake.opens == 6 && camera.State().type == CameraState::Type::Opening);
    }
    auto slowClose = GetCameraHost();
    slowClose.close = [close = slowClose.close, &clock](auto handle) {
        close(handle);
        clock.AdvanceTimeBy(std::chrono::milliseconds(200));
    };
    SetCameraHost(std::move(slowClose));
    {
        Camera camera("0", {.openRetryCeilingMs=125});
        fake.callbacks.onError(CameraState::Error::CameraInUse, "taken and slow to release");
        CHECK(fake.opens == 7 && camera.State().type == CameraState::Type::Closed);
        CHECK(camera.State().error == CameraState::Error::CameraInUse);
    }
}

TEST(CameraDeviceFailureReopensWithoutLosingTheMountedPreviewDeadline) {
    auto& clock = rt::Dispatcher::Main();
    struct Restore { rt::Dispatcher& clock; bool wasVirtual; ~Restore() { clock.SetVirtualTime(wasVirtual); } } restore{clock, clock.VirtualTime()};
    clock.SetVirtualTime(true);
    auto advance = [&](int ms) { clock.AdvanceTimeBy(std::chrono::milliseconds(ms)); clock.RunPending(); };
    FakeCamera fake;
    fake.Install();
    Camera camera("0");
    auto view = camera.PreviewBinding(CameraPreviewStream::Primary).beginSurfaceSetup();
    CHECK(view && fake.callbacks.onDeviceFailure);
    if (!fake.callbacks.onDeviceFailure) return;
    fake.callbacks.onDeviceFailure("camera service recycled");
    CHECK(camera.State().error == CameraState::Error::OtherRecoverable && camera.State().type == CameraState::Type::PendingOpen);
    advance(500);
    CHECK(fake.opens == 2 && fake.closes == 1);
    fake.callbacks.onOpened();
    advance(4999);
    CHECK(camera.State().type == CameraState::Type::Opening);
    advance(1);
    CHECK(camera.State().error == CameraState::Error::StreamConfig && fake.closes == 2);
}
