#include "kiln/foundation/CallbackInput.h"

#include "kiln/foundation/CallbackLatest.h"
#include "kiln/foundation/IndirectDrag.h"
#include "kiln/ui/IndirectPointer.h"
#include "kiln/ui/LayoutNode.h"

#include <utility>

namespace kiln::foundation {

    using detail::Call;
    using detail::Latest;

    // --- Nested scrolling ---------------------------------------------------------------------------

    namespace {
        class CallbackConnection final : public ui::NestedScrollConnection {
        public:
            std::shared_ptr<NestedScrolling> box = std::make_shared<NestedScrolling>();
            Offset OnPreScroll(Offset available, ui::NestedScrollSource source) override { return Call(box, &NestedScrolling::onPreScroll, available, source); }
            Offset OnPostScroll(Offset consumed, Offset available, ui::NestedScrollSource source) override {
                return Call(box, &NestedScrolling::onPostScroll, consumed, available, source);
            }
            rt::Task<Offset> OnPreFling(Offset available) override { co_return Call(box, &NestedScrolling::onPreFling, available); }
            rt::Task<Offset> OnPostFling(Offset consumed, Offset available) override { co_return Call(box, &NestedScrolling::onPostFling, consumed, available); }
        };
        std::shared_ptr<ui::NestedScrollConnection> ConnectionOf(NestedScrolling scrolling) {
            auto fresh = std::make_shared<CallbackConnection>();
            if (auto* c = rt::Composition::Current()) fresh = c->Remember<std::shared_ptr<CallbackConnection>>([&] { return fresh; });
            *fresh->box = std::move(scrolling);
            return fresh;
        }
    }
    NestedScroller& RememberNestedScroller(rt::Key key) { return rt::Composition::Current()->RememberNew<NestedScroller>({}, key); }
    Modifier NestedScrollBy(Modifier m, NestedScrolling scrolling) { return NestedScroll(std::move(m), ConnectionOf(std::move(scrolling))); }
    Modifier NestedScrollBy(Modifier m, NestedScrolling scrolling, NestedScroller& scroller) {
        return NestedScroll(std::move(m), ConnectionOf(std::move(scrolling)), scroller.Dispatcher());
    }

    // --- Content from elsewhere -----------------------------------------------------------------------

    TransferableContentPtr ReceivedContent::Rest() const {
        std::size_t i = 0;
        return m_Content->Consume([&](const ui::ClipItem&) { return bool(m_Taken[i++]); }, m_Content);
    }
    namespace {
        struct CallbackReceiver final : ReceiveContentListener {
            std::shared_ptr<ContentReceiving> box = std::make_shared<ContentReceiving>();
            void OnDragStart() override { Call(box, &ContentReceiving::onDragStart); }
            void OnDragEnd() override { Call(box, &ContentReceiving::onDragEnd); }
            void OnDragEnter() override { Call(box, &ContentReceiving::onDragEnter); }
            void OnDragExit() override { Call(box, &ContentReceiving::onDragExit); }
            TransferableContentPtr OnReceive(TransferableContentPtr content) override {
                if (!content || content->clipEntry.items.empty()) return content;
                ReceivedContent received(content);
                Call(box, &ContentReceiving::onReceive, received);
                return received.Rest();
            }
        };
    }
    Modifier ReceivesContent(Modifier m, ContentReceiving receiving) {
        auto held = std::make_shared<CallbackReceiver>();
        if (auto* c = rt::Composition::Current()) held = c->Remember<std::shared_ptr<CallbackReceiver>>([&] { return held; });
        *held->box = std::move(receiving);
        return ContentReceiver(std::move(m), held);
    }

    // --- Interactions -------------------------------------------------------------------------------

    std::uint64_t InteractionStart(std::shared_ptr<MutableInteractionSource> source, Interaction::Kind kind, Offset position) {
        return source ? source->Start(kind, position) : 0;
    }
    void InteractionEnd(std::shared_ptr<MutableInteractionSource> source, Interaction::Kind kind, std::uint64_t id) { if (source) source->End(kind, id); }
    void InteractionCancel(std::shared_ptr<MutableInteractionSource> source, Interaction::Kind kind, std::uint64_t id) { if (source) source->Cancel(kind, id); }
    bool IsInteracting(std::shared_ptr<MutableInteractionSource> source, Interaction::Kind kind) {
        if (!source) return false;
        switch (kind) {
        case Interaction::Kind::Press: return source->IsPressed();
        case Interaction::Kind::Hover: return source->IsHovered();
        case Interaction::Kind::Focus: return source->IsFocused();
        case Interaction::Kind::Drag: return source->IsDragged();
        case Interaction::Kind::DragAndDropHover: return source->IsDragAndDropHovered();
        }
        return false;
    }
    void OnInteractions(std::shared_ptr<MutableInteractionSource> source, kiln::Function<void(Interaction::Kind, Interaction::Phase, Offset)> callback, rt::Key key) {
        struct Watch { kiln::Function<void(Interaction::Kind, Interaction::Phase, Offset)> run; };
        auto* c = rt::Composition::Current();
        c->Section([&] {
            auto box = Latest(Watch{ std::move(callback) });
            c->DisposableEffect(rt::Keys(reinterpret_cast<std::uintptr_t>(source.get())), [box, source]() -> kiln::Function<void()> {
                if (!source) return {};
                const auto token = source->Subscribe([box](const Interaction& i) { Call(box, &Watch::run, i.kind, i.phase, i.position); });
                return [source, token] { source->Unsubscribe(token); };
            });
        }, key);
    }

    namespace {
        using DrawIndication = kiln::Function<void(ui::ContentDrawScope&, IndicationState)>;
        struct IndicationParams {
            std::shared_ptr<MutableInteractionSource> source;
            std::shared_ptr<const DrawIndication> draw;
            bool operator==(const IndicationParams&) const = default;
        };
        struct IndicationNode final : ui::ModifierNode, ui::DrawModifier {
            IndicationParams params;
            explicit IndicationNode(IndicationParams p) : params(std::move(p)) {}
            ~IndicationNode() override { Watch(nullptr); }
            ui::DrawModifier* AsDraw() override { return this; }
            void OnAttach() override { Watch(params.source); }
            void OnDetach() override { Watch(nullptr); }
            void OnParamsChanged() {
                if (m_Watched && m_Watched != params.source) Watch(params.source);
                InvalidateDraw();
            }
            void Draw(ui::ContentDrawScope& s) override {
                const auto& src = params.source;
                (*params.draw)(s, IndicationState{ src->IsPressed(), src->IsHovered(), src->IsFocused(), src->IsDragged(), m_Position });
            }
        private:
            void Watch(std::shared_ptr<MutableInteractionSource> source) {
                if (m_Watched) m_Watched->Unsubscribe(m_Token);
                m_Watched = std::move(source);
                if (m_Watched)
                    m_Token = m_Watched->Subscribe([this](const Interaction& i) {
                        if (i.kind != Interaction::Kind::Press || i.phase != Interaction::Phase::Start) return;
                        m_Position = i.position;
                        InvalidateDraw();
                    });
            }
            std::shared_ptr<MutableInteractionSource> m_Watched;
            std::uint64_t m_Token = 0;
            Offset m_Position;
        };
        class CallbackIndication final : public Indication {
        public:
            explicit CallbackIndication(DrawIndication draw) : m_Draw(std::make_shared<const DrawIndication>(std::move(draw))) {}
            Modifier Create(Modifier m, std::shared_ptr<MutableInteractionSource> source) const override {
                return source ? m.With<IndicationNode>(IndicationParams{ std::move(source), m_Draw }) : m;
            }
        private:
            std::shared_ptr<const DrawIndication> m_Draw;
        };
    }
    IndicationPtr IndicationOf(DrawIndication draw) { return draw ? std::make_shared<const CallbackIndication>(std::move(draw)) : nullptr; }
    Modifier Indicates(Modifier m, std::shared_ptr<MutableInteractionSource> source, IndicationPtr indication) {
        return IndicationMod(std::move(m), std::move(source), std::move(indication));
    }

    Turn& RememberTurn(rt::Key key) { return rt::Composition::Current()->RememberNew<Turn>({}, key); }
    ScrollAnimator& RememberScrollAnimator(rt::Key key) { return rt::Composition::Current()->RememberNew<ScrollAnimator>({}, key); }

    // --- Touch pads that are not the screen --------------------------------------------------------------

    Modifier DetectIndirectDrags(Modifier m, IndirectDragGestures gestures) {
        const Orientation orientation = gestures.orientation;
        auto box = Latest(std::move(gestures));
        auto make = [box] {
            auto d = std::make_shared<IndirectDragDetector>();
            d->callbacks.onStart = [box](Offset at) { Call(box, &IndirectDragGestures::onDragStart, at); };
            d->callbacks.onDelta = [box](Offset by) { Call(box, &IndirectDragGestures::onDrag, by); };
            d->callbacks.onStop = [box](Offset velocity) { Call(box, &IndirectDragGestures::onDragEnd, velocity); };
            d->callbacks.onCancel = [box] { Call(box, &IndirectDragGestures::onDragCancel); };
            return d;
        };
        auto* c = rt::Composition::Current();
        auto detector = c ? c->Remember<std::shared_ptr<IndirectDragDetector>>(make) : make();
        detector->orientation = orientation;
        return IndirectDrag(std::move(m), std::move(detector));
    }

    namespace {
        struct PadCallback { kiln::Function<bool(ui::IndirectPointerEventType, const std::vector<PointerSample>&)> run; };
        struct PadParams {
            std::shared_ptr<PadCallback> box;
            bool operator==(const PadParams&) const = default;
        };
        struct PadNode final : ui::ModifierNode, ui::IndirectPointerInputModifier {
            PadParams params;
            explicit PadNode(PadParams p) : params(std::move(p)) {}
            void OnParamsChanged() {}
            ui::IndirectPointerInputModifier* AsIndirectPointerInput() override { return this; }
            void OnIndirectPointerEvent(ui::IndirectPointerEvent& e, ui::PointerEventPass pass) override {
                if (pass != ui::PointerEventPass::Main) return;
                std::vector<PointerSample> samples;
                for (const auto& c : e.changes) {
                    PointerSample s;
                    s.id = c.id;
                    s.position = c.position;
                    s.previousPosition = c.previousPosition;
                    s.pressed = c.pressed;
                    s.previousPressed = c.previousPressed;
                    s.consumed = c.isConsumed;
                    s.pressure = c.pressure;
                    s.uptimeMillis = c.uptimeMillis;
                    s.previousUptimeMillis = c.previousUptimeMillis;
                    s.padAxis = e.primaryDirectionalMotionAxis;
                    for (const auto& h : c.historical) s.history.push_back({ h.uptimeMillis, h.position });
                    samples.push_back(s);
                }
                if (Call(params.box, &PadCallback::run, e.type, samples)) for (auto& c : e.changes) c.Consume();
            }
            void OnCancelIndirectPointerInput() override {}
        };
    }
    Modifier OnIndirectPointerEvents(Modifier m, kiln::Function<bool(ui::IndirectPointerEventType, const std::vector<PointerSample>&)> onEvent) {
        return m.With<PadNode>(PadParams{ Latest(PadCallback{ std::move(onEvent) }) });
    }

    // --- What is connected ------------------------------------------------------------------------------------

    AttachedDevices::AttachedDevices(ui::Owner* owner) : m_Owner(owner) { if (m_Owner) m_Owner->Devices().AcquireListener(); }
    AttachedDevices::~AttachedDevices() { if (m_Owner) m_Owner->Devices().ReleaseListener(); }
    const std::vector<ui::InputDeviceInfo>& AttachedDevices::All() const {
        static const auto* none = new std::vector<ui::InputDeviceInfo>;
        return m_Owner ? m_Owner->Devices().All() : *none;
    }
    AttachedDevices& RememberAttachedDevices(rt::Key key) {
        auto& c = *rt::Composition::Current();
        return c.RememberNew<AttachedDevices>({}, key, c.Read(ui::LocalOwner));
    }

}
