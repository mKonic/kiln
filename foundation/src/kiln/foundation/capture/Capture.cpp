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
        std::vector<float> Numbers(const std::optional<std::array<float, 9>>& m) { return m ? std::vector<float>(m->begin(), m->end()) : std::vector<float>{}; }
        std::optional<std::pair<int, int>> Rates(const FrameRates& r) { return r.minimum || r.maximum ? std::optional(std::pair{ r.minimum, r.maximum }) : std::nullopt; }

        // The state of what may be another camera at the next run: its own state then, at once.
        template<typename C>
        media::CameraState StateOf(C& camera) {
            if (!rt::Composition::Current()) return camera.State();
            auto& flow = camera.StateFlow();
            return rt::CollectAsState(flow, rt::Key(std::int64_t(reinterpret_cast<std::uintptr_t>(flow.Identity())))).Get();
        }

        std::optional<media::ResolutionSelector> ToSelector(const std::optional<CameraSizeChoice>& in) {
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
        media::ScreenFlash ToScreenFlash(const ImageCaptureOptions& in) {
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
            explicit StepProcessor(RecordedSoundStep s) : m_S(std::move(s)) {}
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
                    RecordedSound sound(m_In, input, m_Made);
                    m_S.onSound(sound);
                    if (sound.Replaced()) m_Out = m_Made;
                }
                return input.size();
            }
            std::span<const std::byte> GetOutput() override { return std::exchange(m_Out, {}); }
            void Flush() override { m_Out = {}; if (m_S.onFlush) m_S.onFlush(); }
            void Reset() override { m_Out = {}; if (m_S.onEnd) m_S.onEnd(); }
        private:
            RecordedSoundStep m_S;
            AudioFormat m_In;
            std::vector<std::byte> m_Made;
            std::span<const std::byte> m_Out;
        };

        media::VideoCaptureOptions ToVideo(const VideoCaptureOptions& in) {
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

        struct ImageProcessor_ final : media::ImageProcessor {
            explicit ImageProcessor_(CameraEffect e) : effect(std::move(e)) {}
            gfx::ImageBitmap Process(const gfx::ImageBitmap& image, int rotation) override { return effect.onImage(image, rotation); }
            CameraEffect effect;
        };
        bool Takes(const CameraEffect& e, media::DynamicRange range) {
            return e.takesRange ? e.takesRange(range) : range == media::DynamicRange{ media::DynamicRangeEncoding::Sdr, 8 };
        }
        template<typename Base>
        struct FrameProcessor : Base {
            explicit FrameProcessor(CameraEffect e) : effect(std::move(e)) {}
            bool SupportsDynamicRange(media::DynamicRange range) const override { return Takes(effect, range); }
            bool SupportsOutputCrop() const override { return effect.cropsOutput; }
            ui::PlatformSurface Start(const media::SurfaceProcessor::Stream& s) override {
                CameraEffectStream stream(s);
                return { effect.onStart ? effect.onStart(stream) : nullptr };
            }
            bool UpdateOutputTransform(const media::SurfaceProcessor::Stream& s) override {
                CameraEffectStream stream(s);
                return effect.onTransform && effect.onTransform(stream);
            }
            void Stop(const media::SurfaceProcessor::Stream& s) override {
                CameraEffectStream stream(s);
                if (effect.onStop) effect.onStop(stream);
            }
            CameraEffect effect;
        };
        struct SharedProcessor final : FrameProcessor<media::SharedSurfaceProcessor> {
            using FrameProcessor::FrameProcessor;
            struct Shared final : Session {
                Shared(CameraEffect e, std::int64_t i, void* w) : effect(std::move(e)), id(i), input(w) {}
                ~Shared() override { if (effect.onShareEnd) effect.onShareEnd(id); }
                ui::PlatformSurface Input() const override { return { input }; }
                bool AddOutput(const media::SurfaceProcessor::Stream& s) override {
                    CameraEffectStream stream(s, id);
                    return effect.onShareOutput && effect.onShareOutput(stream);
                }
                bool UpdateOutputTransform(const media::SurfaceProcessor::Stream& s) override {
                    CameraEffectStream stream(s, id);
                    return effect.onShareTransform && effect.onShareTransform(stream);
                }
                void RemoveOutput(media::CameraEffectTargets t) noexcept override {
                    if (effect.onShareOutputEnd)
                        effect.onShareOutputEnd(id, (t & media::CameraEffectTargets::Preview) != media::CameraEffectTargets::None,
                                                (t & media::CameraEffectTargets::VideoCapture) != media::CameraEffectTargets::None);
                }
                CameraEffect effect;
                std::int64_t id;
                void* input;
            };
            std::unique_ptr<Session> OpenShared(const media::SurfaceProcessor::Stream& input) override {
                static std::atomic<std::int64_t> next{ 1 };
                const std::int64_t id = next++;
                CameraEffectStream stream(input, id);
                void* window = effect.onShare(stream);
                return window ? std::make_unique<Shared>(effect, id, window) : nullptr;
            }
        };
        media::CameraEffectTargets Targets(bool preview, bool video, bool images) {
            using enum media::CameraEffectTargets;
            return (preview ? Preview : None) | (video ? VideoCapture : None) | (images ? ImageCapture : None);
        }
        std::vector<std::shared_ptr<media::CameraEffect>> ToEffects(const std::vector<CameraEffect>& effects, const std::vector<std::shared_ptr<CameraOverlay>>& overlays) {
            std::vector<std::shared_ptr<media::CameraEffect>> out;
            for (const auto& e : effects) {
                auto made = std::make_shared<media::CameraEffect>();
                made->targets = Targets(e.preview, e.video, e.images);
                if (e.onImage) made->imageProcessor = std::make_shared<ImageProcessor_>(e);
                else if (e.onShare) made->surfaceProcessor = std::make_shared<SharedProcessor>(e);
                else made->surfaceProcessor = std::make_shared<FrameProcessor<media::SurfaceProcessor>>(e);
                made->onError = e.onError;
                made->inputIsSurfaceTexture = e.inputIsSurfaceTexture;
                out.push_back(std::move(made));
            }
            for (const auto& o : overlays) if (o) out.push_back(o->Get());
            return out;
        }

        media::OrdinaryCameraFeature ToFeature(const CameraFeature& f) {
            switch (f.kind) {
                case CameraFeatureKind::Stabilization: return f.stabilization;
                case CameraFeatureKind::FrameRates: return std::pair{ f.minFrameRate, f.maxFrameRate };
                case CameraFeatureKind::Quality: return f.quality;
                case CameraFeatureKind::ImageFormat: return f.imageFormat;
                case CameraFeatureKind::Hlg10: break;
            }
            return media::CameraGroupDynamicRange::Hlg10;
        }
        CameraFeature FromFeature(const media::OrdinaryCameraFeature& in) {
            CameraFeature f;
            if (auto* s = std::get_if<media::StabilizationMode>(&in)) { f.kind = CameraFeatureKind::Stabilization; f.stabilization = *s; }
            else if (auto* r = std::get_if<std::pair<int, int>>(&in)) { f.kind = CameraFeatureKind::FrameRates; f.minFrameRate = r->first; f.maxFrameRate = r->second; }
            else if (auto* q = std::get_if<media::Quality>(&in)) { f.kind = CameraFeatureKind::Quality; f.quality = *q; }
            else if (auto* p = std::get_if<media::ImageCaptureFormat>(&in)) { f.kind = CameraFeatureKind::ImageFormat; f.imageFormat = *p; }
            return f;
        }

        media::CameraOptions ToOptions(const CameraOptions& in) {
            media::CameraOptions out;
            if (const auto& p = in.images) {
                media::ImageCaptureOptions still;
                still.captureMode = p->captureMode;
                still.flashMode = p->flashMode;
                still.jpegQuality = p->jpegQuality;
                still.targetAspectRatio = p->targetAspectRatio;
                still.postviewEnabled = p->postview;
                still.outputFormat = p->format;
                still.screenFlash = ToScreenFlash(*p);
                still.ultraHighResolutionSensorEnabled = p->ultraHighResolution;
                still.resolutionSelector = ToSelector(p->imageSize);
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
                    case GalleryValueKind::Bool: value = v.i64 != 0; break;
                    case GalleryValueKind::I64: value = v.i64; break;
                    case GalleryValueKind::F64: value = v.f64; break;
                    case GalleryValueKind::Text: value = v.text; break;
                    case GalleryValueKind::Bytes: value = v.bytes; break;
                }
                out.emplace_back(v.column, std::move(value));
            }
            return out;
        }
        media::StillSaveTarget ToTarget(const ImagePlace& in) {
            if (!in.file.empty()) return {};
            if (in.gallery) {
                media::MediaStoreStillOutput out;
                if (!in.gallery->collection.empty()) out.collectionUri = in.gallery->collection;
                out.contentValues = ToColumns(in.gallery->values);
                return out;
            }
            if (in.write)
                return media::StillOutputStream{ [write = in.write](std::span<const std::uint8_t> all) {
                    ImageBytes bytes(all);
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

        // Remember normally retires the old value after composition. A camera must be
        // closed before its replacement opens, including when a pair shares a lens.
        //
        // Those of content that goes away close after composition, or after its exit animation: until
        // then two cameras and a single one keep each other from opening. What was refused for that
        // reads this state, and is opened again when a camera was let go.
        rt::State<int>& LetGo() { static auto* s = new rt::State<int>(0); return *s; }
        template<typename T, typename Open>
        T& Kept(rt::Keys keys, rt::Key key, Open open) {
            constexpr bool two = !std::is_same_v<T, media::Camera>;
            struct Session {
                rt::Keys keys;
                std::unique_ptr<T> value;
                bool refused = false;
                int asOf = 0;
                ~Session() { Close(); }
                void Close() {
                    if (!value) return;
                    value.reset();
                    if (!refused) LetGo().Set(LetGo().Peek() + 1);
                }
            };
            auto& session = Current().RememberNew<Session>({}, key);
            if (!session.value || session.keys != keys || (session.refused && session.asOf != LetGo().Get())) {
                session.Close();
                session.refused = media::detail::CamerasHeld(two);
                session.asOf = LetGo().Peek();
                session.value = open();
                session.keys = std::move(keys);
            }
            if (session.refused) (void)LetGo().Get();
            return *session.value;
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
    std::vector<ui::IntSize> CameraDetails::Sizes(CameraSizesOf of) const {
        switch (of) {
            case CameraSizesOf::Preview: return m_I.previewSizes;
            case CameraSizesOf::Jpeg: return m_I.jpegSizes;
            case CameraSizesOf::Yuv: return m_I.yuvSizes;
            case CameraSizesOf::JpegUltraHdr: return m_I.jpegRSizes;
            case CameraSizesOf::Raw: return m_I.rawSizes;
            case CameraSizesOf::MaximumResolutionJpeg: return m_I.maximumResolutionJpegSizes;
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
    std::optional<CameraDetails> CameraDetailsOf(const std::string& id) {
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

    std::vector<ui::IntSize> CameraExtension::Sizes(CameraSizesOf of) const {
        return of == CameraSizesOf::Preview ? m_C.previewSizes : of == CameraSizesOf::Jpeg ? m_C.jpegSizes : of == CameraSizesOf::Yuv ? m_C.yuvSizes
            : of == CameraSizesOf::JpegUltraHdr ? m_C.jpegRSizes : std::vector<ui::IntSize>{};
    }
    ExtensionControls CameraExtension::Controls() const {
        const auto& c = m_C.controls;
        ExtensionControls out{ .zoomRatio = c.zoomRatio, .cropRegion = c.cropRegion, .autofocus = c.autofocus, .focusRegions = c.afRegions, .exposureRegions = c.aeRegions,
                               .whiteBalanceRegions = c.awbRegions, .flash = c.flash, .torch = c.torch, .exposureCompensation = c.exposureCompensation,
                               .exposureLock = c.aeLock, .whiteBalanceLock = c.awbLock, .strength = m_C.strengthAvailable, .currentMode = m_C.currentModeAvailable,
                               .postview = m_C.postviewAvailable, .progress = m_C.captureProcessProgressAvailable };
        if (m_Latency) { out.minLatencyMs = m_Latency->minimumMs; out.maxLatencyMs = m_Latency->maximumMs; }
        return out;
    }
    std::optional<CameraExtension> ExtensionOf(const std::string& id, media::ExtensionMode mode) {
        auto c = media::ExtensionCapabilities(id, mode);
        if (!c) return std::nullopt;
        return CameraExtension(std::move(*c), media::EstimatedCaptureLatencyRange(id, mode));
    }
    media::CameraSessionSupport CanOpen(const std::string& id, const CameraSessionQuestion& q) {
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
    std::vector<std::uint8_t> RecordedSound::Bytes() const {
        const auto* p = reinterpret_cast<const std::uint8_t*>(m_In.data());
        return { p, p + m_In.size() };
    }
    void RecordedSound::ReplaceWith(const std::vector<std::uint8_t>& bytes) {
        const auto* p = reinterpret_cast<const std::byte*>(bytes.data());
        m_Out.assign(p, p + bytes.size());
        m_Replaced = true;
    }
    std::vector<float> CameraEffectStream::SensorToBuffer() const { return capture::Numbers(m_S.sensorToBuffer); }
    std::vector<float> CameraDrawnFrame::SensorToBuffer() const { return capture::Numbers(m_F.SensorToBufferTransform()); }

    CameraOverlay::CameraOverlay(media::CameraEffectTargets targets, int queueDepth, const ui::Owner& owner, kiln::Function<bool(CameraDrawnFrame&)> onDraw,
                     kiln::Function<void(const std::string&)> onError)
        : m_Effect(targets, queueDepth, owner, std::move(onError)) {
        if (onDraw)
            m_Effect.SetOnDraw([onDraw = std::move(onDraw)](media::OverlayFrame& f) {
                CameraDrawnFrame frame(f);
                return onDraw(frame);
            });
    }
    std::shared_ptr<CameraOverlay> RememberCameraOverlay(const CameraOverlayTargets& t, kiln::Function<bool(CameraDrawnFrame&)> onDraw, kiln::Function<void(const std::string&)> onError, rt::Key key) {
        auto& c = Current();
        ui::Owner* owner = c.Read(ui::LocalOwner);
        if (!owner) throw std::logic_error("an overlay needs a window");
        return c.Remember<std::shared_ptr<CameraOverlay>>([&] {
            return std::make_shared<CameraOverlay>(Targets(t.preview, t.video, t.images), t.queueDepth, *owner, std::move(onDraw), std::move(onError));
        }, rt::Keys(reinterpret_cast<std::uintptr_t>(owner)), key);
    }

    Camera& RememberCamera(const std::string& id, const CameraOptions& options, rt::Key input, rt::Key key) {
        Camera* out = nullptr;
        Current().Section([&] {
            auto& c = Current();
            out = &c.RememberNew<Camera>({}, {});
            out->Set(&Kept<media::Camera>(rt::Keys(id, input.value), {}, [&] {
                out->Set(nullptr);
                return std::make_unique<media::Camera>(id, ToOptions(options));
            }));
        }, key);
        return *out;
    }
    bool SetDefaultOpenRetry(std::int64_t ms) { return media::SetDefaultCameraOpenRetryCeiling(ms); }
    void SetDefaultForceRepeatingStream(bool enabled) { media::SetDefaultCameraForceRepeatingStream(enabled); }

    void CameraViewfinder(const Modifier& modifier, Camera& camera, const CameraViewfinderOptions& o, rt::Key key) {
        Current().Section([&] {
            CameraPreview(modifier, camera.Get(), CameraPreviewOptions{ .tapToFocus = o.tapToFocus, .pinchToZoom = o.pinchToZoom, .onTapToFocus = o.onTapToFocus, .stream = o.stream });
        }, key);
    }

    // --- The open camera ----------------------------------------------------------------------------

    namespace {
        CameraState ToState(const media::CameraState& s) {
            CameraState o;
            o.type = s.type;
            o.error = s.error;
            o.errorMessage = s.errorMessage;
            o.zoomRatio = s.zoom.zoomRatio;
            o.minZoomRatio = s.zoom.minZoomRatio;
            o.maxZoomRatio = s.zoom.maxZoomRatio;
            o.linearZoom = s.zoom.linearZoom;
            o.activeIntrinsicZoomRatio = s.zoom.activeIntrinsicZoomRatio;
            o.exposureCompensation = s.exposure.exposureCompensationIndex;
            o.minExposureCompensation = s.exposure.rangeLower;
            o.maxExposureCompensation = s.exposure.rangeUpper;
            o.exposureStepNumerator = s.exposure.stepNumerator;
            o.exposureStepDenominator = s.exposure.stepDenominator;
            o.torchOn = s.torch == media::TorchState::On;
            o.torchStrengthLevel = s.torchStrengthLevel;
            o.lowLightBoost = s.lowLightBoost;
            o.nightMode = s.nightModeIndicator;
            if (s.stabilization) o.stabilization = int(*s.stabilization);
            o.extensionStrength = s.extensionStrength;
            if (s.currentExtensionMode) o.extensionMode = int(*s.currentExtensionMode);
            return o;
        }
        std::string Why(const std::optional<media::CameraError>& e) { return !e ? std::string() : e->message.empty() ? "it could not be done" : e->message; }
        media::CameraDone ToDone(kiln::Function<void(const std::string&)> done) {
            if (!done) return {};
            return [done = std::move(done)](std::optional<media::CameraError> e) { done(Why(e)); };
        }

        // The recordings that are not over, by their number.
        struct Recordings {
            std::mutex mutex;
            std::int64_t next = 1;
            std::map<std::int64_t, std::shared_ptr<media::Recording>> all;
            static Recordings& Get() { static Recordings all; return all; }
            std::shared_ptr<media::Recording> Find(std::int64_t id) {
                std::lock_guard lock(mutex);
                const auto it = all.find(id);
                return it == all.end() ? nullptr : it->second;
            }
        };
        // `start` is given the listener that forgets the recording after its last event.
        template<typename F>
        std::int64_t Record(kiln::Function<void(RecordingEvent&)> onEvent, F&& start) {
            auto& r = Recordings::Get();
            const auto over = std::make_shared<std::atomic<bool>>(false);
            std::int64_t id = 0;
            { std::lock_guard lock(r.mutex); id = r.next++; }
            auto made = std::make_shared<media::Recording>(start([onEvent = std::move(onEvent), over, id](const media::VideoRecordEvent& e) {
                if (onEvent) {
                    RecordingEvent event(e);
                    onEvent(event);
                }
                if (e.type != media::VideoRecordEvent::Type::Finalize) return;
                auto& r = Recordings::Get();
                std::shared_ptr<media::Recording> last;
                std::lock_guard lock(r.mutex);
                *over = true;
                if (auto one = r.all.extract(id)) last = std::move(one.mapped());
            }));
            std::lock_guard lock(r.mutex);
            if (!*over) r.all.emplace(id, std::move(made));
            return id;
        }
    }

    media::Camera& Camera::Get() {
        if (!m_C) throw std::logic_error("the camera is not there");
        return *m_C;
    }
    CameraState Camera::Status() { return ToState(StateOf(Get())); }
    void Camera::SetZoomRatio(float ratio, kiln::Function<void(const std::string&)> done) { Get().SetZoomRatio(ratio, ToDone(std::move(done))); }
    void Camera::SetLinearZoom(float zoom, kiln::Function<void(const std::string&)> done) { Get().SetLinearZoom(zoom, ToDone(std::move(done))); }
    void Camera::SetTorchEnabled(bool on, kiln::Function<void(const std::string&)> done) { Get().EnableTorch(on, ToDone(std::move(done))); }
    void Camera::SetTorchStrengthLevel(int level, kiln::Function<void(const std::string&)> done) { Get().SetTorchStrengthLevel(level, ToDone(std::move(done))); }
    void Camera::SetLowLightBoostEnabled(bool on, kiln::Function<void(const std::string&)> done) { Get().EnableLowLightBoost(on, ToDone(std::move(done))); }
    void Camera::SetExposureCompensation(int index, kiln::Function<void(const std::string&)> done) { Get().SetExposureCompensationIndex(index, ToDone(std::move(done))); }
    void Camera::CancelFocus(kiln::Function<void(const std::string&)> done) { Get().CancelFocusAndMetering(ToDone(std::move(done))); }
    void Camera::StartFocus(const std::vector<FocusPoint>& points, const FocusOptions& options, kiln::Function<void(bool, const std::string&)> done) {
        Get().StartFocusAndMetering(ToAction(points, options), [done = std::move(done)](std::optional<media::FocusMeteringResult> r, std::optional<media::CameraError> e) {
            if (done) done(r && r->isFocusSuccessful, Why(e));
        });
    }
    bool Camera::CanFocus(const std::vector<FocusPoint>& points) { return Get().IsFocusMeteringSupported(ToAction(points, {})); }
    FocusPoint FocusPointOf(ui::Offset touch, ui::IntSize element, int rotation, bool mirrored, ui::IntSize previewSize) {
        const auto p = media::PreviewMeteringPoint(touch, element, rotation, mirrored, previewSize);
        return { .x = p.x, .y = p.y, .area = p.size, .surfaceAspectRatio = p.surfaceAspectRatio };
    }
    ImageLatency Camera::GetImageLatency() {
        const auto e = Get().GetRealtimeCaptureLatencyEstimate();
        return { e.captureMs, e.processingMs };
    }
    CameraOutputNumbers Camera::Output(media::CameraResolutionOutput output, int rotation) {
        const auto i = Get().ResolutionInfo(output, rotation);
        return i ? CameraOutputNumbers{ true, i->size, i->crop, i->rotationDegrees } : CameraOutputNumbers{};
    }
    std::optional<int> Camera::VideoQuality() {
        const auto q = Get().SelectedVideoQuality();
        return q ? std::optional(int(*q)) : std::nullopt;
    }
    int Camera::SelectedFeatureCount() {
        (void)StateOf(Get());
        const auto all = Get().SelectedFeatures();
        return all ? int(all->size()) : 0;
    }
    CameraFeature Camera::SelectedFeatureAt(int index) {
        const auto all = Get().SelectedFeatures();
        if (!all) throw std::out_of_range("the camera has no selected features");
        return FromFeature(all->at(std::size_t(index)));
    }

    // --- Pictures -----------------------------------------------------------------------------------

    void Camera::TakeImage(const TakeImageOptions& in, const TakeImageEvents& events) {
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
        Get().TakePictureWithCallbacks(std::move(out), {
            .onCaptureStarted = events.onStarted,
            .onCaptureProcessProgressed = events.onProgress,
            .onPostviewBitmapAvailable = events.onPostview,
            .onFinished = [done = events.onDone](media::ImageCaptureResult r) {
                if (!done) return;
                TakenImage result(std::move(r));
                done(result);
            },
        }, in.displayRotation);
    }

    // --- Frames to look at --------------------------------------------------------------------------

    std::vector<std::uint8_t> CameraFrame::Rgba() const {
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
    std::vector<float> CameraFrame::SensorToBuffer() const { return capture::Numbers(m_F.sensorToBufferTransform); }
    std::vector<float> CameraFrame::CoordinateTransform() const { return capture::Numbers(m_F.coordinateTransform); }
    void Camera::SetAnalyzer(kiln::Function<void(CameraFrame&)> onFrame) {
        if (!onFrame) return Get().SetAnalyzer({});
        Get().SetAnalyzer([onFrame = std::move(onFrame)](const media::ImageFrame& f) {
            CameraFrame frame(f);
            onFrame(frame);
        });
    }

    // --- Recordings ---------------------------------------------------------------------------------

    std::int64_t Camera::StartRecording(const RecordingOptions& options, kiln::Function<void(RecordingEvent&)> onEvent) {
        return Record(std::move(onEvent), [&](auto listener) { return Get().StartRecordingWithOptions(ToDestination(options), ToStart(options), std::move(listener)); });
    }
    void PauseRecording(std::int64_t id) { if (auto r = Recordings::Get().Find(id)) r->Pause(); }
    void ResumeRecording(std::int64_t id) { if (auto r = Recordings::Get().Find(id)) r->Resume(); }
    void MuteRecording(std::int64_t id, bool muted) { if (auto r = Recordings::Get().Find(id)) r->Mute(muted); }
    void StopRecording(std::int64_t id) { if (auto r = Recordings::Get().Find(id)) r->Stop(); }
    bool IsRecordingActive(std::int64_t id) { const auto r = Recordings::Get().Find(id); return r && r->Active(); }
    bool IsRecordingPersistent(std::int64_t id) { const auto r = Recordings::Get().Find(id); return r && r->IsPersistent(); }
    std::string DetachRecording(std::int64_t id) { const auto r = Recordings::Get().Find(id); return r ? Why(r->DetachSource()) : "the recording is over"; }
    std::string AttachRecording(std::int64_t id, Camera& camera) { const auto r = Recordings::Get().Find(id); return r ? Why(r->BindSource(camera.Get())) : "the recording is over"; }

    // --- Two cameras --------------------------------------------------------------------------------

    CameraPair::CameraPair(const std::string& first, const CameraOptions& firstOptions, const std::string& second, const CameraOptions& secondOptions) {
        media::CameraError error;
        m_Pair = media::ConcurrentCamera::Open({ media::ConcurrentCameraConfig{ first, ToOptions(firstOptions) }, media::ConcurrentCameraConfig{ second, ToOptions(secondOptions) } }, &error);
        if (!m_Pair) { m_Error = error.message.empty() ? "the cameras cannot be open together" : error.message; return; }
        m_First.Set(&m_Pair->At(0));
        m_Second.Set(&m_Pair->At(1));
    }
    Camera& CameraPair::First() { (void)m_First.Get(); return m_First; }
    Camera& CameraPair::Second() { (void)m_Second.Get(); return m_Second; }
    CameraPair& RememberCameraPair(const std::string& first, const CameraOptions& firstOptions, const std::string& second, const CameraOptions& secondOptions, rt::Key input, rt::Key key) {
        return Kept<CameraPair>(rt::Keys(first, second, input.value), key, [&] {
            return std::make_unique<CameraPair>(first, firstOptions, second, secondOptions);
        });
    }

    CameraMix::CameraMix(const std::string& first, const std::string& second, const CameraMixOptions& in) {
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
    CameraState CameraMix::Status() const { return ToState(m_Mix ? StateOf(*m_Mix) : media::CameraState{ .type = media::CameraState::Type::Closed, .errorMessage = m_Error }); }
    bool CameraMix::SetPlaces(const media::CameraCompositionSettings& first, const media::CameraCompositionSettings& second) { return m_Mix && m_Mix->SetCompositionSettings({ first, second }); }
    std::int64_t CameraMix::StartRecording(const RecordingOptions& options, kiln::Function<void(RecordingEvent&)> onEvent) {
        return Record(std::move(onEvent), [&](auto listener) { return Get().StartRecording(ToDestination(options), ToStart(options), std::move(listener)); });
    }
    CameraMix& RememberCameraMix(const std::string& first, const std::string& second, const CameraMixOptions& options, rt::Key input, rt::Key key) {
        return Kept<CameraMix>(rt::Keys(first, second, input.value), key, [&] {
            return std::make_unique<CameraMix>(first, second, options);
        });
    }
    void CameraMixViewfinder(const Modifier& modifier, CameraMix& mix, rt::Key key) {
        Current().Section([&] { if (mix.IsOpen()) CameraPreview(modifier, mix.Get()); }, key);
    }

}
