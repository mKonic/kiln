// CameraX DynamicRangeResolver and the Camera2 dynamic-range profile map.
#include "Check.h"
#include "kiln/media/CameraDynamicRange.h"
#include "kiln/media/CameraHdrVideo.h"
#include "kiln/media/CameraSessionQuery.h"

#include <array>

using namespace kiln::media;

namespace {
    using E = DynamicRangeEncoding;
    constexpr DynamicRange sdr{ E::Sdr, 8 }, hlg{ E::Hlg, 10 }, hdr10{ E::Hdr10, 10 }, dv10{ E::DolbyVision, 10 };
    constexpr std::uint64_t kSdr = 1, kHlg = 2, kHdr10 = 4, kDvRef = 0x10, kDvOem = 0x40;

    auto Resolve(const CameraDynamicRangeCapabilities& caps, std::initializer_list<DynamicRange> requests,
                 std::initializer_list<std::uint64_t> attached = {}) {
        return ResolveCameraDynamicRanges(caps, { requests.begin(), requests.size() }, { attached.begin(), attached.size() });
    }
}

TEST(CameraDynamicRangeUsesRealProfileIdsAndPreservesConstraints) {
    struct Reset { ~Reset() { detail::SetCameraDynamicRangeQuery({}); } } reset;
    detail::SetCameraDynamicRangeQuery([](std::string_view id) -> CameraDynamicRangeCapabilities {
        if (id != "0") return {};
        return { { { dv10, kDvRef }, { dv10, kDvOem, kDvOem, true }, { sdr, kSdr },
                   { hlg, 0x1000 }, { hlg, kHlg }, { hlg, kHlg } }, 0x1000 };
    });
    const auto caps = AvailableCameraDynamicRanges("0");
    CHECK(caps.profiles.size() == 4 && caps.recommendedTenBitProfile == 0);
    CHECK(caps.profiles[2].id == kDvOem && caps.profiles[2].companionMask == kDvOem && caps.profiles[2].extraLatency);
    auto selected = Resolve(caps, { dv10 });
    CHECK(selected && selected->front().id == kDvOem);
    CHECK(AvailableCameraDynamicRanges("missing").profiles.empty());
    CHECK(!detail::Camera2DynamicRange(kSdr | kHlg));
    CHECK((detail::Camera2DynamicRange(0x400) == DynamicRange{ E::DolbyVision, 8 }));
}

TEST(CameraDynamicRangeResolvesSpecifiedPeersBeforeHdrAndSdrDefaults) {
    CameraDynamicRangeCapabilities caps{ { { sdr, kSdr }, { hlg, kHlg }, { hdr10, kHdr10 } }, kHdr10 };
    const DynamicRange anyHdr{ E::HdrUnspecified, 0 };
    auto selected = Resolve(caps, { {}, anyHdr, hlg });
    CHECK(selected && selected->size() == 3 && (*selected)[0].range == hlg && (*selected)[1].range == hlg);
    selected = Resolve(caps, { {}, anyHdr });
    CHECK(selected && (*selected)[0].range == hdr10 && (*selected)[1].range == hdr10);
    selected = Resolve(caps, { {}, { E::Sdr, 0 } });
    CHECK(selected && (*selected)[0].range == sdr && (*selected)[1].range == sdr);
    selected = Resolve(caps, { {} }, { kHlg });
    CHECK(selected && selected->front().range == hlg);
    caps.recommendedTenBitProfile = 0;
    selected = Resolve(caps, { anyHdr });
    CHECK(selected && selected->front().range == hlg);
    CHECK(!Resolve(caps, { { E::HdrUnspecified, 8 } }));
    CHECK(!Resolve(caps, { { E::Sdr, 10 } }));
}

TEST(CameraDynamicRangeHonorsBidirectionalCompanionConstraints) {
    const CameraDynamicRangeCapabilities caps{
        { { sdr, kSdr, kSdr | kHlg }, { hlg, kHlg, kSdr | kHlg }, { hdr10, kHdr10, kHdr10 } }, kHdr10 };
    const DynamicRange anyHdr{ E::HdrUnspecified, 10 };
    auto selected = Resolve(caps, { anyHdr, sdr });
    CHECK(selected && selected->front().range == hlg);
    CHECK(!Resolve(caps, { hdr10, sdr }));
    CHECK(!Resolve(caps, { hdr10 }, { kSdr }));
    CHECK(!Resolve(caps, {}, { kSdr, kHdr10 }));
    CHECK(!Resolve(caps, {}, { 0x1000 }));
    auto same = Resolve(caps, { hdr10, {} });
    CHECK(same && (*same)[1].range == hdr10);
    // Unknown bits in a nonempty companion mask are not permission to mix known profiles.
    const CameraDynamicRangeCapabilities unknown{{ { sdr, kSdr }, { hlg, kHlg, 0x1000 } }};
    CHECK(!Resolve(unknown, { sdr, hlg }));
}

TEST(CameraHdrVideoRequiresAnEncoderForTheSameDeclaredCameraRange) {
    const CameraDynamicRangeCapabilities camera{
        { { sdr, kSdr, kSdr | kHlg }, { hlg, kHlg }, { hdr10, kHdr10, kHdr10 } }, kHdr10 };
    const HdrVideoProfile hd{ Quality::Hd, { 1280, 720 }, hlg, "codec", "video/hevc", 2, 30, 5'000'000, 1, 30'000'000 };
    auto fhd = hd;
    fhd.quality = Quality::Fhd;
    fhd.size = { 1920, 1080 };
    auto hdr10Encoder = fhd;
    hdr10Encoder.range = hdr10;
    hdr10Encoder.codecProfile = 4096;
    const std::array profiles{ hd, fhd, hdr10Encoder };
    auto selected = SelectHdrVideoProfile(camera, profiles, {}, {});
    CHECK(selected && selected->camera.id == kHdr10 && selected->encoder == hdr10Encoder);
    const std::array preview{ kSdr };
    selected = SelectHdrVideoProfile(camera, profiles, {}, {}, preview);
    CHECK(selected && selected->camera.id == kHlg && selected->encoder == fhd);
    CHECK(!SelectHdrVideoProfile(camera, profiles, {}, hdr10, preview));
    CHECK(!SelectHdrVideoProfile(camera, profiles, {}, sdr));
    CHECK(!SelectHdrVideoProfile(camera, {}, {}, hlg));
    CHECK(!SelectHdrVideoProfile(camera, std::span(&hd, 1), {}, hdr10));
    selected = SelectHdrVideoProfile(camera, profiles, { .qualities = { Quality::Hd } }, hlg);
    CHECK(selected && selected->encoder == hd);
    // An attached HDR profile can constrain negotiation even if there is no encoder for it.
    auto mix = camera;
    mix.profiles[2].companionMask = kHdr10 | kHlg;
    const std::array existing{ kHdr10 };
    selected = SelectHdrVideoProfile(mix, std::span(&hd, 1), {}, {}, existing);
    CHECK(selected && selected->camera.id == kHlg);
}

TEST(CameraHdrVideoValidatesExactAeRangeAndEncoderRateTogether) {
    struct Reset { ~Reset() { SetCameraHost({}); detail::SetCameraDynamicRangeQuery({}); detail::SetHdrVideoQuery({}); } } reset;
    detail::SetCameraDynamicRangeQuery([](std::string_view) {
        return CameraDynamicRangeCapabilities{ { { sdr, kSdr }, { hlg, kHlg } }, kHlg };
    });
    const HdrVideoProfile profile{ Quality::Hd, {1280, 720}, hlg, "hevc", "video/hevc", 2, 60, 12'000'000, 1, 30'000'000 };
    int queried = 0, opens = 0;
    bool stale = true;
    detail::SetHdrVideoQuery([&](std::string_view, int fps, HdrVideoProfileSource) {
        queried = fps;
        auto candidate = profile;
        if (stale) candidate.frameRate = 30;
        return std::vector{candidate};
    });
    CameraHost::Callbacks events;
    RecordingCallbacks recorder;
    std::optional<RecordingConfig> config;
    const auto target = std::pair{30, 60};
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{ { .id = "0", .lowLightBoostAvailable = true,
            .previewStabilizationAvailable = true, .targetFrameRateRanges = {{30, 60}} } }; },
        .configure = [&](std::uint64_t, const auto&, const CameraRequest& request) {
            CHECK(request.targetFrameRate == target && request.stabilization == StabilizationMode::Preview);
            return true;
        },
        .close = [](std::uint64_t) {},
        .startRecording = [&](std::uint64_t, const RecordingConfig& chosen, RecordingCallbacks callbacks) {
            config = chosen;
            recorder = std::move(callbacks);
            return std::uint64_t(2);
        },
        .openHdrVideo = [&](const std::string&, const HdrVideoSelection& selection, bool preview, CameraHost::Callbacks callbacks) {
            CHECK(selection.camera.id == kHlg && selection.encoder == profile && !preview);
            ++opens;
            events = std::move(callbacks);
            return std::uint64_t(1);
        },
    });
    CameraOptions options{ .videoCapture = VideoCaptureOptions{}, .hdrVideo = HdrVideoOptions{ .range = hlg },
        .previewStabilizationEnabled = true, .targetFrameRate = target };
    Camera wrongCodec("0", options);
    CHECK(!opens && queried == 60 && wrongCodec.State().error == CameraState::Error::StreamConfig);
    stale = false;
    options.targetFrameRate = std::pair{60, 60};
    Camera wrongCamera("0", options);
    CHECK(!opens && wrongCamera.State().error == CameraState::Error::StreamConfig);
    options.targetFrameRate = target;
    Camera camera("0", options);
    CHECK(opens == 1 && !camera.Info().lowLightBoostAvailable);
    if (!events.onOpened) return;
    events.onOpened();
    auto take = camera.StartRecording({ .file = "hdr-rate.mp4" }, false, {});
    CHECK(config && config->frameRate == 60 && config->videoBitrate == profile.bitRate && config->hdrEncoder && config->hdrEncoder->range == hlg);
    if (recorder.onFinished) recorder.onFinished(VideoRecordEvent::Error::None, {}, {});
}

TEST(CameraHdrVideoViewPortKeepsTheNamedCodecAndSensorInput) {
    namespace ui = kiln::ui;
    struct Reset {
        ~Reset() { SetCameraHost({}); detail::SetCameraDynamicRangeQuery({}); detail::SetHdrVideoQuery({}); detail::SetCameraSessionQuery({}); }
    } reset;
    const HdrVideoProfile encoder{Quality::Hd, {1280,720}, hlg, "negotiated.hevc", "video/hevc", 2, 30, 6'000'000, 1, 30'000'000};
    detail::SetCameraDynamicRangeQuery([](auto) {
        return CameraDynamicRangeCapabilities{{{sdr,kSdr}, {hlg,kHlg}}, kHlg};
    });
    detail::SetHdrVideoQuery([&](auto, int, auto) { return std::vector{encoder}; });
    int graphQueries = 0;
    detail::SetCameraSessionQuery([&](auto, std::span<const CameraSessionStream> targets, const CameraSessionParameters& parameters) {
        ++graphQueries;
        CHECK((parameters.targetFps == std::pair{30,30}));
        CHECK((targets.size() == 1 && targets[0].kind == CameraSessionStreamKind::ProcessedVideo &&
            targets[0].size == encoder.size && targets[0].dynamicRangeProfile == kHlg));
        return CameraSessionSupport::Supported;
    });
    for (int mode = 0; mode < 3; ++mode) {
        const bool companion = mode == 1, grouped = mode == 2;
        CameraHost::Callbacks events;
        RecordingCallbacks recorder;
        std::optional<RecordingConfig> config;
        int queries = 0, starts = 0;
        bool replaceCodec = true;
        SetCameraHost({
            .cameras = [] { return std::vector<CameraInfo>{{.id="0", .sensorOrientation=90, .previewSizes={{720,720}, {1280,720}},
                .activeArray={0,0,4000,3000}, .targetFrameRateRanges={{30,30}}}}; },
            .open = [](auto, auto) { CHECK(false); return std::uint64_t(0); },
            .configure = [](auto, const auto&, const auto&) { return true; },
            .close = [](auto) {},
            .startRecording = [&](auto source, const RecordingConfig& c, RecordingCallbacks cb) {
                CHECK(source == 17);
                ++starts;
                config = c;
                recorder = std::move(cb);
                return std::uint64_t(9);
            },
            .stopRecording = [&](auto) { if (recorder.onFinished) recorder.onFinished(VideoRecordEvent::Error::None, {}, "hdr.mp4"); },
            .openHdrVideo = [&](auto, const HdrVideoSelection& selection, bool withPreview, CameraHost::Callbacks callbacks) {
                CHECK(selection.camera.id == kHlg && selection.encoder == encoder && withPreview == companion);
                events = std::move(callbacks);
                return std::uint64_t(17);
            },
            .selectNamedRecordingCrop = [&](std::string_view mime, std::string_view codec, ui::IntSize desired, ui::IntSize maximum, int rate) {
                ++queries;
                CHECK((mime == encoder.mimeType && codec == encoder.codecName && desired == ui::IntSize{720,720} &&
                    maximum == encoder.size && rate == encoder.frameRate));
                return CameraHost::RecordingCropEncoder{replaceCodec ? "other.hevc" : encoder.codecName, {718,720}};
            },
        });
        CameraOptions options{.videoCapture=VideoCaptureOptions{.mirrorMode=MirrorMode::On},
            .viewPort=CameraViewPort{.aspectRatio={1,1}, .targetRotationDegrees=90, .scale=ViewPortScale::FillStart}};
        if (grouped) options.featureGroup = OrdinaryCameraFeatureGroup{.required={CameraGroupDynamicRange::Hlg10}, .videoOnly=true};
        else options.hdrVideo = HdrVideoOptions{.range=hlg, .withSdrPreview=companion};
        if (companion) options.previewResolutionSelector = ResolutionSelector{.strategy=ResolutionStrategy{{720,720}, ResolutionFallback::None}};
        Camera camera("0", options);
        CHECK((events.onOpened && camera.PreviewSize() == (companion ? ui::IntSize{720,720} : ui::IntSize{})));
        if (!events.onOpened) return;
        int preview = 0;
        const auto binding = camera.PreviewBinding(CameraPreviewStream::Primary);
        if (companion) binding.update({&preview}, camera.PreviewSize(), true);
        events.onOpened();
        std::optional<VideoRecordEvent::Error> refusal;
        auto rejected = camera.StartRecording({.file="hdr.mp4"}, false, [&](const VideoRecordEvent& event) {
            if (event.type == VideoRecordEvent::Type::Finalize) refusal = event.error;
        });
        CHECK(!refusal && queries == 1 && starts == 0);
        kiln::rt::Dispatcher::Main().RunPending();
        CHECK(!rejected.Active() && refusal == VideoRecordEvent::Error::RecorderError);
        CHECK(camera.SelectedVideoQuality() == encoder.quality);
        replaceCodec = false;
        auto take = camera.StartRecording({.file="hdr.mp4"}, false, {});
        CHECK(camera.SelectedVideoQuality() == encoder.quality);
        CHECK(take.Active() && starts == 1 && queries == 2 && config);
        if (!config) return;
        const int left = companion ? 161 : 1;
        CHECK((config->sensorInputSize == encoder.size && config->sensorCrop == ui::IntRect{left,0,left+718,720} &&
            config->size == ui::IntSize{718,720}));
        CHECK(config->hdrEncoder && config->hdrEncoder->name == encoder.codecName && config->hdrEncoder->codecProfile == encoder.codecProfile &&
            config->hdrEncoder->range == hlg && config->frameRate == encoder.frameRate && !config->processor && !config->compositor);
        CHECK(config->displayMirrored && config->orientationHint == 90);
        if (companion) {
            binding.update({&preview}, {}, false);
            CHECK(take.Active() && starts == 1 && queries == 2);
        }
        take.Stop();
    }
    CHECK(graphQueries == 1);
}

TEST(CameraHdrMeteringUsesTheNegotiatedProfileAndRequiresAValidatedPair) {
    namespace ui = kiln::ui;
    struct Reset {
        ~Reset() { SetCameraHost({}); detail::SetCameraDynamicRangeQuery({}); detail::SetHdrVideoQuery({}); detail::SetCameraSessionQuery({}); }
    } reset;
    const HdrVideoProfile encoder{Quality::Hd, {1280,720}, hlg, "hevc", "video/hevc", 2, 30, 6'000'000, 1, 30'000'000};
    detail::SetCameraDynamicRangeQuery([](auto) { return CameraDynamicRangeCapabilities{{{sdr,kSdr}, {hlg,kHlg}}, kHlg}; });
    detail::SetHdrVideoQuery([&](auto, int, auto) { return std::vector{encoder}; });
    CameraHost::Callbacks events;
    CameraOutputs configured;
    int queries = 0;
    bool admit = true;
    detail::SetCameraSessionQuery([&](auto, std::span<const CameraSessionStream> streams, const auto& params) {
        ++queries;
        CHECK((params.targetFps == std::pair{30,30} && streams.size() == 2));
        if (streams.size() != 2) return CameraSessionSupport::Unknown;
        CHECK(streams[0].kind == CameraSessionStreamKind::Recorder && streams[0].size == encoder.size && streams[0].dynamicRangeProfile == kHlg);
        CHECK((streams[1].kind == CameraSessionStreamKind::PrivateAnalysis && streams[1].size == ui::IntSize{640,480} && streams[1].dynamicRangeProfile == kHlg));
        return admit ? CameraSessionSupport::Supported : CameraSessionSupport::Unknown;
    });
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{{.id="0", .previewSizes={{640,480}}}}; },
        .configure = [&](auto, const CameraOutputs& out, const auto&) { configured = out; return true; },
        .close = [](auto) {},
        .openHdrVideo = [&](auto, auto const& selected, bool companion, CameraHost::Callbacks callbacks) {
            CHECK(selected.camera.id == kHlg && selected.encoder == encoder && !companion);
            events = std::move(callbacks);
            return std::uint64_t(42);
        },
        .meteringSizes = [](const auto&, int fps) { CHECK(fps == 30); return std::vector<ui::IntSize>{{640,480}}; },
    });
    CameraOptions opts{.videoCapture=VideoCaptureOptions{}, .hdrVideo=HdrVideoOptions{.range=hlg}};
    for (const bool supported : {true,false}) {
        admit = supported;
        Camera camera("0", opts);
        CHECK(events.onOpened);
        if (!events.onOpened) return;
        events.onOpened();
        CHECK(camera.State().type == CameraState::Type::Open && !configured.preview.nativeWindow);
        CHECK(configured.meteringProfile == kHlg && configured.meteringSize.width == (supported ? 640 : 0));
        CHECK(!camera.ResolutionInfo(CameraResolutionOutput::Preview));
    }
    CHECK(queries == 2);
}

TEST(CameraHdrVideoRequiresAnExplicitlyCompatibleSurfaceEffect) {
    namespace ui = kiln::ui;
    struct Reset { ~Reset() { SetCameraHost({}); detail::SetCameraDynamicRangeQuery({}); detail::SetHdrVideoQuery({}); detail::SetCameraSessionQuery({}); } } reset;
    struct Effect final : SurfaceProcessor {
        bool supportsHlg = false, supportsCrop = false;
        bool SupportsOutputCrop() const override { return supportsCrop; }
        int window = 0, starts = 0, stops = 0, updates = 0;
        std::optional<Stream> stream;
        bool SupportsDynamicRange(DynamicRange range) const override { return supportsHlg && range == hlg; }
        kiln::ui::PlatformSurface Start(const Stream& s) override { stream = s; ++starts; return {&window}; }
        bool UpdateOutputTransform(const Stream& s) override {
            CHECK(stream && s.output == stream->output && s.dynamicRange == stream->dynamicRange);
            stream = s;
            ++updates;
            return true;
        }
        void Stop(const Stream& s) override { CHECK(stream && s.output == stream->output); ++stops; }
    };
    auto effect = std::make_shared<Effect>();
    using Kind = CameraEffectTargets;
    auto configEffect = std::make_shared<CameraEffect>(CameraEffect{
        .targets = Kind::VideoCapture, .surfaceProcessor = effect, .inputIsSurfaceTexture = true});
    const HdrVideoProfile encoder{Quality::Fhd, {1920,1080}, hlg, "chosen.hevc", "video/hevc", 2, 30, 6'000'000, 1, 30'000'000};
    detail::SetCameraDynamicRangeQuery([](std::string_view) {
        return CameraDynamicRangeCapabilities{{{sdr,kSdr}, {hlg,kHlg}, {hdr10,kHdr10}}, kHdr10};
    });
    detail::SetHdrVideoQuery([&](auto, int, HdrVideoProfileSource) {
        auto other = encoder;
        other.range = hdr10;
        other.codecProfile = 4096;
        return std::vector{encoder, other};
    });
    CameraHost::Callbacks events;
    RecordingCallbacks recordEvents;
    int opened = 0, codec = 0, hint = 0;
    ui::IntRect inputCrop;
    std::shared_ptr<detail::CameraCompositor> processor;
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{{.id="0", .sensorOrientation=90, .activeArray={0,0,4000,3000}, .targetFrameRateRanges={{30,30}}}}; },
        .open = [](const auto&, auto) { CHECK(false); return std::uint64_t(0); },
        .configure = [](auto, const auto&, const auto&) { return true; },
        .close = [](auto) {},
        .startRecording = [&](auto, const RecordingConfig& c, RecordingCallbacks callbacks) {
            CHECK(c.hdrEncoder && c.hdrEncoder->range == hlg && c.processor && !c.compositor);
            processor = c.processor;
            hint = c.orientationHint;
            inputCrop = c.sensorCrop;
            detail::CameraLayerTransforms transforms{};
            transforms[0] = detail::RecordingBufferTransform(c.pixelRotation, c.orientationHint, c.sensorCrop, c.displayMirrored);
            CHECK(processor && processor->SetEncoder({&codec}, transforms));
            CHECK(processor && processor->Input(0).nativeWindow == &effect->window);
            recordEvents = std::move(callbacks);
            return std::uint64_t(3);
        },
        .stopRecording = [&](auto) { CHECK(processor && processor->SetEncoder({}, {})); },
        .openHdrVideo = [&](auto, const HdrVideoSelection& chosen, bool preview, CameraHost::Callbacks callbacks) {
            CHECK(chosen.encoder == encoder && !preview);
            ++opened;
            events = std::move(callbacks);
            return std::uint64_t(2);
        },
        .setRecordingMirror = [&](auto id, bool mirror) {
            CHECK(id == 3);
            detail::CameraLayerTransforms transforms{};
            transforms[0] = detail::RecordingBufferTransform(0, hint, inputCrop, mirror);
            return processor && processor->SetEncoder({&codec}, transforms);
        },
        .selectNamedRecordingCrop = [&](auto mime, auto name, ui::IntSize desired, ui::IntSize maximum, int fps) {
            CHECK((mime == encoder.mimeType && name == encoder.codecName && desired == ui::IntSize{1080,1080} &&
                maximum == encoder.size && fps == encoder.frameRate));
            return CameraHost::RecordingCropEncoder{encoder.codecName, {1078,1080}};
        },
    });
    CameraOptions options{.videoCapture = VideoCaptureOptions{}, .effects = {configEffect}, .hdrVideo = HdrVideoOptions{}};
    { const Camera rejected("0", options); CHECK(rejected.State().error == CameraState::Error::StreamConfig && !opened); }
    effect->supportsHlg = true;
    Camera camera("0", options);
    CHECK(opened == 1 && events.onOpened && !effect->starts);
    if (!events.onOpened) return;
    events.onOpened();
    auto recording = camera.StartRecording(FileOutputOptions{.file="hdr-effect.mp4"}, false, {});
    CHECK(recording.Active() && effect->starts == 1 && effect->stream && effect->stream->output.nativeWindow == &codec &&
        effect->stream->dynamicRange == hlg && effect->stream->cameraProfile == kHlg && effect->stream->sensorOrientation == 90);
    CHECK(camera.SetVideoMirrorMode(MirrorMode::On));
    CHECK(effect->updates == 1 && effect->starts == 1 && effect->stops == 0 && recording.Active());
    CHECK(effect->stream && effect->stream->outputMirroredVertically && !effect->stream->outputMirrored);
    recording.Stop();
    CHECK(effect->stops == 1);
    if (processor) processor->Close();
    CHECK(effect->stops == 1);
    if (recordEvents.onFinished) recordEvents.onFinished(VideoRecordEvent::Error::None, {}, {});
    int queried = 0;
    detail::SetCameraSessionQuery([&](auto, std::span<const CameraSessionStream> targets, const CameraSessionParameters&) {
        CHECK(targets.size() == 1 && targets[0].kind == CameraSessionStreamKind::ProcessedVideo &&
              targets[0].size == encoder.size && targets[0].dynamicRangeProfile == kHlg);
        ++queried;
        return CameraSessionSupport::Supported;
    });
    options.hdrVideo.reset();
    options.featureGroup = OrdinaryCameraFeatureGroup{ .required = {CameraGroupDynamicRange::Hlg10}, .videoOnly = true };
    const Camera grouped("0", options);
    CHECK(queried == 1 && opened == 2 && grouped.VideoSize() == encoder.size);
    options.featureGroup.reset();
    options.hdrVideo = HdrVideoOptions{.range=hlg};
    options.viewPort = CameraViewPort{.aspectRatio={1,1}};
    { const Camera denied("0", options); CHECK(denied.State().error == CameraState::Error::StreamConfig && opened == 2); }
    effect->supportsCrop = true;
    Camera cropped("0", options);
    CHECK(opened == 3 && events.onOpened);
    if (!events.onOpened) return;
    events.onOpened();
    auto clip = cropped.StartRecording({.file="hdr-effect-crop.mp4"}, false, {});
    CHECK((clip.Active() && effect->stream && effect->stream->size == encoder.size &&
        effect->stream->outputSize == ui::IntSize{1078,1080} && effect->stream->outputCrop == ui::IntRect{421,0,1499,1080}));
    CHECK(cropped.SetVideoMirrorMode(MirrorMode::On));
    CHECK((effect->stream && effect->stream->outputCrop == ui::IntRect{421,0,1499,1080} && effect->stream->outputMirroredVertically));
    clip.Stop();
}

TEST(CameraHdrVideoCanOptInToCodecDiscoveredQualities) {
    struct Reset { ~Reset() { SetCameraHost({}); detail::SetCameraDynamicRangeQuery({}); detail::SetHdrVideoQuery({}); } } reset;
    const auto discovered = HdrVideoProfile{Quality::Fhd, {1920,1080}, dv10, "dv", "video/dolby-vision",
        256, 30, 9'000'000, 1, 20'000'000};
    detail::SetCameraDynamicRangeQuery([](std::string_view) {
        return CameraDynamicRangeCapabilities{{{sdr, kSdr}, {hdr10, kHdr10}, {dv10, kDvOem}}, kHdr10};
    });
    int explored = 0, declared = 0, opened = 0;
    detail::SetHdrVideoQuery([&](std::string_view id, int fps, HdrVideoProfileSource source) {
        CHECK(id == "0" && !fps);
        if (source == HdrVideoProfileSource::CamcorderProfile) { ++declared; return std::vector<HdrVideoProfile>{}; }
        ++explored;
        return std::vector{discovered};
    });
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{{.id = "0"}}; },
        .configure = [](auto, const auto&, const auto&) { return true; },
        .close = [](auto) {},
        .openHdrVideo = [&](const std::string&, const HdrVideoSelection& selection, bool, auto) {
            CHECK(selection.camera.id == kDvOem && selection.encoder == discovered);
            ++opened;
            return std::uint64_t(1);
        },
    });
    CHECK(AvailableHdrVideoProfiles("0").empty() && declared == 1 && !explored);
    CHECK(AvailableHdrVideoProfiles("0", HdrVideoProfileSource::CodecCapabilities) == std::vector{discovered});
    CameraOptions options{ .videoCapture = VideoCaptureOptions{}, .hdrVideo = HdrVideoOptions{} };
    const Camera unsupported("0", options);
    CHECK(!opened && unsupported.State().error == CameraState::Error::StreamConfig);
    options.videoCapture->hdrProfileSource = HdrVideoProfileSource::CodecCapabilities;
    const Camera camera("0", options);
    CHECK(opened == 1 && camera.VideoSize() == discovered.size && declared == 2 && explored == 2);
}

TEST(CameraHdrVideoOpensOnlyTheSelectedProfileAndConfiguresItsEncoder) {
    struct Reset { ~Reset() { SetCameraHost({}); detail::SetCameraDynamicRangeQuery({}); detail::SetHdrVideoQuery({}); } } reset;
    const HdrVideoProfile encoder{ Quality::Hd, { 1280, 720 }, hlg, "chosen.hevc", "video/hevc", 2, 24, 6'000'000, 1'000'000, 30'000'000 };
    detail::SetCameraDynamicRangeQuery([](std::string_view) {
        return CameraDynamicRangeCapabilities{ { { sdr, kSdr, kSdr }, { hlg, kHlg, kHlg } }, kHlg };
    });
    detail::SetHdrVideoQuery([&](std::string_view id, int fps, HdrVideoProfileSource) { CHECK(fps == 0); return id == "0" ? std::vector{ encoder } : std::vector<HdrVideoProfile>{}; });
    CameraHost::Callbacks cameraEvents;
    RecordingCallbacks recordingEvents;
    std::optional<RecordingConfig> config;
    int legacy = 0, opened = 0, closed = 0, stopped = 0;
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{ { .id = "0" } }; },
        .open = [&](const auto&, auto) { ++legacy; return std::uint64_t(1); },
        .configure = [](std::uint64_t id, const auto& outputs, const auto&) { return id == 2 && !outputs.preview.nativeWindow; },
        .close = [&](std::uint64_t id) { CHECK(id == 2); ++closed; },
        .startRecording = [&](std::uint64_t id, const RecordingConfig& selected, RecordingCallbacks callbacks) {
            CHECK(id == 2);
            config = selected;
            recordingEvents = std::move(callbacks);
            return std::uint64_t(3);
        },
        .stopRecording = [&](std::uint64_t id) { CHECK(id == 3); ++stopped; },
        .openHdrVideo = [&](const std::string& id, const HdrVideoSelection& selection, bool preview, CameraHost::Callbacks callbacks) {
            CHECK(id == "0" && selection.camera.id == kHlg && selection.encoder == encoder && !preview);
            ++opened;
            cameraEvents = std::move(callbacks);
            return std::uint64_t(2);
        },
    });
    CameraOptions options{ .videoCapture = VideoCaptureOptions{}, .hdrVideo = HdrVideoOptions{} };
    Camera unsupported("1", options);
    CHECK(unsupported.State().error == CameraState::Error::StreamConfig && opened == 0 && legacy == 0);
    options.hdrVideo->withSdrPreview = true;
    Camera incompatible("0", options);
    CHECK(incompatible.State().error == CameraState::Error::StreamConfig && opened == 0 && legacy == 0);
    options.hdrVideo->withSdrPreview = false;
    {
        Camera camera("0", options);
        CHECK(opened == 1 && legacy == 0 && camera.VideoSize() == encoder.size && camera.PreviewSize().width == 0);
        if (!cameraEvents.onOpened) return;
        cameraEvents.onOpened();
        auto take = camera.StartRecording({ .file = "hdr.mp4" }, false, {});
        CHECK(take.Active() && config && config->hdrEncoder && config->hdrEncoder->range == hlg);
        CHECK(config && config->frameRate == 24 && config->videoBitrate == 6'000'000);
        CHECK(config && config->hdrEncoder && config->hdrEncoder->name == "chosen.hevc" && config->hdrEncoder->codecProfile == 2);
        take.Stop();
        if (recordingEvents.onFinished) recordingEvents.onFinished(VideoRecordEvent::Error::None, {}, "hdr.mp4");
    }
    CHECK(opened == 1 && closed == 1 && stopped == 1);
}

TEST(CameraVideoOnlyGroupMatchesTheExactHlgEncoderAndBacktracks) {
    struct Reset {
        ~Reset() { SetCameraHost({}); detail::SetCameraDynamicRangeQuery({}); detail::SetHdrVideoQuery({}); detail::SetCameraSessionQuery({}); }
    } reset;
    using Kind = CameraSessionStreamKind;
    const HdrVideoProfile hd{Quality::Hd, {1280, 720}, hlg, "codec.hevc", "video/hevc", 2, 60, 10'000'000, 1, 30'000'000};
    auto fhd = hd;
    fhd.quality = Quality::Fhd;
    fhd.size = {1920, 1080};
    detail::SetCameraDynamicRangeQuery([](std::string_view) {
        return CameraDynamicRangeCapabilities{ { {sdr, kSdr}, {hlg, kHlg} }, kHlg };
    });
    detail::SetHdrVideoQuery([&](std::string_view, int fps, HdrVideoProfileSource) {
        CHECK(fps == 60);
        return std::vector{hd, fhd};
    });
    int hdr = 0, ordinary = 0, queries = 0;
    CameraHost::Callbacks events;
    RecordingCallbacks recorder;
    std::optional<RecordingConfig> config;
    const auto rate = std::pair{60, 60};
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{ { .id = "0", .previewSizes = {{1920,1080},{1280,720}},
            .previewStabilizationAvailable = true, .targetFrameRateRanges = {{60,60}} } }; },
        .open = [&](const std::string&, CameraHost::Callbacks callbacks) {
            ++ordinary;
            events = std::move(callbacks);
            return std::uint64_t(1);
        },
        .configure = [&](std::uint64_t, const CameraOutputs& outputs, const CameraRequest& request) {
            CHECK(!outputs.preview.nativeWindow && request.targetFrameRate == rate && request.stabilization == StabilizationMode::Preview);
            return true;
        },
        .close = [](std::uint64_t) {},
        .startRecording = [&](std::uint64_t, const RecordingConfig& chosen, RecordingCallbacks callbacks) {
            config = chosen;
            recorder = std::move(callbacks);
            return std::uint64_t(3);
        },
        .openHdrVideo = [&](const std::string&, const HdrVideoSelection& selection, bool preview, CameraHost::Callbacks callbacks) {
            CHECK(!preview && selection.camera.id == kHlg && selection.encoder == hd);
            ++hdr;
            events = std::move(callbacks);
            return std::uint64_t(2);
        },
    });
    bool supportHdr = true;
    detail::SetCameraSessionQuery([&](std::string_view, std::span<const CameraSessionStream> streams, const CameraSessionParameters& params) {
        ++queries;
        const auto expected = streams.front().dynamicRangeProfile == kHlg ? Kind::Recorder : Kind::Encoder;
        CHECK(streams.size() == 1 && streams.front().kind == expected && params.targetFps == rate &&
              params.stabilization == StabilizationMode::Preview && !params.highSpeed);
        const auto& target = streams.front();
        if (target.dynamicRangeProfile == kHlg) {
            if (!supportHdr) return CameraSessionSupport::Unknown;
            return target.size == hd.size ? CameraSessionSupport::Supported : CameraSessionSupport::Unsupported;
        }
        CHECK(target.dynamicRangeProfile == kSdr);
        return CameraSessionSupport::Supported;
    });
    constexpr auto feature = CameraGroupDynamicRange::Hlg10;
    CameraOptions options{ .videoCapture = VideoCaptureOptions{}, .featureGroup = OrdinaryCameraFeatureGroup{
        .required = {rate, StabilizationMode::Preview, feature}, .videoOnly = true } };
    {
        Camera camera("0", options);
        CHECK(hdr == 1 && ordinary == 0 && queries == 2 && !camera.PreviewSize().width && camera.VideoSize() == hd.size);
        if (!events.onOpened) return;
        events.onOpened();
        auto take = camera.StartRecording({ .file = "hlg-group.mp4" }, false, {});
        CHECK(config && config->hdrEncoder && config->hdrEncoder->range == hlg && config->frameRate == 60 && config->size == hd.size);
        if (recorder.onFinished) recorder.onFinished(VideoRecordEvent::Error::None, {}, {});
    }
    options.featureGroup->required.push_back(Quality::Fhd);
    Camera fixed("0", options);
    CHECK(fixed.State().error == CameraState::Error::StreamConfig && queries == 3 && hdr == 1 && !ordinary);
    supportHdr = false;
    options.featureGroup->required.pop_back();
    Camera unknown("0", options);
    CHECK(unknown.State().error == CameraState::Error::StreamConfig && queries == 5 && !ordinary);
    options.featureGroup->videoOnly = false;
    Camera noSdrPreview("0", options);
    CHECK(noSdrPreview.State().error == CameraState::Error::StreamConfig && queries == 5 && !ordinary);
    options.featureGroup->videoOnly = true;
    options.featureGroup->required.pop_back();
    options.featureGroup->preferred = {feature};
    Camera fallback("0", options);
    CHECK(hdr == 1 && ordinary == 1 && queries == 8 && !fallback.PreviewSize().width && fallback.VideoSize() == fhd.size);
    events.onOpened();
    auto take = fallback.StartRecording({ .file = "sdr-group.mp4" }, false, {});
    CHECK(config && !config->hdrEncoder && config->frameRate == 60 && config->size == fhd.size);
    if (recorder.onFinished) recorder.onFinished(VideoRecordEvent::Error::None, {}, {});
}

TEST(CameraSamsungPrefersWidescreenOnlyWithTenBitHdrVideo) {
    struct Reset { ~Reset() { SetCameraHost({}); detail::SetCameraDynamicRangeQuery({}); detail::SetHdrVideoQuery({}); } } reset;
    static constexpr DynamicRange dv8{E::DolbyVision, 8};
    constexpr std::uint64_t kDv8 = 0x100;
    constexpr auto companions = kSdr | kHlg | kDv8;
    detail::SetCameraDynamicRangeQuery([](std::string_view) {
        return CameraDynamicRangeCapabilities{{{sdr, kSdr, companions}, {hlg, kHlg, companions}, {dv8, kDv8, companions}}, kHlg};
    });
    detail::SetHdrVideoQuery([](std::string_view, int, HdrVideoProfileSource) {
        return std::vector<HdrVideoProfile>{
            {Quality::Hd, {1280,720}, hlg, "hevc", "video/hevc", 2, 30, 5'000'000, 1, 30'000'000},
            {Quality::Hd, {1280,720}, dv8, "dv", "video/dolby-vision", 256, 30, 5'000'000, 1, 30'000'000},
        };
    });
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{
            { .id = "samsung", .previewSizes = {{640,480}, {1280,720}}, .hdrVideoNeedsMatchingPreview = true },
            { .id = "other", .previewSizes = {{640,480}, {1280,720}} },
        }; },
        .open = [](const auto&, auto) { return std::uint64_t(1); },
        .configure = [](auto, const auto&, const auto&) { return true; },
        .close = [](auto) {},
        .openHdrVideo = [](const auto&, const auto&, bool, auto) { return std::uint64_t(2); },
    });
    constexpr kiln::ui::IntSize standard{640,480}, hd{1280,720};
    CameraOptions options{ .videoCapture = VideoCaptureOptions{}, .hdrVideo = HdrVideoOptions{ .range = hlg, .withSdrPreview = true } };
    CHECK(Camera("samsung", options).PreviewSize() == hd);
    CHECK(Camera("other", options).PreviewSize() == standard);
    options.hdrVideo->range = dv8;
    CHECK(Camera("samsung", options).PreviewSize() == standard);
    options.hdrVideo->withSdrPreview = false;
    CHECK(Camera("samsung", options).PreviewSize() == kiln::ui::IntSize{});
    options.hdrVideo.reset();
    CHECK(Camera("samsung", options).PreviewSize() == standard);
}


TEST(CameraStockHlgViewPortKeepsTheSensorRasterAndRetiringDisplayLease) {
    namespace ui = kiln::ui;
    struct Reset {
        ~Reset() { SetCameraHost({}); detail::SetCameraDynamicRangeQuery({}); detail::SetHdrVideoQuery({}); detail::SetCameraSessionQuery({}); }
    } reset;
    struct Stage final : detail::CameraCompositor {
        int window = 0;
        int& stopped;
        ui::PlatformSurface& output;
        detail::CameraLayerTransform& transform;
        explicit Stage(int& destroyed, ui::PlatformSurface& surface, detail::CameraLayerTransform& t)
            : stopped(destroyed), output(surface), transform(t) {}
        ~Stage() override { ++stopped; }
        ui::PlatformSurface Input(int) const override { return {const_cast<int*>(&window)}; }
        bool SetPreview(ui::PlatformSurface surface, const detail::CameraLayerTransforms& t) override {
            output = surface;
            transform = t[0];
            return true;
        }
        bool SetEncoder(ui::PlatformSurface, const detail::CameraLayerTransforms&) override { CHECK(false); return false; }
        bool SetComposition(std::span<const CameraCompositionSettings> layers) override { return layers.size() == 1; }
        void Close() override {}
    };
    constexpr ui::IntSize input{1280,720};
    constexpr ui::IntRect proposed{160,0,1120,720};
    const HdrVideoProfile codec{Quality::Hd, input, hlg, "hevc", "video/hevc", 2, 30, 6'000'000, 1, 30'000'000};
    detail::SetCameraDynamicRangeQuery([](auto) { return CameraDynamicRangeCapabilities{{{sdr,kSdr}, {hlg,kHlg}}, kHlg}; });
    detail::SetHdrVideoQuery([&](auto, int, auto) { return std::vector{codec}; });
    int queries = 0;
    detail::SetCameraSessionQuery([&](auto, std::span<const CameraSessionStream> streams, const auto&) {
        ++queries;
        CHECK(streams.size() == 2);
        if (streams.size() == 2) {
            CHECK(streams[0].kind == CameraSessionStreamKind::ProcessedPreview && streams[1].kind == CameraSessionStreamKind::ProcessedVideo);
            for (const auto& s : streams) CHECK(s.size == input && s.dynamicRangeProfile == kHlg);
        }
        return CameraSessionSupport::Supported;
    });
    CameraHost::Callbacks events;
    CameraOutputs current;
    std::vector<std::shared_ptr<void>> producers;
    std::vector<kiln::Function<void()>> errors;
    ui::PlatformSurface output;
    detail::CameraLayerTransform transform;
    int stages = 0, destroyed = 0;
    RecordingCallbacks recorder;
    std::optional<RecordingConfig> received;
    SetCameraHost({
        .cameras = [&] { return std::vector<CameraInfo>{{.id="0", .facing=LensFacing::Front, .sensorOrientation=90,
            .previewSizes={input}, .activeArray={0,0,4000,3000}, .targetFrameRateRanges={{30,30}}}}; },
        .open = [](auto, auto) { CHECK(false); return std::uint64_t(0); },
        .configure = [&](auto, const CameraOutputs& next, const auto&) {
            if (current.previewLease && current.previewLease != next.previewLease) producers.push_back(current.previewLease);
            current = next;
            return true;
        },
        .close = [&](auto) { current.previewLease.reset(); },
        .startRecording = [&](auto, const RecordingConfig& config, RecordingCallbacks cb) {
            received = config;
            recorder = std::move(cb);
            return std::uint64_t(31);
        },
        .stopRecording = [&](auto) { if (recorder.onFinished) recorder.onFinished(VideoRecordEvent::Error::None, {}, "hlg.mp4"); },
        .supportsHlgDisplay = [] { return true; },
        .openHlgPreview = [&](auto, ui::IntSize size, const HdrVideoSelection* video, bool shared, auto cb) {
            CHECK(size == input && video && video->encoder == codec && !shared);
            events = std::move(cb);
            return std::uint64_t(17);
        },
        .supportsPreviewMirrorMode = [] { return true; },
        .selectNamedRecordingCrop = [&](std::string_view mime, std::string_view name, ui::IntSize size, ui::IntSize limit, int rate) {
            CHECK(mime == codec.mimeType && name == codec.codecName && size == proposed.GetSize() && limit == input && rate == 30);
            return CameraHost::RecordingCropEncoder{codec.codecName, {958,720}};
        },
        .createHdrPreviewCompositor = [&](ui::IntSize size, std::uint64_t profile, kiln::Function<void()> error) {
            CHECK(size == input && profile == kHlg);
            ++stages;
            errors.push_back(std::move(error));
            return std::make_shared<Stage>(destroyed, output, transform);
        },
    });
    {
        Camera camera("0", {.videoCapture=VideoCaptureOptions{},
            .featureGroup=OrdinaryCameraFeatureGroup{.required={CameraGroupDynamicRange::Hlg10}},
            .viewPort=CameraViewPort{.aspectRatio={4,3}, .targetRotationDegrees=90}});
        const auto binding = camera.PreviewBinding(CameraPreviewStream::Primary);
        CHECK(queries == 1 && binding.hlgDisplayProcessed && binding.hlgDisplayOwner && camera.PreviewCropFlow().Value() == proposed);
        if (!events.onOpened || !events.onProcessedDisplayPreview) { CHECK(false); return; }
        events.onOpened();
        auto window = std::make_shared<int>(1);
        auto weak = std::weak_ptr(window);
        const auto first = ui::PlatformSurface{window.get()};
        events.onProcessedDisplayPreview(first, {720,960}, 90, std::move(window));
        CHECK(stages == 1 && output == first && transform.sensorCrop == proposed && transform.rotation == 90 && transform.mirror);
        const auto corner = detail::ViewPortMeteringPoint({0,0}, {720,960}, transform.rotation, transform.mirror, input, proposed, true);
        CHECK(corner.surfaceAspectRatio == 1280.f / 720 && std::abs(corner.x - .125f) < 1e-5f && std::abs(corner.y) < 1e-5f);
        CHECK(current.preview.nativeWindow && current.preview != first && current.previewSize == input && !current.hlgDisplayMirrored);
        auto recording = camera.StartRecording({.file="hlg.mp4"}, false, {});
        CHECK((recording.Active() && received && received->sensorInputSize == input && received->sensorCrop == ui::IntRect{161,0,1119,720}));
        CHECK(camera.SetPreviewMirrorMode(MirrorMode::Off));
        auto replacement = std::make_shared<int>(2);
        const auto second = ui::PlatformSurface{replacement.get()};
        events.onProcessedDisplayPreview(second, {960,720}, 0, std::move(replacement));
        CHECK(stages == 2 && output == second && transform.sensorCrop == proposed && transform.rotation == 0 && !transform.mirror);
        CHECK(destroyed == 0 && !weak.expired() && producers.size() == 1 && recording.Active());
        errors.front()();  // old stage failure must not poison the newly bound display
        CHECK(camera.State().type == CameraState::Type::Open && recording.Active());
        producers.clear();
        CHECK(weak.expired() && destroyed == 1);
        recording.Stop();
    }
    producers.clear();
    CHECK(destroyed == 2);
}

TEST(CameraHlgPreviewEffectIsQueriedAtSensorSizeAndSurvivesRetiringSessions) {
    auto& clock = kiln::rt::Dispatcher::Main();
    struct Reset {
        kiln::rt::Dispatcher& clock;
        bool wasVirtual;
        ~Reset() { clock.SetVirtualTime(wasVirtual); SetCameraHost({}); detail::SetCameraDynamicRangeQuery({}); detail::SetCameraSessionQuery({}); }
    } reset{clock, clock.VirtualTime()};
    clock.SetVirtualTime(true);
    auto advance = [&](int ms) { clock.AdvanceTimeBy(std::chrono::milliseconds(ms)); clock.RunPending(); };
    struct Effect final : SurfaceProcessor {
        bool supportsHlg = false, supportsCrop = false;
        bool SupportsOutputCrop() const override { return supportsCrop; }
        int firstInput = 0, secondInput = 0;
        std::vector<Stream> streams, stopped;
        bool SupportsDynamicRange(DynamicRange range) const override { return supportsHlg && range == hlg; }
        kiln::ui::PlatformSurface Start(const Stream& s) override {
            streams.push_back(s);
            return {streams.size() == 1 ? &firstInput : &secondInput};
        }
        void Stop(const Stream& s) override { stopped.push_back(s); }
    };
    detail::SetCameraDynamicRangeQuery([](std::string_view) {
        return CameraDynamicRangeCapabilities{{{sdr, kSdr, kSdr}, {hlg, kHlg, kHlg}}, kHlg};
    });
    auto processor = std::make_shared<Effect>();
    auto effect = std::make_shared<CameraEffect>(CameraEffect{.targets = CameraEffectTargets::Preview,
        .surfaceProcessor = processor, .inputIsSurfaceTexture = true});
    CameraHost::Callbacks events;
    CameraOutputs current;
    std::vector<std::shared_ptr<void>> retiring;
    constexpr kiln::ui::IntSize input{640,480}, upright{480,640};
    int opened = 0, queries = 0;
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{{.id = "0", .facing = LensFacing::Front, .sensorOrientation = 90,
            .previewSizes = {{640,480}}, .activeArray = {0,0,640,480}, .targetFrameRateRanges = {{30,30}}}}; },
        .open = [](const auto&, auto) { CHECK(false); return std::uint64_t(0); },
        .configure = [&](auto, const auto& next, const auto&) {
            if (current.previewLease) retiring.push_back(current.previewLease);
            current = next;
            return true;
        },
        .close = [&](auto) {
            if (auto lease = std::exchange(current.previewLease, {})) retiring.push_back(std::move(lease));
        },
        .supportsHlgDisplay = [] { return true; },
        .openHlgPreview = [&](const auto&, kiln::ui::IntSize size, const HdrVideoSelection* encoder, bool sharedInput, auto callbacks) {
            ++opened;
            CHECK(size == input && !encoder && !sharedInput);
            events = std::move(callbacks);
            return std::uint64_t(31 + opened);
        },
        .supportsPreviewMirrorMode = [] { return true; },
    });
    detail::SetCameraSessionQuery([&](auto, std::span<const CameraSessionStream> streams, const auto&) {
        ++queries;
        CHECK(streams.size() == 1 && streams.front().kind == CameraSessionStreamKind::ProcessedPreview &&
            streams.front().size == input && streams.front().dynamicRangeProfile == kHlg);
        return CameraSessionSupport::Supported;
    });
    CameraOptions options{.effects = {effect}, .featureGroup = OrdinaryCameraFeatureGroup{.required = {CameraGroupDynamicRange::Hlg10}}};
    {
        Camera unsupported("0", options);
        CHECK(!opened && !queries && unsupported.State().error == CameraState::Error::StreamConfig);
    }
    processor->supportsHlg = true;
    std::weak_ptr<int> firstWindow;
    {
        Camera camera("0", options);
        CHECK(opened == 1 && queries == 1 && camera.PreviewSize() == input);
        const auto binding = camera.PreviewBinding(CameraPreviewStream::Primary);
        CHECK(binding.hlgDisplayHandle == 32 && binding.hlgDisplayProcessed && !binding.update);
        CHECK(events.onOpened && events.onProcessedDisplayPreview);
        if (!events.onOpened || !events.onProcessedDisplayPreview) return;
        events.onOpened();
        auto window = std::make_shared<int>(1);
        firstWindow = window;
        auto* first = window.get();
        events.onProcessedDisplayPreview({first}, upright, 90, std::move(window));
        CHECK(current.preview.nativeWindow == &processor->firstInput && current.previewSize == input && current.previewLease);
        const auto& stream = processor->streams.at(0);
        CHECK(stream.output.nativeWindow == first && stream.size == input && stream.outputSize == upright &&
              stream.dynamicRange == hlg && stream.cameraProfile == kHlg && stream.outputRotationDegrees == 90 &&
              stream.outputMirrored && stream.sensorToBuffer);
        CHECK(camera.SetPreviewMirrorMode(MirrorMode::Off));
        auto rotated = std::make_shared<int>(2);
        auto* second = rotated.get();
        events.onProcessedDisplayPreview({second}, input, 0, std::move(rotated));
        CHECK(current.preview.nativeWindow == &processor->secondInput && processor->streams.size() == 2);
        CHECK(processor->stopped.empty() && !firstWindow.expired() && retiring.size() == 1);
        CHECK(!processor->streams.back().outputMirrored && processor->streams.back().frontFacing && !current.hlgDisplayMirrored);
        auto old = events;
        CHECK(old.onDeviceFailure);
        if (!old.onDeviceFailure) return;
        old.onDeviceFailure("the processed HLG device failed");
        CHECK(camera.State().type == CameraState::Type::PendingOpen && retiring.size() == 2);
        advance(500);
        CHECK(opened == 1 && processor->stopped.empty() && binding.hlgDisplayOwner->Value() == 0);
        retiring.erase(retiring.begin() + 1);   // most recent lease retires before the earlier rotation
        advance(500);
        CHECK(opened == 1 && processor->stopped.size() == 1 && !firstWindow.expired());
        retiring.clear();
        CHECK(firstWindow.expired() && processor->stopped.size() == 2);
        advance(500);
        CHECK(opened == 2 && camera.State().type == CameraState::Type::Opening && binding.hlgDisplayOwner->Value() == 33);
        old.onProcessedDisplayPreview({first}, upright, 90, {});
        CHECK(processor->streams.size() == 2);
        events.onOpened();
        auto recovered = std::make_shared<int>(3);
        auto* last = recovered.get();
        events.onProcessedDisplayPreview({last}, input, 0, std::move(recovered));
        CHECK(camera.State().type == CameraState::Type::Open && processor->streams.size() == 3 && processor->stopped.size() == 2);
        events.onDeviceFailure("the new HLG device failed");
        CHECK(camera.State().type == CameraState::Type::PendingOpen);
    }
    retiring.clear();
    advance(500);
    CHECK(opened == 2 && processor->stopped.size() == 3);
    options.viewPort = CameraViewPort{.aspectRatio={1,1}, .targetRotationDegrees=90};
    processor->supportsCrop = true;
    {
        Camera cropped("0", options);
        CHECK(opened == 3 && events.onOpened && events.onProcessedDisplayPreview);
        if (!events.onOpened || !events.onProcessedDisplayPreview) return;
        events.onOpened();
        auto window = std::make_shared<int>(4);
        auto* surface = window.get();
        events.onProcessedDisplayPreview({surface}, {480,480}, 90, std::move(window));
        CHECK((processor->streams.size() == 4 && processor->streams.back().size == input &&
            processor->streams.back().outputCrop == kiln::ui::IntRect{80,0,560,480} &&
            processor->streams.back().outputSize == kiln::ui::IntSize{480,480} && current.previewSize == input));
    }
    retiring.clear();
    CHECK(processor->stopped.size() == 4);
}


TEST(CameraHlgRecoveryWaitsForANewDisplayWindowWithoutFallingBack) {
    auto& clock = kiln::rt::Dispatcher::Main();
    struct Reset {
        kiln::rt::Dispatcher& clock;
        bool wasVirtual;
        ~Reset() { clock.SetVirtualTime(wasVirtual); SetCameraHost({}); detail::SetCameraDynamicRangeQuery({}); detail::SetCameraSessionQuery({}); }
    } reset{clock, clock.VirtualTime()};
    clock.SetVirtualTime(true);
    detail::SetCameraDynamicRangeQuery([](std::string_view) {
        return CameraDynamicRangeCapabilities{{{sdr,kSdr,kSdr},{hlg,kHlg,kHlg}},kHlg};
    });
    detail::SetCameraSessionQuery([](std::string_view, std::span<const CameraSessionStream>, const CameraSessionParameters&) {
        return CameraSessionSupport::Supported;
    });
    int opened = 0, closed = 0, regular = 0, configured = 0, first = 0, second = 0;
    CameraOutputs outputs;
    CameraHost::Callbacks events;
    using Size = kiln::ui::IntSize;
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{{.id="0",.facing=LensFacing::Back,.previewSizes={{640,480}},.targetFrameRateRanges={{30,30}}}}; },
        .open = [&](const auto&, auto) { ++regular; return std::uint64_t(0); },
        .configure = [&](auto id, const CameraOutputs& o, const CameraRequest&) {
            CHECK(id == std::uint64_t(opened) && !o.embeddedPreview);
            outputs = o;
            ++configured;
            return true;
        },
        .close = [&](auto id) { CHECK(id == std::uint64_t(++closed)); },
        .supportsHlgDisplay = [] { return true; },
        .openHlgPreview = [&](const auto&, Size size, const HdrVideoSelection* encoder, bool shared, auto callbacks) {
            CHECK((size==Size{640,480} && !encoder && !shared));
            events=std::move(callbacks);
            return std::uint64_t(++opened);
        },
        .supportsPreviewMirrorMode = [] { return true; },
    });
    {
        Camera camera("0", {.featureGroup=OrdinaryCameraFeatureGroup{.required={CameraGroupDynamicRange::Hlg10}}});
        auto binding = camera.PreviewBinding(CameraPreviewStream::Primary);
        CHECK(binding.hlgDisplayOwner && !binding.update && opened==1 && events.onOpened && events.onDisplayPreview && events.onDeviceFailure);
        if (!binding.hlgDisplayOwner || !events.onOpened || !events.onDisplayPreview || !events.onDeviceFailure) return;
        auto setup = binding.beginSurfaceSetup();
        CHECK(setup && binding.hlgDisplayOwner->Value()==1);
        auto old = events;
        old.onDisplayPreview({&first},camera.PreviewSize());
        old.onOpened();
        CHECK(camera.State().type == CameraState::Type::Open && configured==1 && outputs.preview.nativeWindow==&first);
        CHECK(outputs.hlgDisplayMirrored == false);
        CHECK(camera.SetPreviewMirrorMode(MirrorMode::On));
        CHECK(configured == 2 && outputs.preview.nativeWindow == &first && outputs.hlgDisplayMirrored == true);
        old.onDeviceFailure("display camera restarted");
        CHECK(binding.hlgDisplayOwner->Value()==0 && camera.State().type == CameraState::Type::PendingOpen && closed==1);
        clock.AdvanceTimeBy(std::chrono::milliseconds(500)); clock.RunPending();
        CHECK(binding.hlgDisplayOwner->Value()==2 && opened==2 && camera.State().type == CameraState::Type::Opening);
        old.onOpened();
        old.onDisplayPreview({&first},camera.PreviewSize());
        events.onOpened();
        CHECK(configured==2 && camera.State().type == CameraState::Type::Opening);
        events.onDisplayPreview({&second},camera.PreviewSize());
        CHECK(configured==3 && outputs.preview.nativeWindow==&second && outputs.hlgDisplayMirrored == true && camera.State().type == CameraState::Type::Open);
        old.onDisplayPreview({},{});
        CHECK(outputs.preview.nativeWindow==&second && configured==3);
    }
    CHECK(opened==2 && closed==2 && regular==0);
}

TEST(CameraHlgPreviewUsesTheDisplayAndNeverSubstitutesAnSdrCompanion) {
    struct Reset {
        ~Reset() { SetCameraHost({}); detail::SetCameraDynamicRangeQuery({}); detail::SetHdrVideoQuery({}); detail::SetCameraSessionQuery({}); }
    } reset;
    using Kind = CameraSessionStreamKind;
    detail::SetCameraDynamicRangeQuery([](std::string_view) {
        return CameraDynamicRangeCapabilities{ { {sdr, kSdr, kSdr}, {hlg, kHlg, kHlg} }, kHlg };
    });
    const HdrVideoProfile hd{Quality::Hd, {1280, 720}, hlg, "codec.hevc", "video/hevc", 2, 30, 5'000'000, 1, 30'000'000};
    int codecs = 0, opens = 0, closes = 0, queries = 0, regular = 0;
    bool display = false, video = false;
    detail::SetHdrVideoQuery([&](std::string_view, int fps, HdrVideoProfileSource) { ++codecs; CHECK(fps == 30); return std::vector{hd}; });
    CameraHost::Callbacks events;
    CameraOutputs outputs;
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{ { .id = "0", .previewSizes = {{640,480},{1280,720}}, .hdrVideoNeedsMatchingPreview = true, .targetFrameRateRanges = {{30,30}} } }; },
        .open = [&](const std::string&, CameraHost::Callbacks) { ++regular; return std::uint64_t(1); },
        .configure = [&](std::uint64_t, const CameraOutputs& next, const CameraRequest& request) {
            outputs = next;
            CHECK((!outputs.embeddedPreview && request.targetFrameRate == std::pair{30,30}));
            return true;
        },
        .close = [&](std::uint64_t) { ++closes; },
        .supportsHlgDisplay = [&] { return display; },
        .openHlgPreview = [&](const std::string&, kiln::ui::IntSize size, const HdrVideoSelection* selected, bool sharedInput, CameraHost::Callbacks callbacks) {
            CHECK((size == (video ? kiln::ui::IntSize{1280,720} : kiln::ui::IntSize{640,480}) && bool(selected) == video));
            CHECK(!sharedInput);
            if (selected) CHECK(selected->camera.id == kHlg && selected->encoder == hd);
            events = std::move(callbacks);
            ++opens;
            return std::uint64_t(2);
        },
    });
    detail::SetCameraSessionQuery([&](std::string_view, std::span<const CameraSessionStream> streams, const CameraSessionParameters&) {
        ++queries;
        CHECK(streams.size() == (video ? 2u : 1u));
        CHECK(streams.front().kind == (display ? Kind::Preview : Kind::EmbeddedPreview));
        CHECK(streams.front().dynamicRangeProfile == (display ? kHlg : kSdr));
        if (video) CHECK((streams.front().size == kiln::ui::IntSize{1280,720} &&
                         streams.back().kind == Kind::Recorder && streams.back().dynamicRangeProfile == kHlg));
        return CameraSessionSupport::Supported;
    });
    constexpr auto feature = CameraGroupDynamicRange::Hlg10;
    CameraOptions options{ .featureGroup = OrdinaryCameraFeatureGroup{ .required = {feature} } };
    Camera denied("0", options);
    CHECK(denied.State().error == CameraState::Error::StreamConfig && !queries && !opens && !regular && !codecs);
    {
        Camera fallback("0", { .featureGroup = OrdinaryCameraFeatureGroup{ .preferred = {feature} } });
        CHECK(regular == 1 && queries == 1 && !fallback.PreviewBinding(CameraPreviewStream::Primary).hlgDisplayHandle);
    }
    display = true;
    {
        Camera preview("0", options);
        auto binding = preview.PreviewBinding(CameraPreviewStream::Primary);
        CHECK(binding.hlgDisplayHandle == 2 && !binding.update && !codecs && opens == 1);
        if (!events.onOpened || !events.onDisplayPreview) return;
        int window = 0;
        events.onDisplayPreview({&window}, preview.PreviewSize());
        events.onOpened();
        CHECK(outputs.preview.nativeWindow == &window && preview.State().type == CameraState::Type::Open);
        events.onDisplayPreview({}, {});
        CHECK(!outputs.preview.nativeWindow && preview.State().type == CameraState::Type::Open);
    }
    video = true;
    options.videoCapture = VideoCaptureOptions{};
    Camera both("0", options);
    CHECK(queries == 3 && opens == 2 && codecs == 1 && both.VideoSize() == hd.size && both.PreviewSize() == hd.size);
    events.onOpened();
    events.onError(CameraState::Error::StreamConfig, "display lost HLG support");
    CHECK(closes == 3 && both.State().type == CameraState::Type::Closed);
}

TEST(CameraSharedHlgUsesOneRetainedSensorInputForDisplayAndRecording) {
    auto& clock = kiln::rt::Dispatcher::Main();
    struct Reset {
        kiln::rt::Dispatcher& clock;
        bool wasVirtual;
        ~Reset() { clock.SetVirtualTime(wasVirtual); SetCameraHost({}); detail::SetCameraDynamicRangeQuery({}); detail::SetHdrVideoQuery({}); detail::SetCameraSessionQuery({}); }
    } reset{clock, clock.VirtualTime()};
    clock.SetVirtualTime(true);
    auto advance = [&](int ms) { clock.AdvanceTimeBy(std::chrono::milliseconds(ms)); clock.RunPending(); };
    using Size = kiln::ui::IntSize;
    using Target = CameraEffectTargets;
    constexpr Size sensor{1280,720}, upright{720,1280};
    constexpr auto both = Target::Preview | Target::VideoCapture;
    struct Effect final : SharedSurfaceProcessor {
        int inputWindow = 0;
        std::optional<Stream> input, display, encoder;
        int sessions = 0, retired = 0, displays = 0, encoders = 0;
        bool refuseInput = false, supportsCrop = false, refuseTransform = false;
        int updates = 0;
        bool SupportsOutputCrop() const override { return supportsCrop; }
        struct Shared final : Session {
            Effect& parent;
            explicit Shared(Effect& effect) : parent(effect) {}
            ~Shared() override {
                CHECK(!parent.display && !parent.encoder);
                ++parent.retired;
            }
            kiln::ui::PlatformSurface Input() const override { return {&parent.inputWindow}; }
            bool AddOutput(const Stream& stream) override {
                auto& slot = stream.targets == Target::Preview ? parent.display : parent.encoder;
                CHECK(!slot && stream.dynamicRange == hlg && stream.cameraProfile == kHlg);
                slot = stream;
                if (stream.targets == Target::Preview) ++parent.displays;
                else ++parent.encoders;
                return true;
            }
            bool UpdateOutputTransform(const Stream& stream) override {
                auto& slot = stream.targets == Target::Preview ? parent.display : parent.encoder;
                CHECK(slot && slot->size == stream.size && slot->output == stream.output && slot->outputCrop == stream.outputCrop);
                if (parent.refuseTransform) return false;
                slot = stream;
                ++parent.updates;
                return true;
            }
            void RemoveOutput(Target target) noexcept override {
                (target == Target::Preview ? parent.display : parent.encoder).reset();
            }
        };
        bool SupportsDynamicRange(DynamicRange range) const override { return range == hlg; }
        kiln::ui::PlatformSurface Start(const Stream&) override { CHECK(false); return {}; }
        void Stop(const Stream&) override { CHECK(false); }
        std::unique_ptr<Session> OpenShared(const Stream& stream) override {
            input = stream;
            if (refuseInput) return {};
            ++sessions;
            return std::make_unique<Shared>(*this);
        }
    };
    auto processor = std::make_shared<Effect>();
    int failure = 0;
    auto effect = std::make_shared<CameraEffect>(CameraEffect{ .targets = both, .surfaceProcessor = processor,
        .onError = [&](const auto&) { ++failure; }, .inputIsSurfaceTexture = true });
    const HdrVideoProfile hd{Quality::Hd, sensor, hlg, "codec.hevc", "video/hevc", 2, 30, 5'000'000, 1, 30'000'000};
    detail::SetCameraDynamicRangeQuery([](std::string_view) {
        return CameraDynamicRangeCapabilities{{{sdr, kSdr, kSdr}, {hlg, kHlg, kHlg}}, kHlg};
    });
    detail::SetHdrVideoQuery([&](auto, int, HdrVideoProfileSource) { return std::vector{hd}; });
    bool supported = false;
    int queries = 0, opens = 0, configures = 0, shuts = 0, codec = 0, stopped = 0;
    std::shared_ptr<void> activeLease, retiring;
    std::shared_ptr<detail::CameraCompositor> recordingStage, finalizingStage;
    bool delayEncoderRelease = false;
    CameraHost::Callbacks event;
    RecordingCallbacks recordEvent;
    detail::CameraLayerTransforms recordTransforms{};
    detail::SetCameraSessionQuery([&](auto, std::span<const CameraSessionStream> streams, const auto&) {
        ++queries;
        CHECK(streams.size() == 1 && streams[0].kind == CameraSessionStreamKind::ProcessedVideo &&
            streams[0].size == sensor && streams[0].dynamicRangeProfile == kHlg);
        return supported ? CameraSessionSupport::Supported : CameraSessionSupport::Unsupported;
    });
    SetCameraHost({
        .cameras = [] { return std::vector<CameraInfo>{{.id = "0", .facing = LensFacing::Front, .sensorOrientation = 90,
            .previewSizes = {{640,480}}, .activeArray = {0,0,2560,1440}, .targetFrameRateRanges = {{30,30}}}}; },
        .open = [](const auto&, auto) { CHECK(false); return std::uint64_t(0); },
        .configure = [&](auto, const auto& output, const auto&) {
            ++configures;
            CHECK(output.preview.nativeWindow == &processor->inputWindow && output.previewSize == sensor && output.previewLease);
            activeLease = output.previewLease;
            return true;
        },
        .close = [&](auto) { ++shuts; retiring = std::exchange(activeLease, {}); },
        .startRecording = [&](auto, const RecordingConfig& c, RecordingCallbacks cb) {
            CHECK(c.hdrEncoder && c.hdrEncoder->range == hlg && c.compositor && !c.processor && c.size == (processor->supportsCrop ? Size{718,720} : sensor) && c.orientationHint == 90);
            recordingStage = c.compositor;
            recordTransforms = c.encoderTransforms;
            if (!recordingStage || !recordingStage->SetEncoder({&codec}, recordTransforms)) return std::uint64_t(0);
            recordEvent = std::move(cb);
            return std::uint64_t(3);
        },
        .stopRecording = [&](auto) {
            CHECK(recordingStage && recordingStage->SetEncoder({}, {}));
            CHECK(!processor->encoder); // Producer is disconnected before the host sends EOS.
            ++stopped;
            if (delayEncoderRelease) finalizingStage = std::move(recordingStage);
            else recordingStage.reset();
            if (recordEvent.onFinished) recordEvent.onFinished(VideoRecordEvent::Error::None, {}, {});
        },
        .supportsHlgDisplay = [] { return true; },
        .openHlgPreview = [&](const auto&, Size size, const HdrVideoSelection* selection, bool shared, auto callbacks) {
            CHECK(shared && selection && selection->encoder == hd && size == sensor);
            ++opens;
            event = std::move(callbacks);
            return std::uint64_t(1 + opens);
        },
        .setRecordingMirror = [&](auto, bool mirror) {
            auto next = recordTransforms;
            next[0].mirrorVertically = mirror;  // MP4 carries a quarter turn
            return recordingStage && recordingStage->SetEncoder({&codec}, next);
        },
        .selectNamedRecordingCrop = [&](auto mime, auto name, Size desired, Size maximum, int fps) {
            CHECK((mime == hd.mimeType && name == hd.codecName && desired == Size{720,720} && maximum == sensor && fps == 30));
            return CameraHost::RecordingCropEncoder{hd.codecName,{718,720}};
        },
    });
    CameraOptions options{ .videoCapture = VideoCaptureOptions{}, .effects = {effect},
        .featureGroup = OrdinaryCameraFeatureGroup{ .required = {CameraGroupDynamicRange::Hlg10} } };
    { const Camera denied("0", options); CHECK(denied.State().error == CameraState::Error::StreamConfig && queries == 1 && opens == 0); }
    supported = true;
    int rotatedWindow = 0;
    {
        Camera camera("0", options);
        CHECK(camera.PreviewSize() == sensor && camera.VideoSize() == sensor && opens == 1);
        if (!event.onOpened || !event.onProcessedDisplayPreview) { CHECK(false); return; }
        auto first = std::make_shared<int>(0);
        std::weak_ptr<int> owner = first;
        auto* window = first.get();
        // The SurfaceView can be ready before Camera2's asynchronous onOpened callback.
        event.onProcessedDisplayPreview({window}, upright, 90, std::move(first));
        CHECK(!owner.expired() && !processor->display && !configures);
        event.onOpened();
        CHECK(configures == 1 && processor->sessions == 1 && processor->input && !processor->input->output.nativeWindow &&
            processor->input->targets == both && processor->input->size == sensor);
        CHECK(processor->display && processor->display->output.nativeWindow == window && processor->display->outputSize == upright &&
            processor->display->outputRotationDegrees == 90 && processor->display->outputMirrored);
        auto clip = camera.StartRecording({.file = "shared-hlg.mp4"}, false, {});
        CHECK(clip.Active() && processor->encoder && processor->encoder->output.nativeWindow == &codec &&
            processor->encoder->outputSize == sensor && processor->encoder->outputRotationDegrees == 0 && !processor->encoder->outputMirrored);
        event.onProcessedDisplayPreview({&rotatedWindow}, sensor, 0, {});
        CHECK(owner.expired() && processor->encoder && processor->display && processor->displays == 2 && processor->encoders == 1 && configures == 1);
        clip.Stop();
        CHECK(processor->display && !processor->encoder && stopped == 1 && configures == 1);
        event.onProcessedDisplayPreview({}, {}, 0, {});
        CHECK(!processor->display && activeLease && !processor->retired && configures == 1);
        auto noDisplayClip = camera.StartRecording({.file = "shared-hlg-no-view.mp4"}, false, {});
        CHECK(noDisplayClip.Active() && processor->encoder && processor->encoders == 2 && !processor->display && configures == 1);
        delayEncoderRelease = true;
        auto old = event;
        CHECK(old.onDeviceFailure);
        if (!old.onDeviceFailure) return;
        old.onDeviceFailure("linked HLG owner failed");
        CHECK(stopped == 2 && !noDisplayClip.Active() && finalizingStage);
        CHECK(camera.State().type == CameraState::Type::PendingOpen && shuts == 1 && retiring);
        advance(500);
        CHECK(opens == 1 && processor->retired == 0);
        retiring.reset();
        advance(500);
        CHECK(opens == 1 && processor->retired == 0); // Encoder still owns the shared session.
        finalizingStage.reset();
        CHECK(processor->retired == 1);
        advance(500);
        CHECK(opens == 2 && camera.State().type == CameraState::Type::Opening);
        old.onOpened();
        CHECK(processor->sessions == 1 && configures == 1);
        event.onOpened();
        CHECK(camera.State().type == CameraState::Type::Open && processor->sessions == 2 && configures == 2);
        event.onDeviceFailure("replacement HLG owner failed");
        CHECK(camera.State().type == CameraState::Type::PendingOpen && shuts == 2 && retiring);
        advance(500);
        advance(9499);
        CHECK(camera.State().type == CameraState::Type::PendingOpen && opens == 2);
        advance(1);
        CHECK(camera.State().type == CameraState::Type::Closed && camera.State().error == CameraState::Error::CameraFatal);
        retiring.reset();
        advance(500);
        CHECK(opens == 2 && processor->retired == 2);
    }
    CHECK(shuts == 2 && !retiring && !processor->display && !processor->encoder);
    processor->refuseInput = true;
    const Camera refused("0", options);
    event.onOpened();
    CHECK(refused.State().error == CameraState::Error::StreamConfig && failure == 1 && shuts == 3 && configures == 2);
    processor->refuseInput = false;
    options.viewPort = CameraViewPort{.aspectRatio={1,1}};
    { const Camera unsupported("0", options); CHECK(unsupported.State().error == CameraState::Error::StreamConfig && opens == 3); }
    processor->supportsCrop = true;
    delayEncoderRelease = false;
    {
        Camera cropped("0", options);
        CHECK(opens == 4 && event.onOpened && event.onProcessedDisplayPreview);
        if (!event.onOpened || !event.onProcessedDisplayPreview) return;
        event.onOpened();
        event.onProcessedDisplayPreview({&rotatedWindow}, {720,720}, 90, {});
        auto clip = cropped.StartRecording({.file="shared-hlg-crop.mp4"}, false, {});
        CHECK((clip.Active() && processor->display && processor->display->size == sensor && processor->display->outputSize == Size{720,720} &&
            processor->display->outputCrop == kiln::ui::IntRect{280,0,1000,720} && processor->encoder &&
            processor->encoder->size == sensor && processor->encoder->outputSize == Size{718,720} &&
            processor->encoder->outputCrop == kiln::ui::IntRect{281,0,999,720}));
        const int attachments = processor->encoders;
        CHECK(cropped.SetVideoMirrorMode(MirrorMode::On) && processor->updates == 1 && processor->encoders == attachments);
        processor->refuseTransform = true;
        CHECK(!cropped.SetVideoMirrorMode(MirrorMode::Off) && cropped.VideoMirrorMode() == MirrorMode::On &&
            processor->encoder && processor->encoder->outputMirroredVertically && clip.Active());
        clip.Stop();
    }
    retiring.reset();
}
