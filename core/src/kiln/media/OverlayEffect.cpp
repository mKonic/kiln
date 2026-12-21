#include "kiln/media/OverlayEffect.h"
#include "kiln/PlatformPart.h"

#include "kiln/media/Camera.h"
#include "kiln/ui/LayoutNode.h"

#include <algorithm>
#include <map>

namespace kiln::media {
    namespace {
        detail::OverlayStreamFactory& Factory() {
            KILN_PLATFORM_PART(camera);
            static detail::OverlayStreamFactory factory;
            return factory;
        }
    }
    void detail::SetOverlayStreamFactory(OverlayStreamFactory factory) { Factory() = std::move(factory); }

    int OverlayFrame::RotationDegrees(int displayRotation) const {
        CameraInfo camera;
        camera.facing = m_Stream->frontFacing ? LensFacing::Front : LensFacing::Back;
        camera.sensorOrientation = m_Stream->sensorOrientation;
        return PreviewRotation(camera, displayRotation);
    }
    void OverlayFrame::DrawOverlay(const kiln::Function<void(ui::DrawScope&)>& draw) {
        const auto size = Size();
        const auto pixels = m_Owner->RenderToPixels(size.width, size.height, draw);
        if (!pixels.empty()) m_Overlay = gfx::ImageBitmap::FromPixels(size.width, size.height, pixels, true);
    }

    struct OverlayEffect::Processor final : SurfaceProcessor, std::enable_shared_from_this<Processor> {
        struct Active {
            Stream stream;
            std::shared_ptr<detail::OverlayStream> frames;
        };
        const ui::Owner* owner = nullptr;
        int queueDepth = 0, nextCall = 0;
        bool closed = false;
        std::vector<std::shared_ptr<Active>> streams;
        std::shared_ptr<kiln::Function<bool(OverlayFrame&)>> onDraw;   // shared: it can be replaced while it runs
        std::map<int, kiln::Function<void(DrawResult)>> calls;

        ui::PlatformSurface Start(const Stream& stream) override {
            if (closed || !Factory()) return {};
            auto active = std::make_shared<Active>();
            active->stream = stream;
            active->frames = Factory()(stream, queueDepth, [weak = weak_from_this(), a = std::weak_ptr(active)](std::int64_t timestamp, int ask, int call) {
                if (const auto self = weak.lock()) if (const auto from = a.lock()) self->OnFrame(*from, timestamp, ask, call);
            });
            if (!active->frames) return {};
            active->frames->SetAsks(onDraw != nullptr);
            streams.push_back(active);
            return active->frames->Input();
        }
        void Stop(const Stream& stream) override {
            const auto it = std::ranges::find_if(streams, [&](const auto& s) { return s->stream.output == stream.output; });
            if (it == streams.end()) return;
            const auto active = *it;
            streams.erase(it);
            active->frames->Close();
            if (streams.empty()) for (auto& [call, done] : std::exchange(calls, {})) if (done) done(DrawResult::InvalidSurface);
        }

        void OnFrame(Active& from, std::int64_t timestamp, int ask, int call) {
            if (!ask) { Finish(call, DrawResult::FrameNotFound); return; }
            OverlayFrame frame(from.stream, timestamp, *owner);
            const auto listener = onDraw;
            const bool draw = !listener || (*listener)(frame);
            from.frames->Answer(ask, draw, frame.m_Overlay);
            Finish(call, draw ? DrawResult::Success : DrawResult::CancelledByCaller);
        }
        void Finish(int call, DrawResult result) {
            if (auto found = calls.extract(call); found && found.mapped()) found.mapped()(result);
        }
    };

    OverlayEffect::OverlayEffect(CameraEffectTargets targets, int queueDepth, const ui::Owner& owner, kiln::Function<void(const std::string&)> onError)
        : m_Processor(std::make_shared<Processor>()), m_Effect(std::make_shared<CameraEffect>()) {
        m_Processor->owner = &owner;
        m_Processor->queueDepth = std::max(0, queueDepth);
        *m_Effect = { .targets = targets, .surfaceProcessor = m_Processor, .onError = std::move(onError), .inputIsSurfaceTexture = true };
    }
    OverlayEffect::~OverlayEffect() {
        // The camera may still send frames: they end here.
        m_Processor->closed = true;
        m_Processor->onDraw = {};
        while (!m_Processor->streams.empty()) m_Processor->Stop(m_Processor->streams.back()->stream);
    }
    int OverlayEffect::QueueDepth() const { return m_Processor->queueDepth; }
    void OverlayEffect::SetOnDraw(kiln::Function<bool(OverlayFrame&)> onDraw) {
        auto& p = *m_Processor;
        p.onDraw = onDraw ? std::make_shared<kiln::Function<bool(OverlayFrame&)>>(std::move(onDraw)) : nullptr;
        for (const auto& s : p.streams) s->frames->SetAsks(p.onDraw != nullptr);
    }
    void OverlayEffect::DrawFrame(std::int64_t timestampNs, kiln::Function<void(DrawResult)> done) {
        auto& p = *m_Processor;
        if (p.streams.empty()) {
            if (done) done(DrawResult::InvalidSurface);
            return;
        }
        const int call = ++p.nextCall;
        p.calls.emplace(call, std::move(done));
        p.streams.back()->frames->DrawFrame(timestampNs, call);
    }
}
