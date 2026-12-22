#include "kiln/foundation/capture/Capture.h"

#include "kiln/foundation/VideoSurface.h"
#include "kiln/media/CameraPresence.h"
#include "kiln/runtime/Composition.h"
#include "kiln/runtime/State.h"
#include "kiln/ui/LayoutNode.h"

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace kiln::foundation::capture {

    namespace {
        rt::Composition& Current() {
            auto* c = rt::Composition::Current();
            if (!c) throw std::logic_error("a camera is remembered outside content");
            return *c;
        }
        media::Camera& Open(CameraSlot& slot) {
            if (!slot.camera) throw std::logic_error("the camera is not there");
            return *slot.camera;
        }
        std::vector<float> Numbers(const std::optional<std::array<float, 9>>& m) { return m ? std::vector<float>(m->begin(), m->end()) : std::vector<float>{}; }
        std::optional<std::pair<int, int>> Rates(const FrameRates& r) { return r.minimum || r.maximum ? std::optional(std::pair{ r.minimum, r.maximum }) : std::nullopt; }

        // The state of what may be another camera at the next run: its own state then, at once.
        template<typename C>
        media::CameraState StateOf(C& camera) {
            if (!rt::Composition::Current()) return camera.State();
            auto& flow = camera.StateFlow();
            return rt::CollectAsState(flow, rt::Key(std::int64_t(reinterpret_cast<std::uintptr_t>(flow.Identity())))).Get();
        }

        std::optional<media::ResolutionSelector> ToSelector(const std::optional<SizeChoice>& in) {
            if (!in) return std::nullopt;
            media::ResolutionSelector out{ .aspect = in->aspect, .aspectFallback = in->aspectFallback, .strategy = in->near, .preferHigherResolution = in->preferHigherResolution };
            if (in->rank)
                out.filter = [rank = in->rank](std::span<const ui::IntSize> sizes, int rotation) {
                    std::vector<std::pair<int, ui::IntSize>> ranked;
                    for (const auto& s : sizes) if (const int r = rank(s, rotation); r >= 0) ranked.emplace_back(r, s);
                    std::ranges::stable_sort(ranked, [](const auto& a, const auto& b) { return a.first > b.first; });
                    std::vector<ui::IntSize> order;
                    for (const auto& r : ranked) order.push_back(r.second);
                    return order;
                };
            return out;
        }

        // Those told to light the screen, until they say it is lit.
        struct Tickets {
            std::mutex mutex;
            std::uint64_t next = 1;
            std::map<std::uint64_t, kiln::Function<void()>> waiting;
            static Tickets& Get() { static Tickets all; return all; }
        };
        media::ScreenFlash ToScreenFlash(const StillOptions& in) {
            if (!in.onScreenFlash) return {};
            const auto ticket = std::make_shared<std::uint64_t>(0);     // the main thread's
            return {
                .apply = [ticket, light = in.onScreenFlash](std::int64_t untilMs, kiln::Function<void()> ready) {
                    auto& all = Tickets::Get();
                    {
                        std::lock_guard lock(all.mutex);
                        *ticket = all.next++;
                        all.waiting.emplace(*ticket, std::move(ready));
                    }
                    light(untilMs, *ticket);
                },
                .clear = [ticket, end = in.onScreenFlashEnd] {
                    auto& all = Tickets::Get();
                    {
                        std::lock_guard lock(all.mutex);
                        all.waiting.erase(std::exchange(*ticket, 0));
                    }
                    if (end) end();
                },
            };
        }

        class StepProcessor final : public media::AudioProcessor {
        public:
            explicit StepProcessor(SoundStep s) : m_S(std::move(s)) {}
            std::optional<media::PcmFormat> Configure(const media::PcmFormat& input) override {
                m_In = { input.sampleRate, input.channels, input.encoding };
                AudioFormat format = m_In;
                if (m_S.onStart && !m_S.onStart(format)) return std::nullopt;
                return media::PcmFormat{ format.sampleRate, format.channels, format.encoding };
            }
            std::size_t QueueInput(std::span<const std::byte> input) override {
                m_Out = input;
                if (!input.empty() && m_S.onSound) {
                    m_Made.clear();
                    Sound sound(m_In, input, m_Made);
                    m_S.onSound(sound);
                    if (sound.Replaced()) m_Out = m_Made;
                }
                return input.size();
            }
            std::span<const std::byte> GetOutput() override { return std::exchange(m_Out, {}); }
            void Flush() override { m_Out = {}; if (m_S.onFlush) m_S.onFlush(); }
            void Reset() override { m_Out = {}; if (m_S.onEnd) m_S.onEnd(); }
        private:
            SoundStep m_S;
            AudioFormat m_In;
            std::vector<std::byte> m_Made;
            std::span<const std::byte> m_Out;
        };

        media::VideoCaptureOptions ToVideo(const VideoOptions& in) {
            media::VideoCaptureOptions out;
            out.qualitySelector = { in.qualities, in.fallback, in.fallbackQuality };
            out.targetVideoEncodingBitRate = in.videoBitrate;
            out.stabilizationEnabled = in.stabilization;
            out.targetAudioEncodingBitRate = in.audioBitrate;
            out.targetAudioChannelCount = in.audioChannels;
            out.targetAudioSampleRate = in.audioSampleRate;
            out.videoMimeType = in.videoMimeType;
            out.audioMimeType = in.audioMimeType;
            for (const auto& s : in.soundSteps) out.audioProcessors.push_back(std::make_shared<StepProcessor>(s));
            out.hdrProfileSource = in.hdrProfileSource;
            out.mirrorMode = in.mirror;
            return out;
        }

        struct PictureProcessor final : media::ImageProcessor {
            explicit PictureProcessor(Effect e) : effect(std::move(e)) {}
            gfx::ImageBitmap Process(const gfx::ImageBitmap& image, int rotation) override { return effect.onPicture(image, rotation); }
            Effect effect;
        };
        bool Takes(const Effect& e, media::DynamicRange range) {
            return e.takesRange ? e.takesRange(range) : range == media::DynamicRange{ media::DynamicRangeEncoding::Sdr, 8 };
        }
        template<typename Base>
        struct FrameProcessor : Base {
            explicit FrameProcessor(Effect e) : effect(std::move(e)) {}
            bool SupportsDynamicRange(media::DynamicRange range) const override { return Takes(effect, range); }
            bool SupportsOutputCrop() const override { return effect.cropsOutput; }
            ui::PlatformSurface Start(const media::SurfaceProcessor::Stream& s) override {
                EffectStream stream(s);
                return { effect.onStart ? effect.onStart(stream) : nullptr };
            }
            bool UpdateOutputTransform(const media::SurfaceProcessor::Stream& s) override {
                EffectStream stream(s);
                return effect.onTransform && effect.onTransform(stream);
            }
            void Stop(const media::SurfaceProcessor::Stream& s) override {
                EffectStream stream(s);
                if (effect.onStop) effect.onStop(stream);
            }
            Effect effect;
        };
        struct SharedProcessor final : FrameProcessor<media::SharedSurfaceProcessor> {
            using FrameProcessor::FrameProcessor;
            struct Shared final : Session {
                Shared(Effect e, std::int64_t i, void* w) : effect(std::move(e)), id(i), input(w) {}
                ~Shared() override { if (effect.onShareEnd) effect.onShareEnd(id); }
                ui::PlatformSurface Input() const override { return { input }; }
                bool AddOutput(const media::SurfaceProcessor::Stream& s) override {
                    EffectStream stream(s, id);
                    return effect.onShareOutput && effect.onShareOutput(stream);
                }
                bool UpdateOutputTransform(const media::SurfaceProcessor::Stream& s) override {
                    EffectStream stream(s, id);
                    return effect.onShareTransform && effect.onShareTransform(stream);
                }
                void RemoveOutput(media::CameraEffectTargets t) noexcept override {
                    if (effect.onShareOutputEnd)
                        effect.onShareOutputEnd(id, (t & media::CameraEffectTargets::Preview) != media::CameraEffectTargets::None,
                                                (t & media::CameraEffectTargets::VideoCapture) != media::CameraEffectTargets::None);
                }
                Effect effect;
                std::int64_t id;
                void* input;
            };
            std::unique_ptr<Session> OpenShared(const media::SurfaceProcessor::Stream& input) override {
                static std::atomic<std::int64_t> next{ 1 };
                const std::int64_t id = next++;
                EffectStream stream(input, id);
                void* window = effect.onShare(stream);
                return window ? std::make_unique<Shared>(effect, id, window) : nullptr;
            }
        };
        media::CameraEffectTargets Targets(bool preview, bool video, bool pictures) {
            using enum media::CameraEffectTargets;
            return (preview ? Preview : None) | (video ? VideoCapture : None) | (pictures ? ImageCapture : None);
        }
        std::vector<std::shared_ptr<media::CameraEffect>> ToEffects(const std::vector<Effect>& effects, const std::vector<std::shared_ptr<Overlay>>& overlays) {
            std::vector<std::shared_ptr<media::CameraEffect>> out;
            for (const auto& e : effects) {
                auto made = std::make_shared<media::CameraEffect>();
                made->targets = Targets(e.preview, e.video, e.pictures);
                if (e.onPicture) made->imageProcessor = std::make_shared<PictureProcessor>(e);
                else if (e.onShare) made->surfaceProcessor = std::make_shared<SharedProcessor>(e);
                else made->surfaceProcessor = std::make_shared<FrameProcessor<media::SurfaceProcessor>>(e);
                made->onError = e.onError;
                made->inputIsSurfaceTexture = e.inputIsSurfaceTexture;
                out.push_back(std::move(made));
            }
            for (const auto& o : overlays) if (o) out.push_back(o->Get());
            return out;
        }

        media::OrdinaryCameraFeature ToFeature(const Feature& f) {
            switch (f.kind) {
                case FeatureKind::Stabilization: return f.stabilization;
                case FeatureKind::FrameRates: return std::pair{ f.minFrameRate, f.maxFrameRate };
                case FeatureKind::Quality: return f.quality;
                case FeatureKind::PictureFormat: return f.pictureFormat;
                case FeatureKind::Hlg10: break;
            }
            return media::CameraGroupDynamicRange::Hlg10;
        }
        Feature FromFeature(const media::OrdinaryCameraFeature& in) {
            Feature f;
            if (auto* s = std::get_if<media::StabilizationMode>(&in)) { f.kind = FeatureKind::Stabilization; f.stabilization = *s; }
            else if (auto* r = std::get_if<std::pair<int, int>>(&in)) { f.kind = FeatureKind::FrameRates; f.minFrameRate = r->first; f.maxFrameRate = r->second; }
            else if (auto* q = std::get_if<media::Quality>(&in)) { f.kind = FeatureKind::Quality; f.quality = *q; }
            else if (auto* p = std::get_if<media::ImageCaptureFormat>(&in)) { f.kind = FeatureKind::PictureFormat; f.pictureFormat = *p; }
            return f;
        }

        media::CameraOptions ToOptions(const CameraOptions& in) {
            media::CameraOptions out;
            if (const auto& p = in.pictures) {
                media::ImageCaptureOptions still;
                still.captureMode = p->captureMode;
                still.flashMode = p->flashMode;
                still.jpegQuality = p->jpegQuality;
                still.targetAspectRatio = p->targetAspectRatio;
                still.postviewEnabled = p->postview;
                still.outputFormat = p->format;
                still.screenFlash = ToScreenFlash(*p);
                still.ultraHighResolutionSensorEnabled = p->ultraHighResolution;
                still.resolutionSelector = ToSelector(p->pictureSize);
                still.postviewResolutionSelector = ToSelector(p->postviewSize);
                out.imageCapture = std::move(still);
            }
            if (const auto& a = in.analysis)
                out.imageAnalysis = media::ImageAnalysisOptions{ .format = a->format, .targetResolution = a->targetSize, .backpressure = a->backpressure, .queueDepth = a->queueDepth,
                                                                 .outputImageRotationEnabled = a->upright, .coordinates = a->coordinates, .viewfinder = a->viewfinder,
                                                                 .onePixelShiftEnabled = a->onePixelShift, .resolutionSelector = ToSelector(a->frameSize) };
            if (in.video) out.videoCapture = ToVideo(*in.video);
            out.effects = ToEffects(in.effects, in.overlays);
            out.extensionMode = in.extension;
            out.physicalCameras = in.physicalCameras;
            out.autoRotationEnabled = in.autoRotation;
            if (const auto& h = in.highSpeed) {
                media::HighSpeedVideoOptions fast{ .withPreview = h->withPreview, .slowMotion = h->slowMotion };
                if (const auto r = Rates(h->frameRates)) fast.frameRate = media::HighSpeedFrameRate{ r->first, r->second };
                out.highSpeed = fast;
            }
            out.hdrVideo = in.hdrVideo;
            out.previewStabilizationEnabled = in.previewStabilization;
            out.targetFrameRate = Rates(in.frameRates);
            if (!in.required.empty() || !in.preferred.empty()) {
                media::OrdinaryCameraFeatureGroup group{ .videoOnly = in.videoOnly };
                for (const auto& f : in.required) group.required.push_back(ToFeature(f));
                for (const auto& f : in.preferred) group.preferred.push_back(ToFeature(f));
                out.featureGroup = std::move(group);
            }
            out.previewResolutionSelector = ToSelector(in.previewSize);
            out.resolutionTargetRotationDegrees = in.sizeRotationDegrees;
            out.viewPort = in.viewPort;
            out.previewMirrorMode = in.previewMirror;
            out.openRetryCeilingMs = in.openRetryMs;
            out.forceRepeatingStream = in.forceRepeatingStream;
            return out;
        }

        std::vector<std::pair<std::string, media::MediaStoreValue>> ToColumns(const std::vector<GalleryValue>& in) {
            std::vector<std::pair<std::string, media::MediaStoreValue>> out;
            for (const auto& v : in) {
                media::MediaStoreValue value;
                switch (v.kind) {
                    case GalleryValueKind::Null: break;
                    case GalleryValueKind::Bool: value = v.integer != 0; break;
                    case GalleryValueKind::Integer: value = v.integer; break;
                    case GalleryValueKind::Real: value = v.real; break;
                    case GalleryValueKind::Text: value = v.text; break;
                    case GalleryValueKind::Bytes: value = v.bytes; break;
                }
                out.emplace_back(v.column, std::move(value));
            }
            return out;
        }
        media::StillSaveTarget ToTarget(const PicturePlace& in) {
            if (!in.file.empty()) return {};
            if (in.gallery) {
                media::MediaStoreStillOutput out;
                if (!in.gallery->collection.empty()) out.collectionUri = in.gallery->collection;
                out.contentValues = ToColumns(in.gallery->values);
                return out;
            }
            if (in.write)
                return media::StillOutputStream{ [write = in.write](std::span<const std::uint8_t> all) {
                    PictureBytes bytes(all);
                    return write(bytes);
                } };
            return {};
        }
        media::RecordingDestination ToDestination(const RecordingOptions& in) {
            if (!in.file.empty()) return media::FileOutputOptions{ in.file, in.maxBytes, in.maxDurationMs, in.location };
            if (in.descriptor) return media::FileDescriptorOutputOptions{ *in.descriptor, in.maxBytes, in.maxDurationMs, in.location };
            media::MediaStoreOutputOptions out;
            if (in.gallery) {
                if (!in.gallery->collection.empty()) out.collectionUri = in.gallery->collection;
                out.contentValues = ToColumns(in.gallery->values);
            }
            out.fileSizeLimitBytes = in.maxBytes;
            out.durationLimitMs = in.maxDurationMs;
            out.location = in.location;
            return out;
        }
        media::RecordingStartOptions ToStart(const RecordingOptions& in) {
            return { .withAudio = in.withSound, .displayRotation = in.displayRotation, .initialMuted = in.muted, .persistent = in.persistent };
        }
        kiln::Function<void(const media::VideoRecordEvent&)> ToListener(kiln::Function<void(RecordingEvent&)> f) {
            return [f = std::move(f)](const media::VideoRecordEvent& e) {
                if (!f) return;
                RecordingEvent event(e);
                f(event);
            };
        }
        std::vector<media::MeteringPoint> PointsFor(const std::vector<FocusPoint>& points, bool FocusPoint::*of) {
            std::vector<media::MeteringPoint> out;
            for (const auto& p : points) if (p.*of) out.push_back({ p.x, p.y, p.area, p.surfaceAspectRatio });
            return out;
        }
        media::FocusMeteringAction ToAction(const std::vector<FocusPoint>& points, const FocusOptions& o) {
            return { .afPoints = PointsFor(points, &FocusPoint::focus), .aePoints = PointsFor(points, &FocusPoint::exposure), .awbPoints = PointsFor(points, &FocusPoint::whiteBalance),
                     .autoCancelDurationMs = o.cancelAfterMs,
                     .lockingMode = (o.lockFocus ? media::kMeteringAf : 0) | (o.lockExposure ? media::kMeteringAe : 0) | (o.lockWhiteBalance ? media::kMeteringAwb : 0) };
        }

        template<typename T, typename... A>
        T& Kept(rt::Keys keys, rt::Key key, const A&... args) {
            return *Current().Remember<std::shared_ptr<T>>([&] { return std::make_shared<T>(args...); }, std::move(keys), key);
        }
    }

    // --- What cameras there are ---------------------------------------------------------------------

    CameraNumbers CameraDetails::Numbers() const {
        CameraNumbers n;
        n.facing = m_I.facing;
        n.sensorOrientation = m_I.sensorOrientation;
        n.activeArray = m_I.activeArray;
        n.minZoomRatio = m_I.minZoomRatio;
        n.maxZoomRatio = m_I.maxZoomRatio;
        n.exposureCompensationMin = m_I.exposureCompensationMin;
        n.exposureCompensationMax = m_I.exposureCompensationMax;
        n.exposureCompensationStepNumerator = m_I.exposureCompensationStepNumerator;
        n.exposureCompensationStepDenominator = m_I.exposureCompensationStepDenominator;
        n.maxFocusRegions = m_I.maxAfRegions;
        n.maxExposureRegions = m_I.maxAeRegions;
        n.maxWhiteBalanceRegions = m_I.maxAwbRegions;
        n.hasFlashUnit = m_I.hasFlashUnit;
        n.exposureLock = m_I.aeLockAvailable;
        n.whiteBalanceLock = m_I.awbLockAvailable;
        n.zeroShutterLag = m_I.zeroShutterLagAvailable;
        n.rawWithJpeg = m_I.rawJpegAvailable;
        n.privateAnalysis = m_I.privateAnalysisAvailable;
        n.lowLightBoost = m_I.lowLightBoostAvailable;
        n.nightModeIndicator = m_I.nightModeIndicatorAvailable;
        n.previewStabilization = m_I.previewStabilizationAvailable;
        n.videoStabilization = m_I.videoStabilizationAvailable;
        n.defaultTorchStrengthLevel = m_I.defaultTorchStrengthLevel;
        n.maxTorchStrengthLevel = m_I.maxTorchStrengthLevel;
        return n;
    }
    std::vector<ui::IntSize> CameraDetails::Sizes(SizesOf of) const {
        switch (of) {
            case SizesOf::Preview: return m_I.previewSizes;
            case SizesOf::Jpeg: return m_I.jpegSizes;
            case SizesOf::Yuv: return m_I.yuvSizes;
            case SizesOf::JpegUltraHdr: return m_I.jpegRSizes;
            case SizesOf::Raw: return m_I.rawSizes;
            case SizesOf::MaximumResolutionJpeg: return m_I.maximumResolutionJpegSizes;
        }
        return {};
    }
    FrameRates CameraDetails::FrameRateAt(int index) const {
        const auto [low, high] = m_I.targetFrameRateRanges.at(std::size_t(index));
        return { low, high };
    }
    std::vector<media::Quality> CameraDetails::Qualities(const std::string& videoMimeType) const {
        return videoMimeType.empty() ? media::SupportedQualities(m_I) : media::SupportedQualities(m_I, videoMimeType);
    }
    std::vector<std::string> CameraDetails::PhysicalIds() const {
        std::vector<std::string> out;
        for (const auto& p : media::PhysicalCameraInfos(m_I.id)) out.push_back(p.id);
        return out;
    }
    std::optional<CameraDetails> CameraDetails::PhysicalCamera(const std::string& id) const {
        for (auto& p : media::PhysicalCameraInfos(m_I.id)) {
            if (p.id != id) continue;
            media::CameraInfo i;
            i.id = p.id;
            i.facing = p.facing;
            i.sensorOrientation = p.sensorOrientation;
            i.previewSizes = p.previewSizes;
            i.jpegSizes = p.jpegSizes;
            i.yuvSizes = p.yuvSizes;
            i.jpegRSizes = p.jpegRSizes;
            i.activeArray = p.activeArray;
            return CameraDetails(std::move(i));
        }
        return std::nullopt;
    }
    std::vector<std::string> CameraDetails::PairsWith() const {
        std::vector<std::string> out;
        for (const auto& pair : media::AvailableConcurrentCameraInfos())
            for (int i : { 0, 1 }) if (pair[std::size_t(i)].id == m_I.id) out.push_back(pair[std::size_t(1 - i)].id);
        return out;
    }
    int CameraDetails::HighSpeedCount() const { return int(media::AvailableHighSpeedVideoProfiles(m_I.id).size()); }
    HighSpeedMode CameraDetails::HighSpeedAt(int index) const {
        const auto p = media::AvailableHighSpeedVideoProfiles(m_I.id).at(std::size_t(index));
        return { p.quality, p.size, p.framesPerSecond.minimum, p.framesPerSecond.maximum, p.profileBitRate };
    }
    int CameraDetails::DynamicRangeCount() const { return int(media::AvailableCameraDynamicRanges(m_I.id).profiles.size()); }
    media::CameraDynamicRangeProfile CameraDetails::DynamicRangeAt(int index) const { return media::AvailableCameraDynamicRanges(m_I.id).profiles.at(std::size_t(index)); }

    std::vector<std::string> CameraIds() {
        std::vector<std::string> out;
        for (const auto& c : media::Cameras()) out.push_back(c.id);
        return out;
    }
    std::optional<CameraDetails> CameraOf(const std::string& id) {
        for (auto& c : media::Cameras()) if (c.id == id) return CameraDetails(std::move(c));
        return std::nullopt;
    }
    std::optional<CameraDetails> FindCamera(media::LensFacing facing) {
        auto c = media::FindCamera(facing);
        return c ? std::optional<CameraDetails>(std::move(*c)) : std::nullopt;
    }
    std::optional<CameraDetails> FindAnyCamera() {
        auto c = media::FindCamera();
        return c ? std::optional<CameraDetails>(std::move(*c)) : std::nullopt;
    }
    HdrProfiles HdrProfilesOf(const std::string& id, media::HdrVideoProfileSource source) { return HdrProfiles(media::AvailableHdrVideoProfiles(id, source)); }

    std::vector<ui::IntSize> ExtensionDetails::Sizes(SizesOf of) const {
        return of == SizesOf::Preview ? m_C.previewSizes : of == SizesOf::Jpeg ? m_C.jpegSizes : of == SizesOf::Yuv ? m_C.yuvSizes
            : of == SizesOf::JpegUltraHdr ? m_C.jpegRSizes : std::vector<ui::IntSize>{};
    }
    ExtensionControls ExtensionDetails::Controls() const {
        const auto& c = m_C.controls;
        ExtensionControls out{ .zoomRatio = c.zoomRatio, .cropRegion = c.cropRegion, .autofocus = c.autofocus, .focusRegions = c.afRegions, .exposureRegions = c.aeRegions,
                               .whiteBalanceRegions = c.awbRegions, .flash = c.flash, .torch = c.torch, .exposureCompensation = c.exposureCompensation,
                               .exposureLock = c.aeLock, .whiteBalanceLock = c.awbLock, .strength = m_C.strengthAvailable, .currentMode = m_C.currentModeAvailable,
                               .postview = m_C.postviewAvailable, .progress = m_C.captureProcessProgressAvailable };
        if (m_Latency) { out.minLatencyMs = m_Latency->minimumMs; out.maxLatencyMs = m_Latency->maximumMs; }
        return out;
    }
    std::optional<ExtensionDetails> ExtensionOf(const std::string& id, media::ExtensionMode mode) {
        auto c = media::ExtensionCapabilities(id, mode);
        if (!c) return std::nullopt;
        return ExtensionDetails(std::move(*c), media::EstimatedCaptureLatencyRange(id, mode));
    }
    media::CameraSessionSupport CanOpen(const std::string& id, const SessionQuestion& q) {
        std::vector<media::CameraSessionStream> streams;
        for (const auto& s : q.streams) streams.push_back({ s.kind, s.streamSize, s.physicalCameraId, s.dynamicRangeProfile, s.streamUseCase });
        return media::QueryCameraSessionSupport(id, streams, { .stabilization = q.stabilization, .targetFps = Rates(q.frameRates), .highSpeed = q.highSpeed });
    }
    std::vector<std::string> RecordingVideoMimeTypes() { return media::SupportedRecordingVideoMimeTypes(); }
    std::vector<std::string> RecordingAudioMimeTypes() { return media::SupportedRecordingAudioMimeTypes(); }
    int DefaultVideoBitrate(ui::IntSize size, int frameRate) { return media::DefaultVideoBitrate(size, frameRate); }
    int DefaultAudioBitrate(int channels, int sampleRate) { return media::DefaultAudioBitrate(channels, sampleRate); }
    float LinearZoomOf(float ratio, float min, float max) { return media::LinearZoomFromZoomRatio(ratio, min, max); }
    float ZoomRatioOf(float linear, float min, float max) { return media::ZoomRatioFromLinearZoom(linear, min, max); }
    bool MustPlayShutterSound() { return media::MustPlayShutterSound(); }
    void OnCameraPresence(kiln::Function<void(const std::string&, bool)> onChange, rt::Key key) {
        Current().Section([&] {
            using Tell = kiln::Function<void(const std::string&, bool)>;
            auto& latest = Current().Remember<std::shared_ptr<Tell>>([] { return std::make_shared<Tell>(); });
            *latest = std::move(onChange);
            Current().DisposableEffect({}, [latest]() -> kiln::Function<void()> {
                auto kept = media::ListenForCameraPresence([latest](const media::CameraPresenceChange& change) {
                    const Tell tell = *latest;
                    if (!tell) return;
                    for (const auto& id : change.added) tell(id, true);
                    for (const auto& id : change.removed) tell(id, false);
                });
                return [kept] {};
            });
        }, key);
    }

    // --- Opening one --------------------------------------------------------------------------------

    void ScreenFlashReady(std::uint64_t ticket) {
        kiln::Function<void()> ready;
        {
            auto& all = Tickets::Get();
            std::lock_guard lock(all.mutex);
            if (auto one = all.waiting.extract(ticket)) ready = std::move(one.mapped());
        }
        if (ready) ready();
    }
    std::vector<std::uint8_t> Sound::Bytes() const {
        const auto* p = reinterpret_cast<const std::uint8_t*>(m_In.data());
        return { p, p + m_In.size() };
    }
    void Sound::ReplaceWith(const std::vector<std::uint8_t>& bytes) {
        const auto* p = reinterpret_cast<const std::byte*>(bytes.data());
        m_Out.assign(p, p + bytes.size());
        m_Replaced = true;
    }
    std::vector<float> EffectStream::SensorToBuffer() const { return capture::Numbers(m_S.sensorToBuffer); }
    std::vector<float> DrawnFrame::SensorToBuffer() const { return capture::Numbers(m_F.SensorToBufferTransform()); }

    Overlay::Overlay(media::CameraEffectTargets targets, int queueDepth, const ui::Owner& owner, kiln::Function<bool(DrawnFrame&)> onDraw,
                     kiln::Function<void(const std::string&)> onError)
        : m_Effect(targets, queueDepth, owner, std::move(onError)) {
        if (onDraw)
            m_Effect.SetOnDraw([onDraw = std::move(onDraw)](media::OverlayFrame& f) {
                DrawnFrame frame(f);
                return onDraw(frame);
            });
    }
    std::shared_ptr<Overlay> RememberOverlay(const OverlayTargets& t, kiln::Function<bool(DrawnFrame&)> onDraw, kiln::Function<void(const std::string&)> onError, rt::Key key) {
        auto& c = Current();
        ui::Owner* owner = c.Read(ui::LocalOwner);
        if (!owner) throw std::logic_error("an overlay needs a window");
        return c.Remember<std::shared_ptr<Overlay>>([&] {
            return std::make_shared<Overlay>(Targets(t.preview, t.video, t.pictures), t.queueDepth, *owner, std::move(onDraw), std::move(onError));
        }, rt::Keys(reinterpret_cast<std::uintptr_t>(owner)), key);
    }

    CameraSlot& RememberCamera(const std::string& id, const CameraOptions& options, rt::Key input, rt::Key key) {
        CameraSlot* out = nullptr;
        Current().Section([&] {
            auto& c = Current();
            auto& slot = c.Remember<CameraSlot>([] { return CameraSlot{}; });
            slot.camera = c.Remember<std::shared_ptr<media::Camera>>([&] { return std::make_shared<media::Camera>(id, ToOptions(options)); }, rt::Keys(id, input.value)).get();
            out = &slot;
        }, key);
        return *out;
    }
    bool SetDefaultOpenRetry(std::int64_t ms) { return media::SetDefaultCameraOpenRetryCeiling(ms); }
    void SetDefaultForceRepeatingStream(bool enabled) { media::SetDefaultCameraForceRepeatingStream(enabled); }

    void Viewfinder(const Modifier& modifier, CameraSlot& camera, const ViewfinderOptions& o, rt::Key key) {
        Current().Section([&] {
            CameraPreview(modifier, Open(camera), CameraPreviewOptions{ .tapToFocus = o.tapToFocus, .pinchToZoom = o.pinchToZoom, .onTapToFocus = o.onTapToFocus, .stream = o.stream });
        }, key);
    }

    // --- The open camera ----------------------------------------------------------------------------

    CameraStatus StatusOf(CameraSlot& camera) { return CameraStatus(StateOf(Open(camera))); }
    CameraDetails DetailsOf(CameraSlot& camera) { return CameraDetails(Open(camera).Info()); }
    void StartFocus(CameraSlot& camera, const std::vector<FocusPoint>& points, const FocusOptions& options, kiln::Function<void(bool, const std::string&)> done) {
        Open(camera).StartFocusAndMetering(ToAction(points, options), [done = std::move(done)](std::optional<media::FocusMeteringResult> r, std::optional<media::CameraError> e) {
            if (done) done(r && r->isFocusSuccessful, e ? e->message : std::string());
        });
    }
    bool CanFocus(CameraSlot& camera, const std::vector<FocusPoint>& points) { return Open(camera).IsFocusMeteringSupported(ToAction(points, {})); }
    FocusPoint FocusPointOf(ui::Offset touch, ui::IntSize element, int rotation, bool mirrored, ui::IntSize previewSize) {
        const auto p = media::PreviewMeteringPoint(touch, element, rotation, mirrored, previewSize);
        return { .x = p.x, .y = p.y, .area = p.size, .surfaceAspectRatio = p.surfaceAspectRatio };
    }
    bool SetPreviewMirror(CameraSlot& camera, media::MirrorMode mode) { return Open(camera).SetPreviewMirrorMode(mode); }
    bool SetVideoMirror(CameraSlot& camera, media::MirrorMode mode) { return Open(camera).SetVideoMirrorMode(mode); }
    bool SetExtensionStrength(CameraSlot& camera, int strength) { return Open(camera).SetExtensionStrength(strength); }
    bool SetPictureShape(CameraSlot& camera, ui::IntSize shape, int rotation) { return Open(camera).SetStillCropAspectRatio(shape.width, shape.height, rotation); }
    PictureLatency PictureLatencyOf(CameraSlot& camera) {
        const auto e = Open(camera).GetRealtimeCaptureLatencyEstimate();
        return { e.captureMs, e.processingMs };
    }
    OutputNumbers OutputOf(CameraSlot& camera, media::CameraResolutionOutput output, int rotation) {
        const auto i = Open(camera).ResolutionInfo(output, rotation);
        return i ? OutputNumbers{ true, i->size, i->crop, i->rotationDegrees } : OutputNumbers{};
    }
    ui::IntSize PreviewSizeOf(CameraSlot& camera, media::CameraPreviewStream stream) { return Open(camera).PreviewSize(stream); }
    int PreviewRotationOf(CameraSlot& camera, int rotation, media::CameraPreviewStream stream) { return Open(camera).PreviewRotationDegrees(rotation, stream); }
    std::optional<int> VideoQualityOf(CameraSlot& camera) {
        const auto q = Open(camera).SelectedVideoQuality();
        return q ? std::optional(int(*q)) : std::nullopt;
    }
    int SelectedFeatureCount(CameraSlot& camera) {
        const auto all = Open(camera).SelectedFeatures();
        return all ? int(all->size()) : 0;
    }
    Feature SelectedFeatureAt(CameraSlot& camera, int index) {
        const auto all = Open(camera).SelectedFeatures();
        if (!all) throw std::out_of_range("the camera has no selected features");
        return FromFeature(all->at(std::size_t(index)));
    }

    // --- Pictures -----------------------------------------------------------------------------------

    void TakePicture(CameraSlot& camera, const PictureOptions& in, const PictureEvents& events) {
        media::OutputFileOptions out;
        out.file = in.place.file;
        out.rawFile = in.rawPlace.file;
        out.target = ToTarget(in.place);
        out.rawTarget = ToTarget(in.rawPlace);
        if (in.mirrored || in.upsideDown || in.location) {
            media::StillSaveMetadata m{ .reversedHorizontal = in.mirrored, .reversedVertical = in.upsideDown };
            if (const auto& l = in.location) {
                media::StillLocation at{ .latitude = l->latitude, .longitude = l->longitude, .timeMillis = l->timeMs, .provider = l->provider };
                if (l->altitudeMeters) at.altitudeMeters = *l->altitudeMeters;
                if (l->speedMetersPerSecond) at.speedMetersPerSecond = *l->speedMetersPerSecond;
                m.location = std::move(at);
            }
            out.jpegMetadata = std::move(m);
        }
        Open(camera).TakePictureWithCallbacks(std::move(out), {
            .onCaptureStarted = events.onStarted,
            .onCaptureProcessProgressed = events.onProgress,
            .onPostviewBitmapAvailable = events.onPostview,
            .onFinished = [done = events.onDone](media::ImageCaptureResult r) {
                if (!done) return;
                PictureResult result(std::move(r));
                done(result);
            },
        }, in.displayRotation);
    }

    // --- Frames to look at --------------------------------------------------------------------------

    std::vector<std::uint8_t> Frame::Rgba() const {
        if (m_F.format == media::AnalysisFormat::Private) return {};
        if (m_F.format != media::AnalysisFormat::Rgba8888) return media::YuvToRgba(m_F);
        std::vector<std::uint8_t> out;
        const auto row = std::size_t(m_F.width) * 4;
        for (int y = 0; y < m_F.height; ++y) {
            const auto* from = At(0).data + std::size_t(y) * std::size_t(At(0).rowStride);
            out.insert(out.end(), from, from + row);
        }
        return out;
    }
    std::vector<float> Frame::SensorToBuffer() const { return capture::Numbers(m_F.sensorToBufferTransform); }
    std::vector<float> Frame::CoordinateTransform() const { return capture::Numbers(m_F.coordinateTransform); }
    void SetAnalyzer(CameraSlot& camera, kiln::Function<void(Frame&)> onFrame) {
        if (!onFrame) return Open(camera).SetAnalyzer({});
        Open(camera).SetAnalyzer([onFrame = std::move(onFrame)](const media::ImageFrame& f) {
            Frame frame(f);
            onFrame(frame);
        });
    }
    void SetAnalysisRotation(CameraSlot& camera, int rotation) { Open(camera).SetTargetRotation(rotation); }

    // --- Recordings ---------------------------------------------------------------------------------

    media::Recording StartRecording(CameraSlot& camera, const RecordingOptions& options, kiln::Function<void(RecordingEvent&)> onEvent) {
        return Open(camera).StartRecordingWithOptions(ToDestination(options), ToStart(options), ToListener(std::move(onEvent)));
    }

    // --- Two cameras --------------------------------------------------------------------------------

    CameraPair::CameraPair(const std::string& first, const CameraOptions& firstOptions, const std::string& second, const CameraOptions& secondOptions) {
        media::CameraError error;
        m_Pair = media::ConcurrentCamera::Open({ media::ConcurrentCameraConfig{ first, ToOptions(firstOptions) }, media::ConcurrentCameraConfig{ second, ToOptions(secondOptions) } }, &error);
        if (!m_Pair) { m_Error = error.message.empty() ? "the cameras cannot be open together" : error.message; return; }
        m_First.camera = &m_Pair->At(0);
        m_Second.camera = &m_Pair->At(1);
    }
    CameraSlot& CameraPair::First() { capture::Open(m_First); return m_First; }
    CameraSlot& CameraPair::Second() { capture::Open(m_Second); return m_Second; }
    CameraPair& RememberCameraPair(const std::string& first, const CameraOptions& firstOptions, const std::string& second, const CameraOptions& secondOptions, rt::Key input, rt::Key key) {
        return Kept<CameraPair>(rt::Keys(first, second, input.value), key, first, firstOptions, second, secondOptions);
    }

    CameraMix::CameraMix(const std::string& first, const std::string& second, const MixOptions& in) {
        media::CameraError error;
        media::ConcurrentCompositionOptions out;
        out.videoCapture = ToVideo(in.video);
        out.layers = { in.first, in.second };
        out.autoRotationEnabled = in.autoRotation;
        out.effects = ToEffects(in.effects, in.overlays);
        out.viewPort = in.viewPort;
        m_Mix = media::ConcurrentCameraComposition::Open({ first, second }, std::move(out), &error);
        if (!m_Mix) m_Error = error.message.empty() ? "the cameras cannot be open together" : error.message;
    }
    media::ConcurrentCameraComposition& CameraMix::Get() {
        if (!m_Mix) throw std::logic_error(m_Error);
        return *m_Mix;
    }
    CameraStatus CameraMix::Status() const { return CameraStatus(m_Mix ? StateOf(*m_Mix) : media::CameraState{ .type = media::CameraState::Type::Closed, .errorMessage = m_Error }); }
    bool CameraMix::SetPlaces(const media::CameraCompositionSettings& first, const media::CameraCompositionSettings& second) { return m_Mix && m_Mix->SetCompositionSettings({ first, second }); }
    media::Recording CameraMix::StartRecording(const RecordingOptions& options, kiln::Function<void(RecordingEvent&)> onEvent) {
        return Get().StartRecording(ToDestination(options), ToStart(options), ToListener(std::move(onEvent)));
    }
    CameraMix& RememberCameraMix(const std::string& first, const std::string& second, const MixOptions& options, rt::Key input, rt::Key key) {
        return Kept<CameraMix>(rt::Keys(first, second, input.value), key, first, second, options);
    }
    void MixViewfinder(const Modifier& modifier, CameraMix& mix, rt::Key key) {
        Current().Section([&] { if (mix.IsOpen()) CameraPreview(modifier, mix.Get()); }, key);
    }

}
