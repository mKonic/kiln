#include "kiln/foundation/AnimatedVisibility.h"
#include <kiln/Function.h>

#include "kiln/foundation/Compose.h"
#include "kiln/foundation/detail/EnterExitSpec.h"
#include "kiln/foundation/Draw.h"
#include "kiln/foundation/GraphicsLayer.h"
#include "kiln/foundation/detail/SharedMutableTransformState.h"
#include "kiln/ui/Locals.h"
#include "kiln/ui/VelocityTracker.h"

#include <algorithm>
#include <stdexcept>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>

namespace kiln::foundation {

    using namespace ui;

    namespace {
        // EnterTransition.plus: per kind, the right-hand transition's part wins.
        EnterExitTransitionConfig Combine(const EnterExitTransitionConfig& a, const EnterExitTransitionConfig& b) {
            EnterExitTransitionConfig r = b;
            if (!r.fade) r.fade = a.fade;
            if (!r.scale) r.scale = a.scale;
            if (!r.slide) r.slide = a.slide;
            if (!r.changeSize) r.changeSize = a.changeSize;
            if (!r.veil) r.veil = a.veil;
            r.hold = a.hold || b.hold;
            return r;
        }
        // Size and offset animations use a 1 px visibility threshold (EnterExitTransition.kt:1615,
        // :1822). They run here as a 0..1 progress whose spec is scaled to the distance in pixels.
        anim::SpecPtr SizeSpring() { return DefaultSpatialEnterExitSpring(); }
    }

    EnterTransition EnterTransition::operator+(const EnterTransition& o) const { return { Combine(config, o.config) }; }
    ExitTransition ExitTransition::operator+(const ExitTransition& o) const { return { Combine(config, o.config) }; }

    anim::SpecPtr DefaultEnterExitSpring() { return anim::Spring(1.0f, anim::spring::StiffnessMediumLow); }
    anim::SpecPtr DefaultScaleSpring() {
        static const anim::SpecPtr spec = anim::Spring(1.0f, anim::spring::StiffnessMediumLow, 0.002f);
        return spec;
    }
    anim::SpecPtr DefaultSpatialEnterExitSpring() {
        static const anim::SpecPtr spec = anim::Spring(1.0f, anim::spring::StiffnessMediumLow, 1);
        return spec;
    }

    EnterTransition FadeIn(anim::SpecPtr s, float a) { EnterTransition t; t.config.fade = { { a, std::move(s) } }; return t; }
    ExitTransition FadeOut(anim::SpecPtr s, float a) { ExitTransition t; t.config.fade = { { a, std::move(s) } }; return t; }
    EnterTransition ScaleIn(anim::SpecPtr s, float sc, float ox, float oy) { EnterTransition t; t.config.scale = ScaleConfig{ sc, ox, oy, std::move(s) }; return t; }
    ExitTransition ScaleOut(anim::SpecPtr s, float sc, float ox, float oy) { ExitTransition t; t.config.scale = ScaleConfig{ sc, ox, oy, std::move(s) }; return t; }
    EnterTransition SlideIn(kiln::Function<IntOffset(IntSize)> f, anim::SpecPtr s) { EnterTransition t; t.config.slide = SlideConfig{ std::move(f), s ? s : SizeSpring() }; return t; }
    ExitTransition SlideOut(kiln::Function<IntOffset(IntSize)> f, anim::SpecPtr s) { ExitTransition t; t.config.slide = SlideConfig{ std::move(f), s ? s : SizeSpring() }; return t; }
    EnterTransition SlideInVertically(kiln::Function<int(int)> f, anim::SpecPtr s) { return SlideIn([f](IntSize sz) { return IntOffset{ 0, f(sz.height) }; }, std::move(s)); }
    ExitTransition SlideOutVertically(kiln::Function<int(int)> f, anim::SpecPtr s) { return SlideOut([f](IntSize sz) { return IntOffset{ 0, f(sz.height) }; }, std::move(s)); }
    EnterTransition SlideInHorizontally(kiln::Function<int(int)> f, anim::SpecPtr s) { return SlideIn([f](IntSize sz) { return IntOffset{ f(sz.width), 0 }; }, std::move(s)); }
    ExitTransition SlideOutHorizontally(kiln::Function<int(int)> f, anim::SpecPtr s) { return SlideOut([f](IntSize sz) { return IntOffset{ f(sz.width), 0 }; }, std::move(s)); }
    EnterTransition ExpandIn(anim::SpecPtr s, Alignment a, bool clip, kiln::Function<IntSize(IntSize)> f) {
        EnterTransition t; t.config.changeSize = ChangeSizeConfig{ a, std::move(f), clip, s }; return t;
    }
    ExitTransition ShrinkOut(anim::SpecPtr s, Alignment a, bool clip, kiln::Function<IntSize(IntSize)> f) {
        ExitTransition t; t.config.changeSize = ChangeSizeConfig{ a, std::move(f), clip, s }; return t;
    }
    EnterTransition ExpandVertically(anim::SpecPtr s, AlignmentV a, bool clip, kiln::Function<int(int)> f) {
        return ExpandIn(std::move(s), Alignment{ 0, a.bias }, clip, [f](IntSize sz) { return IntSize{ sz.width, f(sz.height) }; });
    }
    ExitTransition ShrinkVertically(anim::SpecPtr s, AlignmentV a, bool clip, kiln::Function<int(int)> f) {
        return ShrinkOut(std::move(s), Alignment{ 0, a.bias }, clip, [f](IntSize sz) { return IntSize{ sz.width, f(sz.height) }; });
    }
    EnterTransition ExpandHorizontally(anim::SpecPtr s, AlignmentH a, bool clip, kiln::Function<int(int)> f) {
        return ExpandIn(std::move(s), Alignment{ a.bias, 0 }, clip, [f](IntSize sz) { return IntSize{ f(sz.width), sz.height }; });
    }
    ExitTransition ShrinkHorizontally(anim::SpecPtr s, AlignmentH a, bool clip, kiln::Function<int(int)> f) {
        return ShrinkOut(std::move(s), Alignment{ a.bias, 0 }, clip, [f](IntSize sz) { return IntSize{ f(sz.width), sz.height }; });
    }

    EnterTransition UnveilIn(anim::SpecPtr spec, Color initialColor, bool matchParentSize) {
        EnterTransition t;
        t.config.veil = VeilConfig{ initialColor, initialColor.WithAlpha(0), std::move(spec), matchParentSize };
        return t;
    }
    ExitTransition VeilOut(anim::SpecPtr spec, Color targetColor, bool matchParentSize) {
        ExitTransition t;
        t.config.veil = VeilConfig{ targetColor.WithAlpha(0), targetColor, std::move(spec), matchParentSize };
        return t;
    }

    void TransformScope::Reset() {
        m_Alpha = 1;
        m_AlphaMutated.Set(false);
        m_Scale.Set(1);
        m_ScaleMutated.Set(false);
        m_Offset = {};
        m_OffsetMutated = false;
        m_Origin.Set(TransformOrigin::Center());
        m_OriginMutated.Set(false);
        m_Veil.Set(Color::Transparent());
        m_VeilMutated.Set(false);
    }

    std::shared_ptr<MutableContentTransform> MakeMutableContentTransform(bool initialVeilMatchParentSize, bool targetVeilMatchParentSize,
                                                                         kiln::Function<ui::Offset()> initialOffsetVelocityProvider,
                                                                         kiln::Function<ui::Offset()> targetOffsetVelocityProvider,
                                                                         kiln::Function<void(MutableContentTransform&)> block) {
        auto t = std::make_shared<MutableContentTransform>();
        t->initialTransform->veilMatchParentSize = initialVeilMatchParentSize;
        t->initialTransform->offsetVelocityProvider = std::move(initialOffsetVelocityProvider);
        t->targetTransform->veilMatchParentSize = targetVeilMatchParentSize;
        t->targetTransform->offsetVelocityProvider = std::move(targetOffsetVelocityProvider);
        if (block) block(*t);
        return t;
    }

    namespace {
        using detail::MutationPhase;
        using detail::SharedMutableTransformState;
        using detail::OklabVec;
        using detail::FromVec;
        using detail::NowMillis;

        // EnterExitTransitionTracker: keeps the shared state in step with the transition.
        struct EnterExitTracker {
            std::shared_ptr<SharedMutableTransformState> state = std::make_shared<SharedMutableTransformState>();
            bool wasMutating = false;
            std::optional<EnterExitState> lastTarget;
            bool startCatchUp = false;
            bool hasBeenVisible = false;
            // The EnterExitTransition child's own states (createChildTransition): the current
            // one set at creation, then the previous target on a change, the target once settled.
            std::optional<EnterExitState> childCurrent, childTarget, childPending;
            // The enter / exit in use: kept from before a target change so an interrupted
            // animation still knows its ends (trackActiveEnter / trackActiveExit).
            std::optional<EnterTransition> activeEnter;
            std::optional<ExitTransition> activeExit;
            // What the layout animates (EnterExitTransitionModifierNode): the ends of each part by
            // state, at the content's full size as last measured, and the specs of the segment.
            EnterExitState hidden = EnterExitState::PreEnter;   // what not visible is now
            IntSize full;
            anim::SpecPtr slideSpec, sizeSpec;
            // The alignment of the segment, and the one the running animation began with: an
            // interruption by a part aligned elsewhere moves over by an offset of its own.
            std::optional<Alignment> alignment, currentAlignment;

            anim::Vec SizeAt(bool visible) const {
                const auto& part = hidden == EnterExitState::PreEnter ? activeEnter->config.changeSize : activeExit->config.changeSize;
                const IntSize s = visible || !part || !part->size ? full : part->size(full);
                return { float(s.width), float(s.height), 0, 0 };
            }
            anim::Vec SlideAt(bool visible) const {
                const auto& part = hidden == EnterExitState::PreEnter ? activeEnter->config.slide : activeExit->config.slide;
                const IntOffset o = visible || !part || !part->offset ? IntOffset{} : part->offset(full);
                return { float(o.x), float(o.y), 0, 0 };
            }
            anim::Vec OffsetAt(bool visible) const {
                if (visible || hidden == EnterExitState::PreEnter || !currentAlignment || !alignment || *currentAlignment == *alignment) return {};
                const auto& part = activeExit->config.changeSize;
                if (!part || !part->size) return {};
                const IntSize end = part->size(full);
                const IntOffset to = alignment->Align(full, end, ui::LayoutDirection::Ltr), from = currentAlignment->Align(full, end, ui::LayoutDirection::Ltr);
                return { float(to.x - from.x), float(to.y - from.y), 0, 0 };
            }

            void TrackActive(const EnterTransition& enter, const ExitTransition& exit, EnterExitState current, EnterExitState target, bool isSeeking) {
                if (!activeEnter) activeEnter = enter;
                if (!activeExit) activeExit = exit;
                const bool settledVisible = current == target && current == EnterExitState::Visible;
                if (settledVisible) {
                    // Seeking has its own timing and no interruptions to handle.
                    activeEnter = isSeeking ? enter : EnterTransition{};
                    activeExit = isSeeking ? exit : ExitTransition{};
                    return;
                }
                if (target != EnterExitState::PostExit) {
                    // Properties the deferred phase set stay tracked even when the enter has
                    // none, so an interruption does not snap them.
                    activeEnter = *activeEnter + (state->HandoffEnter() + enter);
                }
                if (target != EnterExitState::Visible) {
                    // Exiting again after coming back: the previous exit's parts first animate
                    // to rest, unless hand-set values are being applied on top of them.
                    ExitTransition neutral = *activeExit;
                    if (!state->IsMutating()) {
                        auto& np = neutral.config;
                        if (np.fade) np.fade->alpha = 1;
                        if (np.scale) np.scale->scale = 1;
                        if (np.slide) np.slide->offset = [](IntSize) { return IntOffset{}; };
                        if (np.changeSize) np.changeSize->size = [](IntSize full) { return full; };
                        if (np.veil) np.veil->targetColor = np.veil->initialColor;
                    }
                    activeExit = neutral + state->HandoffExit() + exit;
                }
            }

            void Update(std::shared_ptr<MutableTransform> data, std::optional<EnterExitState> pending, EnterExitState current, EnterExitState target) {
                state->SetMutableData(std::move(data));
                const bool isMutating = pending.has_value() && state->mutableData != nullptr;
                const bool isSettled = current == target;
                state->UpdateMutationState(isMutating, isSettled);
                const bool cleanup = lastTarget && ((isSettled && !isMutating) || (*lastTarget != target && !isMutating && !wasMutating));
                if (cleanup) state->Clear();
                if (!isMutating) startCatchUp = false;
                else if (!wasMutating) startCatchUp = !isSettled;
                lastTarget = target;
                wasMutating = isMutating;
            }
        };
    }

    namespace {
        // The enter/exit layout: content measured at full size, reported at the animated size
        // (aligned by the expand alignment), shifted by the slide.
        using PartAnimation = DeferredAnimation<bool>;
        struct EnterExitParams {
            std::shared_ptr<EnterExitTracker> tracker;
            PartAnimation *size = nullptr, *offset = nullptr, *slide = nullptr;   // null: not animated
            std::optional<anim::Vec> slideFrom, slideVelocity;   // a hand-set slide it goes on from
            bool settled = false;
            kiln::Function<IntOffset(IntOffset slide, IntSize measured)> combinedSlide;
            bool operator==(const EnterExitParams&) const { return false; }   // new lambdas each frame
        };
        struct EnterExitNode final : ModifierNode, LayoutModifier {
            EnterExitParams params;
            // In a lookahead scope, the size the lookahead pass measured: the full size the
            // main pass animates toward.
            std::optional<IntSize> lookaheadSize;
            explicit EnterExitNode(EnterExitParams p) : params(std::move(p)) {}
            void OnParamsChanged() { InvalidateMeasure(); }
            void OnAttach() override { lookaheadSize.reset(); }
            LayoutModifier* AsLayout() override { return this; }
            MeasureResult Measure(MeasureScope& s, Measurable& m, const Constraints& c) override {
                Placeable& p = m.Measure(c);
                const IntSize measured{ p.Width(), p.Height() };
                EnterExitTracker* t = params.tracker.get();
                if (params.settled) t->currentAlignment.reset();
                else if (!t->currentAlignment) t->currentAlignment = t->alignment.value_or(Alignment::TopStart());
                if (s.IsLookingAhead()) {
                    lookaheadSize = measured;
                    return s.Layout(measured.width, measured.height, [&p](PlacementScope& place) { place.Place(p, 0, 0); });
                }
                const IntSize full = t->full = lookaheadSize.value_or(measured);
                using Seg = Transition<bool>::Segment;
                IntSize size = measured;
                if (params.size) {
                    const anim::Vec& v = params.size->Animate([t](const Seg&) { return t->sizeSpec; }, [t](const bool& visible) { return t->SizeAt(visible); });
                    size = { int(v[0]), int(v[1]) };
                }
                size = c.Constrain(size);
                if (params.offset) params.offset->Set([](const Seg&) { return DefaultSpatialEnterExitSpring(); }, [t](const bool& visible) { return t->OffsetAt(visible); });
                if (params.slide)
                    params.slide->Set([t](const Seg&) { return t->slideSpec; }, [t](const bool& visible) { return t->SlideAt(visible); },
                                      params.slideFrom, params.slideVelocity);
                return s.Layout(size.width, size.height, [&p, size, full, measured, t, this](PlacementScope& place) {
                    const auto offsetOf = [](PartAnimation* a) {
                        const anim::Vec* v = a ? a->Value() : nullptr;
                        return v ? IntOffset{ int((*v)[0]), int((*v)[1]) } : IntOffset{};
                    };
                    IntOffset at = params.combinedSlide(offsetOf(params.slide), measured);
                    if (t->currentAlignment) {
                        const IntOffset aligned = t->currentAlignment->Align(full, size, ui::LayoutDirection::Ltr);
                        at = { at.x + aligned.x, at.y + aligned.y };
                    }
                    const IntOffset delta = offsetOf(params.offset);
                    place.Place(p, at.x + delta.x, at.y + delta.y);
                });
            }
        };
        Modifier EnterExitLayout(Modifier m, EnterExitParams p) { return m.With<EnterExitNode>(std::move(p)); }

        // AnimatedVisibilityImpl's layout: in lookahead, content on its way out takes no space
        // (where the layout ends up), while the main pass animates it away.
        struct LookaheadHideParams {
            const Transition<bool>* transition;
            bool operator==(const LookaheadHideParams&) const = default;
        };
        struct LookaheadHideNode final : ModifierNode, LayoutModifier {
            LookaheadHideParams params;
            explicit LookaheadHideNode(LookaheadHideParams p) : params(p) {}
            void OnParamsChanged() { InvalidateMeasure(); }
            LayoutModifier* AsLayout() override { return this; }
            MeasureResult Measure(MeasureScope& s, Measurable& m, const Constraints& c) override {
                Placeable& p = m.Measure(c);
                const bool hidden = s.IsLookingAhead() && !params.transition->TargetState();
                return s.Layout(hidden ? 0 : p.Width(), hidden ? 0 : p.Height(), [&p](PlacementScope& place) { place.Place(p, 0, 0); });
            }
        };

    }

    Modifier detail::LookaheadHide(const Modifier& m, const Transition<bool>& t) {
        return Modifier(m).With<LookaheadHideNode>(LookaheadHideParams{ &t });
    }

    void AnimatedVisibility(bool visible, const Modifier& modifier, kiln::Function<void()> content,
                            EnterTransition enter, ExitTransition exit, rt::Key key) {
        auto& t = UpdateTransition(visible, key);
        AnimatedEnterExit(t, detail::LookaheadHide(modifier, t), std::move(content), enter, exit, key);
    }

    void AnimatedVisibility(MutableTransitionState<bool>& state, const Modifier& modifier, kiln::Function<void()> content,
                            EnterTransition enter, ExitTransition exit, rt::Key key) {
        auto& t = UpdateTransition(state, key);
        AnimatedEnterExit(t, detail::LookaheadHide(modifier, t), std::move(content), enter, exit, key);
    }
    namespace {
        // CapturedAnimatedEnterExitMeasurePolicy: while the content is there, the children's
        // size (kept per pass); while exiting, that size with nothing in it.
        struct Captured {
            bool exiting = false;
            IntSize lookaheadSize, approachSize;
            IntSize& For(const ui::MeasureScope& s) { return s.IsLookingAhead() ? lookaheadSize : approachSize; }
        };
        struct CapturedPolicy final : ui::MeasurePolicy {
            std::shared_ptr<Captured> state;
            explicit CapturedPolicy(std::shared_ptr<Captured> s) : state(std::move(s)) {}
            ui::MeasureResult Measure(ui::MeasureScope& s, std::span<ui::Measurable* const> children, const ui::Constraints& c) override {
                if (state->exiting) {
                    const IntSize size = state->For(s);
                    return s.Layout(size.width, size.height);
                }
                std::vector<ui::Placeable*> placeables;
                int w = 0, h = 0;
                for (ui::Measurable* m : children) {
                    ui::Placeable& p = m->Measure(c);
                    w = std::max(w, p.Width());
                    h = std::max(h, p.Height());
                    placeables.push_back(&p);
                }
                state->For(s) = { w, h };
                return s.Layout(w, h, [placeables](ui::PlacementScope& place) { for (ui::Placeable* p : placeables) place.Place(*p, 0, 0); });
            }
            int Intrinsic(ui::MeasureScope& s, std::span<ui::Measurable* const> children, int cross, bool width, bool max) {
                if (state->exiting) { const IntSize size = state->For(s); return width ? size.width : size.height; }
                int r = 0;
                for (ui::Measurable* m : children)
                    r = std::max(r, width ? (max ? m->MaxIntrinsicWidth(cross) : m->MinIntrinsicWidth(cross))
                                          : (max ? m->MaxIntrinsicHeight(cross) : m->MinIntrinsicHeight(cross)));
                return r;
            }
            int MinIntrinsicWidth(ui::MeasureScope& s, std::span<ui::Measurable* const> c, int h) override { return Intrinsic(s, c, h, true, false); }
            int MaxIntrinsicWidth(ui::MeasureScope& s, std::span<ui::Measurable* const> c, int h) override { return Intrinsic(s, c, h, true, true); }
            int MinIntrinsicHeight(ui::MeasureScope& s, std::span<ui::Measurable* const> c, int w) override { return Intrinsic(s, c, w, false, false); }
            int MaxIntrinsicHeight(ui::MeasureScope& s, std::span<ui::Measurable* const> c, int w) override { return Intrinsic(s, c, w, false, true); }
        };

        void CapturedAnimatedVisibilityImpl(Transition<bool>& t, const Modifier& modifier, kiln::Function<void()> content,
                                            const EnterTransition& enter, const ExitTransition& exit, rt::Key key) {
            auto& c = rt::Composition::Here();
            c.Section([&] {
                auto& state = c.Remember<std::shared_ptr<Captured>>([] { return std::make_shared<Captured>(); });
                auto& policy = c.Remember<std::shared_ptr<CapturedPolicy>>([&] { return std::make_shared<CapturedPolicy>(state); });
                const bool exiting = !t.TargetState();
                state->exiting = exiting;
                auto pol = policy;
                AnimatedEnterExit(t, detail::LookaheadHide(modifier, t), [pol, exiting, content] {
                    auto frame = rt::Composition::Here().Remember<std::shared_ptr<ui::DisplayList>>([] { return std::make_shared<ui::DisplayList>(); });
                    Modifier draw = DrawWithContent(Modifier{}, [frame, exiting](ContentDrawScope& s) {
                        // A normal recording looks up the children at replay time. Resolve them
                        // on each visible frame (including child-only invalidations), then keep
                        // the last frame when the children leave composition.
                        if (exiting) {
                            s.Record([frame](DrawScope& d) { d.Replay(*frame); });
                            return;
                        }
                        auto live = std::make_shared<ui::DisplayList>();
                        s.BeginRecording(*live);
                        s.DrawContent();
                        s.EndRecording();
                        s.Record([frame, live](DrawScope& d) {
                            d.CaptureFrame(*live, *frame);
                            d.Replay(*frame);
                        });
                    });
                    Layout(draw, pol, exiting ? kiln::Function<void()>([] {}) : content);
                }, enter, exit, key);
            }, key);
        }
    }

    void CapturedAnimatedVisibility(bool visible, const Modifier& modifier, kiln::Function<void()> content, EnterTransition enter, ExitTransition exit, rt::Key key) {
        auto& t = UpdateTransition(visible, key);
        CapturedAnimatedVisibilityImpl(t, modifier, std::move(content), enter, exit, key);
    }

    void CapturedAnimatedVisibility(MutableTransitionState<bool>& state, const Modifier& modifier, kiln::Function<void()> content,
                                    EnterTransition enter, ExitTransition exit, rt::Key key) {
        auto& t = UpdateTransition(state, key);
        CapturedAnimatedVisibilityImpl(t, modifier, std::move(content), enter, exit, key);
    }

    void AnimatedVisibilityInRow(bool visible, const Modifier& m, kiln::Function<void()> content, EnterTransition enter, ExitTransition exit, rt::Key key) {
        AnimatedVisibility(visible, m, std::move(content), std::move(enter), std::move(exit), key);
    }
    void AnimatedVisibilityInRow(MutableTransitionState<bool>& s, const Modifier& m, kiln::Function<void()> content, EnterTransition enter, ExitTransition exit, rt::Key key) {
        AnimatedVisibility(s, m, std::move(content), std::move(enter), std::move(exit), key);
    }
    void AnimatedVisibilityInColumn(bool visible, const Modifier& m, kiln::Function<void()> content, EnterTransition enter, ExitTransition exit, rt::Key key) {
        AnimatedVisibility(visible, m, std::move(content), std::move(enter), std::move(exit), key);
    }
    void AnimatedVisibilityInColumn(MutableTransitionState<bool>& s, const Modifier& m, kiln::Function<void()> content, EnterTransition enter, ExitTransition exit, rt::Key key) {
        AnimatedVisibility(s, m, std::move(content), std::move(enter), std::move(exit), key);
    }

    namespace {
        // Provides the transform state (ModifierLocalSharedMutableTransformState) and records
        // where the container is.
        struct TransformStateParams {
            std::shared_ptr<SharedMutableTransformState> state;
            bool operator==(const TransformStateParams&) const = default;
        };
        struct TransformStateNode final : ui::ModifierNode, ui::LayoutAwareModifier {
            TransformStateParams params;
            explicit TransformStateNode(TransformStateParams p) : params(std::move(p)) {}
            ui::LayoutAwareModifier* AsLayoutAware() override { return this; }
            void OnAttach() override { Provide(detail::LocalSharedMutableTransformState, std::shared_ptr<detail::SharedTransformView>(params.state)); }
            void OnDetach() override { params.state->parentLayoutCoordinates.reset(); }
            void OnParamsChanged() { if (IsAttached()) OnAttach(); }
            void OnPlaced(const ui::LayoutCoordinates& c) override { params.state->parentLayoutCoordinates = c; }
        };
    }

    static void EnterExitContent(Transition<bool>& t, const Modifier& modifier, kiln::Function<void()> content,
                                 const EnterTransition& enterArg, const ExitTransition& exitArg, rt::Key key,
                                 std::shared_ptr<MutableTransform> mutableTransform, bool forceVisible, const Modifier& inner) {
        auto& c = rt::Composition::Here();
        auto& tracker = c.Remember<std::shared_ptr<EnterExitTracker>>([] { return std::make_shared<EnterExitTracker>(); }, {}, key);
        // targetEnterExit: where each of the transition's states puts this content.
        const std::optional<bool> pending = t.PendingTargetState();
        const bool pendingVisible = pending && *pending;
        if (t.CurrentState() || pendingVisible) tracker->hasBeenVisible = true;
        const bool seeking = t.IsSeeking();
        const bool currentVisible = t.CurrentState();
        const auto stateOf = [&](bool visible) {
            if (visible) return EnterExitState::Visible;
            // targetEnterExit while seeking: exiting from a visible current state.
            if (seeking) return currentVisible ? EnterExitState::PostExit : EnterExitState::PreEnter;
            if (pendingVisible) return EnterExitState::PreEnter;
            return tracker->hasBeenVisible ? EnterExitState::PostExit : EnterExitState::PreEnter;
        };
        const EnterExitState target = stateOf(t.TargetState());
        if (seeking || !tracker->childCurrent) {
            tracker->childCurrent = stateOf(t.CurrentState());
        } else if (tracker->childTarget && *tracker->childTarget != target) {
            tracker->childCurrent = *tracker->childTarget;
        }
        tracker->childTarget = target;
        if (t.CurrentState() == t.TargetState() && !pending) tracker->childCurrent = target;   // settled
        if (!seeking) {
            // updatePendingTarget: a pending state cleared on a settled child becomes its current
            // one, so the hand-set values of the deferred phase animate back to the target.
            const std::optional<EnterExitState> pendingNow = pending ? std::optional(stateOf(*pending)) : std::nullopt;
            if (tracker->childPending && !pendingNow && *tracker->childCurrent == target) tracker->childCurrent = *tracker->childPending;
            tracker->childPending = pendingNow;
        }
        const EnterExitState current = *tracker->childCurrent;
        const std::optional<EnterExitState> pendingState = pending ? std::optional(stateOf(*pending)) : std::nullopt;
        tracker->Update(mutableTransform, pendingState, current, target);
        auto state = tracker->state;
        if (tracker->startCatchUp) c.LaunchedEffect({}, [state] { return SharedMutableTransformState::StartCatchUp(state); }, key);

        // Gone unless visible somewhere, held, or pending to show. Its animations and what is
        // tracked leave with the content, so the next enter starts from its own PreEnter values.
        // KeepUntilTransitionsFinished (hold): an exited content stays until the whole
        // transition it is part of ends.
        const bool held = exitArg.config.hold && t.IsRunning();
        if (!(forceVisible || t.CurrentState() || t.TargetState() || pendingVisible || held || seeking)) {
            tracker->hasBeenVisible = false;
            tracker->childCurrent.reset();
            tracker->childTarget.reset();
            tracker->childPending.reset();
            tracker->activeEnter.reset();
            tracker->activeExit.reset();
            tracker->currentAlignment.reset();
            return;
        }

        tracker->TrackActive(enterArg, exitArg, current, target, t.IsSeeking());
        const EnterTransition& enter = *tracker->activeEnter;
        const ExitTransition& exit = *tracker->activeExit;
        const auto specFor = [&](auto part, anim::SpecPtr fallback) -> anim::SpecPtr {
            return detail::EnterExitSpec(current, target, enter, exit, part, std::move(fallback));
        };
        // Values by enter/exit state: rest when visible, the enter's before entering, the exit's
        // after exiting.
        const auto byState = [&](bool s, auto visibleValue, auto preEnter, auto postExit) {
            const EnterExitState e = stateOf(s);
            return e == EnterExitState::Visible ? visibleValue : e == EnterExitState::PreEnter ? preEnter : postExit;
        };
        using Seg = Transition<bool>::Segment;
        // AnimatedVisibilityScope: the content sees the enter/exit state as a child transition.
        // The enter/exit animations below run on t's clock but are listed as this child's.
        auto& scopeTransition = CreateChildTransition<EnterExitState, bool>(t, stateOf, rt::Key("enterExitScope"), "EnterExitTransition");
        scopeTransition.followsParent = true;
        detail::ScopedAnimationOwner listedUnderScope(&scopeTransition);
        // shouldAnimateAlpha / Scale / Veil: each animation is composed only while a side has
        // its part or a hand-set value still needs it, so one that appears later starts from
        // its own rest value.
        const bool animateAlpha = enter.config.fade || exit.config.fade || (state->HasBlock() && state->transformScope.AlphaMutated()) || state->lastAlpha != 1;
        const bool animateScale = enter.config.scale || exit.config.scale || (state->HasBlock() && state->transformScope.ScaleMutated()) || state->lastScale != 1;
        const bool animateVeil = enter.config.veil || exit.config.veil || (state->HasBlock() && state->transformScope.VeilMutated()) ||
                                 state->lastVeil != Color::Transparent();
        const float alpha = !animateAlpha ? 1.0f : AnimateFloat<bool>(t, [&](bool s) {
            return byState(s, 1.0f, enter.config.fade ? enter.config.fade->alpha : 1.0f, exit.config.fade ? exit.config.fade->alpha : 1.0f);
        }, [&](const Seg&) {
            return specFor(&EnterExitTransitionConfig::fade, DefaultEnterExitSpring());
        }, rt::Key("alpha"), state->AlphaHandoffValue() ? std::optional(anim::Vec{ *state->AlphaHandoffValue(), 0, 0, 0 }) : std::nullopt,
           std::nullopt, "Built-in alpha");
        const float scale = !animateScale ? 1.0f : AnimateFloat<bool>(t, [&](bool s) {
            return byState(s, 1.0f, enter.config.scale ? enter.config.scale->scale : 1.0f, exit.config.scale ? exit.config.scale->scale : 1.0f);
        }, [&](const Seg&) { return specFor(&EnterExitTransitionConfig::scale, DefaultScaleSpring()); }, rt::Key("scale"),
            state->ScaleHandoffValue() ? std::optional(anim::Vec{ *state->ScaleHandoffValue(), 0, 0, 0 }) : std::nullopt,
            state->scaleHandoffVelocity ? std::optional(anim::Vec{ *state->scaleHandoffVelocity, 0, 0, 0 }) : std::nullopt, "Built-in scale");
        // The scale's pivot: if only one side scales, both use its origin.
        const auto originOf = [](const std::optional<ScaleConfig>& sc) {
            return sc ? std::optional(TransformOrigin{ sc->originX, sc->originY }) : std::nullopt;
        };
        const std::optional<TransformOrigin> enterOrigin = originOf(enter.config.scale), exitOrigin = originOf(exit.config.scale);
        const TransformOrigin whenVisible = current == EnterExitState::PreEnter ? enterOrigin.value_or(exitOrigin.value_or(TransformOrigin::Center()))
                                                                               : exitOrigin.value_or(enterOrigin.value_or(TransformOrigin::Center()));
        const anim::Vec originV = !animateScale ? anim::Vec{ 0.5f, 0.5f, 0, 0 } : detail::AnimateChild<bool>(t, 2, [&](const bool& s) {
            const TransformOrigin o = byState(s, whenVisible, enterOrigin.value_or(exitOrigin.value_or(TransformOrigin::Center())),
                                              exitOrigin.value_or(TransformOrigin::Center()));
            return anim::Vec{ o.pivotFractionX, o.pivotFractionY, 0, 0 };
        }, [](const Seg&) { return anim::Spring(); }, rt::Key("origin"),
            state->TransformOriginHandoffValue()
                ? std::optional(anim::Vec{ state->TransformOriginHandoffValue()->pivotFractionX, state->TransformOriginHandoffValue()->pivotFractionY, 0, 0 })
                : std::nullopt, std::nullopt, "TransformOriginInterruptionHandling");
        const TransformOrigin origin{ originV[0], originV[1] };
        const kiln::Function<std::any(const anim::Vec&)> veilBox = detail::BoxColor();
        const anim::Vec veilV = !animateVeil ? OklabVec(Color::Transparent()) : detail::AnimateChild<bool>(t, 4, [&](const bool& s) {
            const Color visible = enter.config.veil ? enter.config.veil->targetColor : exit.config.veil ? exit.config.veil->initialColor : Color::Transparent();
            return OklabVec(byState(s, visible, enter.config.veil ? enter.config.veil->initialColor : Color::Transparent(),
                                    exit.config.veil ? exit.config.veil->targetColor : Color::Transparent()));
        }, [&](const Seg&) { return specFor(&EnterExitTransitionConfig::veil, DefaultEnterExitSpring()); }, rt::Key("veil"),
            state->VeilHandoffValue() ? std::optional(OklabVec(*state->VeilHandoffValue())) : std::nullopt, std::nullopt, "Built-in veil", &veilBox);
        const Color veil = FromVec(veilV);
        // shouldAnimateSlide / shouldAnimateSizeChange: composed only while a side has the part (or
        // a hand-set slide is on its way back), so one that appears later starts from rest. Layout
        // gives them their ends, which come from the full size.
        const std::optional<IntOffset> slideHandoff = state->SlideHandoffValue();
        const bool animateSlide = enter.config.slide || exit.config.slide || slideHandoff ||
                                  (state->HasBlock() && state->transformScope.OffsetMutated()) || !(state->lastSlide == IntOffset{});
        const bool animateSize = enter.config.changeSize || exit.config.changeSize;
        tracker->hidden = stateOf(false);
        tracker->slideSpec = specFor(&EnterExitTransitionConfig::slide, DefaultSpatialEnterExitSpring());
        tracker->sizeSpec = specFor(&EnterExitTransitionConfig::changeSize, SizeSpring());
        {
            const auto &in = enter.config.changeSize, &out = exit.config.changeSize;
            const bool entering = current == EnterExitState::PreEnter && target == EnterExitState::Visible;
            const auto& first = entering ? in : out;
            const auto& second = entering ? out : in;
            tracker->alignment = first ? std::optional(first->alignment) : second ? std::optional(second->alignment) : std::nullopt;
        }
        const auto deferred = [&](bool wanted, std::string_view name, const auto& converter) -> PartAnimation* {
            if (!wanted) return nullptr;
            auto& a = CreateDeferredAnimation(t, 2, rt::Key(name));
            a.label = name;
            a.owner = &scopeTransition;
            if (!a.roundTrip) a.roundTrip = [converter](const anim::Vec& v) { return converter.toVector(converter.fromVector(v)); };
            return &a;
        };
        PartAnimation* slideAnimation = deferred(animateSlide, "Built-in slide", converters::IntOffset());
        PartAnimation* sizeAnimation = deferred(animateSize, "Built-in shrink/expand", converters::IntSize());
        PartAnimation* offsetAnimation = deferred(animateSize, "Built-in InterruptionHandlingOffset", converters::IntOffset());

        listedUnderScope.Release();
        EnterExitParams p;
        p.tracker = tracker;
        p.size = sizeAnimation;
        p.offset = offsetAnimation;
        p.slide = slideAnimation;
        p.settled = current == target;
        if (slideHandoff) p.slideFrom = anim::Vec{ float(slideHandoff->x), float(slideHandoff->y), 0, 0 };
        if (state->slideHandoffVelocity) p.slideVelocity = anim::Vec{ state->slideHandoffVelocity->x, state->slideHandoffVelocity->y, 0, 0 };
        // combinedSlide runs the hand-set block in layout, then the layer reads its values.
        // Evaluate the gesture in placement, not measure. Refresh the container layer
        // before placing any in-place shared elements that query its transform.
        auto layerRefresh = c.Remember<std::shared_ptr<LayerBlockRefresh>>([] { return std::make_shared<LayerBlockRefresh>(); }, {}, key);
        p.combinedSlide = [state, layerRefresh](IntOffset slide, IntSize measured) {
            if (state->IsMutating()) {
                state->EvaluateTransformBlock(measured);
                (*layerRefresh)();
            }
            return state->CombinedSlide(slide);
        };

        const bool clip = animateSize && !(enter.config.changeSize && !enter.config.changeSize->clip) && !(exit.config.changeSize && !exit.config.changeSize->clip);
        const auto& veilPart = enter.config.veil ? enter.config.veil : exit.config.veil;
        const bool veilMatchParent = veilPart ? veilPart->matchParentSize : (state->mutableData && state->mutableData->veilMatchParentSize);
        const auto drawVeil = [state, veil](ui::ContentDrawScope& d) {
            d.DrawContent();
            const Color v = state->CombinedVeil(veil);
            if (v.Alpha() != 0) d.DrawRect(v, {}, d.GetSize());
        };
        // [veil (matching the parent)] clip, the layout with the slide, then the layer (alpha,
        // scale and pivot follow the slid content) and [the veil under the transforms].
        Modifier m = modifier;
        if (veilMatchParent) m = DrawWithContent(std::move(m), drawVeil);
        if (clip) m = ClipToBounds(std::move(m));
        // A deferred phase shares its transform state with shared content inside; its
        // coordinates (the pivot's frame) are the enter/exit node's own, outside the slide.
        // (provideTransformState = transition is DeferredTransition, the one AnimatedVisibility /
        // AnimatedContent was called on, whose child `t` is: also after a hand-off has dropped
        // the transform, so shared content reads the hand-off values. An animateEnterExit
        // further in provides none, leaving its container's.)
        const TransitionBase* calledOn = t.ParentTransition();
        if (mutableTransform || (calledOn && calledOn->IsDeferredRoot())) m = m.With<TransformStateNode>(TransformStateParams{ state });
        m = EnterExitLayout(std::move(m), std::move(p));
        m = GraphicsLayer(std::move(m), [state, alpha, scale, origin](GraphicsLayerParams& l) {
            l.alpha = state->CombinedAlpha(alpha);
            l.scaleX = l.scaleY = state->CombinedScale(scale);
            const TransformOrigin o = state->CombinedTransformOrigin(origin);
            l.originX = o.pivotFractionX;
            l.originY = o.pivotFractionY;
        }, layerRefresh);
        if (!veilMatchParent) m = DrawWithContent(std::move(m), drawVeil);
        m = m.Then(inner);
        auto& scope = c.Remember<std::shared_ptr<AnimatedVisibilityScope>>([] { return std::make_shared<AnimatedVisibilityScope>(); }, {}, key);
        scope->transition = &scopeTransition;
        // AnimatedEnterExitMeasurePolicy measures the content with the incoming constraints,
        // minimums included (a fixed-height parent stretches the content rather than top-aligning it).
        Box(m, Alignment::TopStart(), true, [scope, content = std::move(content)] {
            rt::Composition::Here().Provide(LocalAnimatedVisibilityScope, scope.get(), content);
        }, key);
    }

    // A group of its own that stays while the content is gone: of two from the same place in the code, the one
    // that comes back would otherwise take the other's content.
    void AnimatedEnterExit(Transition<bool>& t, const Modifier& modifier, kiln::Function<void()> content,
                           const EnterTransition& enterArg, const ExitTransition& exitArg, rt::Key key,
                           std::shared_ptr<MutableTransform> mutableTransform, bool forceVisible, const Modifier& inner) {
        rt::Composition::Here().Section([&] {
            EnterExitContent(t, modifier, std::move(content), enterArg, exitArg, key, std::move(mutableTransform), forceVisible, inner);
        }, key);
    }

    void AnimateEnterExit(const Modifier& modifier, kiln::Function<void()> content, EnterTransition enter, ExitTransition exit, rt::Key key) {
        auto& c = rt::Composition::Here();
        AnimatedVisibilityScope* scope = c.Read(LocalAnimatedVisibilityScope);
        if (!scope || !scope->transition) throw std::logic_error("AnimateEnterExit needs an AnimatedVisibility (or AnimatedContent) around it");
        // Visible while the scope's content is; the parent removes it after its own exit.
        auto& visible = CreateChildTransition<bool, EnterExitState>(*scope->transition, [](const EnterExitState& s) { return s == EnterExitState::Visible; }, key);
        AnimatedEnterExit(visible, modifier, std::move(content), enter, exit, key, nullptr, /*forceVisible=*/true);
    }

    void Crossfade(rt::Key target, const Modifier& modifier, kiln::Function<void(rt::Key)> content, anim::SpecPtr spec, rt::Key key) {
        Crossfade(UpdateTransition<std::uint64_t>(target.value, key), modifier, std::move(content), std::move(spec), {}, key);
    }

    void Crossfade(Transition<std::uint64_t>& t, const Modifier& modifier, kiln::Function<void(rt::Key)> content, anim::SpecPtr spec,
                   kiln::Function<std::uint64_t(std::uint64_t)> contentKey, rt::Key key) {
        auto& c = rt::Composition::Here();
        struct Contents {
            std::vector<std::uint64_t> visible;   // currentlyVisible
            std::vector<std::uint64_t> mapped;    // the states contentMap has
        };
        const std::uint64_t target = t.TargetState();
        auto& m = c.Remember<Contents>([&] { return Contents{ { t.CurrentState() }, {} }; }, {}, key);
        const auto keyOf = [contentKey = std::move(contentKey)](std::uint64_t s) { return contentKey ? contentKey(s) : s; };
        if (t.CurrentState() == target) {
            // Not animating: only the target shows.
            if (m.visible.size() != 1 || m.visible[0] != target) {
                std::erase_if(m.visible, [target](std::uint64_t s) { return s != target; });
                m.mapped.clear();
            }
        }
        if (std::find(m.mapped.begin(), m.mapped.end(), target) == m.mapped.end()) {
            // Replace a state with the same key, if any.
            const auto same = std::find_if(m.visible.begin(), m.visible.end(), [&](std::uint64_t s) { return keyOf(s) == keyOf(target); });
            if (same == m.visible.end()) m.visible.push_back(target);
            else *same = target;
            m.mapped = m.visible;
        }
        const std::vector<std::uint64_t> visible = m.visible;
        Box(modifier, Alignment::TopStart(), false, [&c, &t, visible, keyOf, content, spec] {
            for (std::uint64_t state : visible) {
                c.Child([&t, content, state, spec] {
                    const AnimatedFloat alpha = AnimateFloatState<std::uint64_t>(t, [state](std::uint64_t s) { return s == state ? 1.0f : 0.0f; },
                                                                                 [spec](const Transition<std::uint64_t>::Segment&) { return spec; });
                    rt::Key stateKey = rt::Key::Positional();
                    stateKey.value = state;
                    Box(GraphicsLayer(Modifier{}, [alpha](GraphicsLayerParams& p) { p.alpha = alpha.Value(); }), Alignment::TopStart(), false,
                        [content, stateKey] { content(stateKey); });
                }, rt::Key(std::int64_t(keyOf(state))));
            }
        }, key);
    }

    anim::SpecPtr SizeTransform::CreateAnimationSpec(IntSize initial, IntSize target) const {
        return spec ? spec(initial, target) : AnimatedContentDefaults::SizeAnimationSpec();
    }

    anim::SpecPtr AnimatedContentDefaults::SizeAnimationSpec() {
        static const anim::SpecPtr spec = anim::Spring(1.0f, anim::spring::StiffnessMediumLow, 1);
        return spec;
    }

    ContentTransform DefaultContentTransform() {
        ContentTransform t;
        t.enter = FadeIn(anim::Tween(220, 90)) + ScaleIn(anim::Tween(220, 90), 0.92f);
        t.exit = FadeOut(anim::Tween(90));
        return t;
    }

    namespace {
        // SizeAnimationModifierNode: measures the content and reports a size animating to its.
        struct SizeAnimParams {
            anim::SpecPtr spec;
            Alignment alignment = Alignment::TopStart();
            kiln::Function<void(IntSize, IntSize)> listener;
            // A listener is a new lambda each composition (Kotlin compares it by identity).
            bool operator==(const SizeAnimParams& o) const { return spec == o.spec && alignment == o.alignment && !listener && !o.listener; }
        };
        struct SizeAnimNode final : ModifierNode, LayoutModifier {
            SizeAnimParams params;
            // animData: the animation and where the current one started.
            struct AnimData {
                std::shared_ptr<anim::Animatable> anim;
                IntSize startSize;
            };
            std::optional<AnimData> data;
            rt::State<std::uint64_t> dataVersion{ 0 };   // animData is a mutableStateOf
            rt::Job job;
            explicit SizeAnimNode(SizeAnimParams p) : params(std::move(p)) {}
            void OnParamsChanged() {}
            void OnDetach() override { job.Cancel(); }
            LayoutModifier* AsLayout() override { return this; }
            static IntSize SizeOf(const anim::Vec& v) { return { int(std::lround(v[0])), int(std::lround(v[1])) }; }   // IntSize's converter rounds
            static anim::Vec VecOf(IntSize s) { return { float(s.width), float(s.height), 0, 0 }; }
            static rt::Task<> Run(std::shared_ptr<anim::Animatable> a, IntSize to, anim::SpecPtr spec, SizeAnimNode* node, IntSize start,
                                  kiln::Function<void(IntSize, IntSize)> listener) {
                const anim::AnimationResult result = co_await a->AnimateTo(VecOf(to), spec);
                if (result.reason == anim::EndReason::Finished && listener) listener(start, SizeOf(result.endValue));
                (void)node;
            }
            // In a lookahead scope: the lookahead pass's constraints (the main pass measures the
            // content with them, so it does not relayout during the animation) and size (the
            // target). A re-attach may be into a tree without one.
            std::optional<Constraints> lookaheadConstraints;
            std::optional<IntSize> lookaheadSize;
            void OnAttach() override { lookaheadConstraints.reset(); lookaheadSize.reset(); }
            IntSize AnimateTo(IntSize target) {
                if (data) {
                    // A re-attach can leave the size short of its target with nothing running.
                    const IntSize value = SizeOf(data->anim->Value());
                    const bool wasInterrupted = !(target == value) && !data->anim->IsRunning();
                    if (!(VecOf(target) == data->anim->Target()) || wasInterrupted) {
                        data->startSize = value;
                        job = rt::Launch(rt::Dispatcher::Main(), Run(data->anim, target, params.spec, this, value, params.listener));
                    }
                } else {
                    data = AnimData{ std::make_shared<anim::Animatable>(VecOf(target), 2), target };
                    dataVersion.Set(dataVersion.Peek() + 1);
                }
                return SizeOf(data->anim->Value());   // read: re-measures every frame of the animation
            }
            MeasureResult Measure(MeasureScope& s, Measurable& m, const Constraints& c) override {
                Placeable* placeable;
                if (s.IsLookingAhead()) {
                    lookaheadConstraints = c;
                    placeable = &m.Measure(c);
                } else {
                    placeable = &m.Measure(lookaheadConstraints.value_or(c));
                }
                const IntSize measured{ placeable->Width(), placeable->Height() };
                IntSize size;
                if (s.IsLookingAhead()) {
                    lookaheadSize = measured;
                    size = measured;
                } else {
                    (void)dataVersion.Get();
                    // Constrained to the incoming constraints, so the parent does not center it.
                    size = c.Constrain(AnimateTo(lookaheadSize.value_or(measured)));
                }
                const Alignment alignment = params.alignment;
                const ui::LayoutDirection dir = s.Direction();
                Placeable* p = placeable;
                return s.Layout(size.width, size.height, [p, measured, size, alignment, dir](PlacementScope& place) {
                    const IntOffset offset = alignment.Align(measured, size, dir);
                    place.Place(*p, offset.x, offset.y);
                });
            }
        };
    }

    Modifier AnimateContentSize(Modifier m, anim::SpecPtr spec, Alignment alignment, kiln::Function<void(IntSize, IntSize)> finishedListener) {
        return ClipToBounds(std::move(m)).With<SizeAnimNode>(SizeAnimParams{ std::move(spec), alignment, std::move(finishedListener) });
    }

    // --- AnimatedContent ----------------------------------------------------------------------

    namespace {
        bool IsLeft(AnimatedContentTransitionScope::SlideDirection d, ui::LayoutDirection dir) {
            using D = AnimatedContentTransitionScope::SlideDirection;
            return d == D::Left || (d == D::Start && dir == ui::LayoutDirection::Ltr) || (d == D::End && dir == ui::LayoutDirection::Rtl);
        }
        bool IsRight(AnimatedContentTransitionScope::SlideDirection d, ui::LayoutDirection dir) {
            using D = AnimatedContentTransitionScope::SlideDirection;
            return d == D::Right || (d == D::Start && dir == ui::LayoutDirection::Rtl) || (d == D::End && dir == ui::LayoutDirection::Ltr);
        }
        kiln::Function<int(int)> OrIdentity(kiln::Function<int(int)> f) { return f ? f : [](int v) { return v; }; }
    }

    EnterTransition AnimatedContentTransitionScope::SlideIntoContainer(SlideDirection towards, anim::SpecPtr spec,
                                                                       kiln::Function<int(int)> initialOffset) const {
        auto f = OrIdentity(std::move(initialOffset));
        auto sizes = this->sizes;
        const Alignment align = contentAlignment;
        // calculateOffset: where content of the full-slide size sits in the container.
        auto offset = [sizes, align](int it) { return align.Align(IntSize{ it, it }, sizes->container, ui::LayoutDirection::Ltr); };
        if (IsLeft(towards, layoutDirection))
            return SlideInHorizontally([f, sizes, offset](int it) { return f(sizes->container.width - offset(it).x); }, spec);
        if (IsRight(towards, layoutDirection))
            return SlideInHorizontally([f, offset](int it) { return f(-offset(it).x - it); }, spec);
        if (towards == SlideDirection::Up)
            return SlideInVertically([f, sizes, offset](int it) { return f(sizes->container.height - offset(it).y); }, spec);
        if (towards == SlideDirection::Down)
            return SlideInVertically([f, offset](int it) { return f(-offset(it).y - it); }, spec);
        return {};
    }

    ExitTransition AnimatedContentTransitionScope::SlideOutOfContainer(SlideDirection towards, anim::SpecPtr spec,
                                                                       kiln::Function<int(int)> targetOffset) const {
        auto f = OrIdentity(std::move(targetOffset));
        auto sizes = this->sizes;
        const Alignment align = contentAlignment;
        // Against the incoming content's size (it may differ from the container's).
        auto offset = [sizes, align](int it) { return align.Align(IntSize{ it, it }, sizes->target, ui::LayoutDirection::Ltr); };
        if (IsLeft(towards, layoutDirection))
            return SlideOutHorizontally([f, offset](int it) { return f(-offset(it).x - it); }, spec);
        if (IsRight(towards, layoutDirection))
            return SlideOutHorizontally([f, sizes, offset](int it) { return f(-offset(it).x + sizes->target.width); }, spec);
        if (towards == SlideDirection::Up)
            return SlideOutVertically([f, offset](int it) { return f(-offset(it).y - it); }, spec);
        if (towards == SlideDirection::Down)
            return SlideOutVertically([f, sizes, offset](int it) { return f(-offset(it).y + sizes->target.height); }, spec);
        return {};
    }

    namespace {
        // MaxInterruptionRetention: the latest interrupted contents stay composed to finish
        // their exits; older ones go.
        constexpr int MaxInterruptionRetention = 3;

        rt::Key StateKey(std::uint64_t v) {
            rt::Key k = rt::Key::Positional();
            k.value = v;
            return k;
        }

        // A scope like `root` seen as going from `initial` to `target` (PendingAnimatedContentTransitionScope).
        std::shared_ptr<AnimatedContentTransitionScope> ScopeFor(const AnimatedContentTransitionScope& root, std::uint64_t initial, std::uint64_t target) {
            auto s = std::make_shared<AnimatedContentTransitionScope>(root);
            s->initialState = StateKey(initial);
            s->targetState = StateKey(target);
            return s;
        }

        using Spec = kiln::Function<ContentTransform(AnimatedContentTransitionScope&)>;
        using MutableSpec = kiln::Function<std::shared_ptr<MutableContentTransform>(AnimatedContentTransitionScope&)>;

        void AnimatedContentImpl(Transition<std::uint64_t>& t, const Modifier& modifier, kiln::Function<void(rt::Key)> content, Spec transitionSpec,
                                 Alignment alignment, MutableSpec mutableTransformSpec, rt::Key key,
                                 kiln::Function<std::uint64_t(std::uint64_t)> contentKeyFn = {}) {
            auto& c = rt::Composition::Here();
            const auto contentKey = [&contentKeyFn](std::uint64_t s) { return contentKeyFn ? contentKeyFn(s) : s; };
            const auto indexOfKey = [&](const std::vector<std::uint64_t>& list, std::uint64_t k) -> std::ptrdiff_t {
                for (std::size_t i = 0; i < list.size(); ++i) if (contentKey(list[i]) == k) return std::ptrdiff_t(i);
                return -1;
            };
            if (!transitionSpec) transitionSpec = [](AnimatedContentTransitionScope&) { return DefaultContentTransform(); };
            const std::uint64_t current = t.CurrentState(), target = t.TargetState();
            const std::optional<std::uint64_t> pending = t.PendingTargetState();
            const auto segment = t.CurrentSegment();
            auto& root = c.Remember<std::shared_ptr<AnimatedContentTransitionScope>>(
                [] { return std::make_shared<AnimatedContentTransitionScope>(); }, {}, key);
            auto& visible = c.Remember<std::vector<std::uint64_t>>([&] { return std::vector<std::uint64_t>{ current }; }, {}, key);
            if (std::find(visible.begin(), visible.end(), current) == visible.end()) visible = { current };
            if (current == target && !pending) {
                // Settled: only the current content.
                visible = { current };
                root->contentAlignment = alignment;
                root->layoutDirection = c.Read(ui::LocalLayoutDirection);
            }
            if (pending && *pending != current) {
                const std::uint64_t pendingKey = contentKey(*pending);
                if (pendingKey != contentKey(target)) {
                    // Replaces the content with the same key, if any.
                    const std::ptrdiff_t id = indexOfKey(visible, pendingKey);
                    if (id < 0) visible.push_back(*pending);
                    else visible[std::size_t(id)] = *pending;
                }
            }
            // The target goes last (drawn on top unless a zIndex says otherwise); a state with the
            // target's key is replaced by it (no animation between states of one key).
            if (current != target) {
                const std::ptrdiff_t id = indexOfKey(visible, contentKey(target));
                if (id < 0) {
                    visible.push_back(target);
                } else if (visible[std::size_t(id)] != target || std::size_t(id) != visible.size() - 1) {
                    visible.erase(visible.begin() + id);
                    visible.push_back(target);
                }
            }
            root->initialState = StateKey(segment.initialState);
            root->targetState = StateKey(segment.targetState);

            // The pending phase's scope and hand-set transforms, made once per pending target.
            struct PendingData {
                std::optional<std::uint64_t> pending;
                std::uint64_t target = 0;
                std::shared_ptr<AnimatedContentTransitionScope> scope;
                std::shared_ptr<MutableContentTransform> transform;
            };
            auto& pd = c.Remember<PendingData>([] { return PendingData{}; }, {}, key);
            if (pd.pending != pending || (pending && pd.target != target)) {
                pd.pending = pending;
                pd.target = target;
                pd.scope = pending ? ScopeFor(*root, target, *pending) : nullptr;
                pd.transform = nullptr;
                // One content key on both sides: one content, moved by neither side's transform.
                // No transform given: what comes stays as its enter transition begins.
                if (pending && contentKey(target) == contentKey(*pending)) pd.transform = MakeMutableContentTransform();
                else if (pending && mutableTransformSpec) pd.transform = mutableTransformSpec(*pd.scope);
            }
            auto pendingScope = pd.scope;
            auto mutableData = pd.transform;
            const bool deferred = t.IsDeferred();

            // The container's size follows the segment's (or the pending phase's) size transform.
            struct ContainerCache { std::uint64_t segment = 0; AnimatedContentTransitionScope* scope = nullptr; bool valid = false; ContentTransform transform; };
            auto& cc = c.Remember<ContainerCache>([] { return ContainerCache{}; }, {}, key);
            if (!cc.valid || cc.segment != t.SegmentId() || cc.scope != pendingScope.get()) {   // not when a segment settles in place
                cc.transform = transitionSpec(pendingScope ? *pendingScope : *root);
                cc = { t.SegmentId(), pendingScope.get(), true, cc.transform };
            }
            const ContentTransform containerTransform = cc.transform;
            auto sizes = root->sizes;
            Modifier m = modifier;
            // createSizeAnimationModifier: while the transition runs with a size transform, the
            // container's size is a deferred animation of the transition (on its clock, seekable,
            // and part of its duration) from where the size was to the target content's size.
            auto& shouldAnimateSize = c.Remember<bool>([] { return false; }, {}, key);
            if (current == target) shouldAnimateSize = false;
            else if (containerTransform.sizeTransform) shouldAnimateSize = true;
            DeferredAnimation<std::uint64_t>* sizeAnimation = nullptr;
            c.Section([&] {
                if (!shouldAnimateSize) return;
                sizeAnimation = &CreateDeferredAnimation(t, 2, rt::Key("sizeAnimation"));
                if (!containerTransform.sizeTransform || containerTransform.sizeTransform->clip) m = ClipToBounds(std::move(m));
            }, rt::Key(std::int64_t(shouldAnimateSize ? 1 : 0)));
            if (!sizeAnimation) sizes->lastSize.reset();   // animatedSize = null
            const std::optional<SizeTransform> sizeTransform = containerTransform.sizeTransform;
            const std::uint64_t segmentInitial = segment.initialState;
            m = LayoutMod(std::move(m), [sizeAnimation, sizeTransform, sizes, root, segmentInitial](MeasureScope& s, Measurable& measurable, const Constraints& cs) {
                Placeable& placeable = measurable.Measure(cs);
                const IntSize currentSize{ placeable.Width(), placeable.Height() };
                IntSize measured = currentSize;
                if (!s.IsLookingAhead()) {
                    if (!sizeAnimation) {
                        sizes->lastSize = currentSize;   // observing
                    } else {
                        const auto lastOr = [sizes](IntSize d) { return sizes->lastSize ? *sizes->lastSize : d; };
                        const auto sizeOf = [sizes](std::uint64_t st) {
                            auto it = sizes->targetSizes.find(st);
                            return it == sizes->targetSizes.end() ? IntSize{} : it->second;
                        };
                        const anim::Vec& v = sizeAnimation->Animate(
                            [sizeTransform, sizes, lastOr, sizeOf, currentSize, segmentInitial](const Transition<std::uint64_t>::Segment& seg) {
                                const IntSize initial = seg.initialState == segmentInitial ? lastOr(currentSize) : sizeOf(seg.initialState);
                                const IntSize target = sizeOf(seg.targetState);
                                return sizeTransform ? sizeTransform->CreateAnimationSpec(initial, target) : AnimatedContentDefaults::SizeAnimationSpec();
                            },
                            [lastOr, sizeOf, currentSize, segmentInitial](const std::uint64_t& st) {
                                // From the approach size to the lookahead size.
                                const IntSize sz = st == segmentInitial ? lastOr(currentSize) : sizeOf(st);
                                return anim::Vec{ float(sz.width), float(sz.height) };
                            });
                        measured = IntSize{ int(std::lround(v[0])), int(std::lround(v[1])) };
                        sizes->lastSize = measured;
                    }
                    sizes->container = measured;
                }
                const Alignment alignment = root->contentAlignment;
                Placeable* p = &placeable;
                return s.Layout(measured.width, measured.height, [p, measured, alignment](PlacementScope& place) {
                    const IntOffset o = alignment.Align(IntSize{ p->Width(), p->Height() }, measured, ui::LayoutDirection::Ltr);
                    place.Place(*p, o.x, o.y);
                });
            });

            // AnimatedContentMeasurePolicy: the target measured first; the size of everything
            // but a pending content, each content placed at the alignment (left to right).
            auto policy = std::make_shared<ui::LambdaMeasurePolicy>([alignment](ui::MeasureScope& s, std::span<ui::Measurable* const> children,
                                                                                const ui::Constraints& cs) {
                std::vector<ui::Placeable*> placed(children.size(), nullptr);
                std::vector<char> isPending(children.size(), 0);
                for (std::size_t i = 0; i < children.size(); ++i) {
                    const std::string* tag = LayoutIdOf(*children[i]);
                    if (tag && *tag == "target") placed[i] = &children[i]->Measure(cs);
                    isPending[i] = tag && *tag == "pending";
                }
                for (std::size_t i = 0; i < children.size(); ++i)
                    if (!placed[i]) placed[i] = &children[i]->Measure(cs);
                int w = 0, h = 0;
                std::optional<std::size_t> target;
                for (std::size_t i = 0; i < children.size(); ++i) {
                    const std::string* tag = LayoutIdOf(*children[i]);
                    if (tag && *tag == "target") target = i;
                }
                if (s.IsLookingAhead()) {
                    // Lookahead: the container ends up the target's size.
                    if (target) { w = placed[*target]->Width(); h = placed[*target]->Height(); }
                } else {
                    for (std::size_t i = 0; i < children.size(); ++i) {
                        if (isPending[i]) continue;
                        w = std::max(w, placed[i]->Width());
                        h = std::max(h, placed[i]->Height());
                    }
                }
                return s.Layout(w, h, [placed, alignment, w, h](ui::PlacementScope& p) {
                    for (ui::Placeable* pl : placed) {
                        const IntOffset o = alignment.Align(IntSize{ pl->Width(), pl->Height() }, IntSize{ w, h }, ui::LayoutDirection::Ltr);
                        p.Place(*pl, o.x, o.y);
                    }
                });
            });
            const std::vector<std::uint64_t> order = visible;
            std::vector<std::uint64_t> keys;
            for (std::uint64_t k : order) keys.push_back(contentKey(k));
            Layout(m, policy, [&c, &t, order, keys, content, transitionSpec, root, pendingScope, mutableData, pending, target, current, deferred, sizes] {
                for (std::size_t index = 0; index < order.size(); ++index) {
                    const std::uint64_t k = order[index];
                    c.Child([&t, k, index, order, content, transitionSpec, root, pendingScope, mutableData, pending, target, current, deferred, sizes] {
                        const auto seg = t.CurrentSegment();
                        auto& cc = rt::Composition::Here();
                        const bool isPendingContent = pending && k == *pending;
                        // Keep z-order from the first entry even when a reversed segment
                        // needs a new enter animation (e.g. predictive back).
                        struct Cached {
                            std::optional<bool> roleKey;
                            ContentTransform spec;
                            std::optional<std::pair<bool, bool>> segmentKey;
                            EnterTransition enter;
                            ExitTransition exit;
                        };
                        auto& cached = cc.Remember<Cached>([] { return Cached{}; });
                        const bool newSpec = cached.roleKey != isPendingContent;
                        if (newSpec) {
                            cached.roleKey = isPendingContent;
                            if (isPendingContent && pendingScope) cached.spec = transitionSpec(*pendingScope);
                            else if (k != seg.initialState && k != seg.targetState) cached.spec = transitionSpec(*ScopeFor(*root, seg.initialState, k));
                            else cached.spec = transitionSpec(*root);
                        }
                        const std::pair<bool, bool> segmentKey{ seg.targetState == k, isPendingContent };
                        if (cached.segmentKey != segmentKey) {
                            cached.segmentKey = segmentKey;
                            const bool reenter = !newSpec && seg.targetState == k && seg.initialState != k && !isPendingContent;
                            cached.enter = reenter ? transitionSpec(*root).enter : cached.spec.enter;
                            if (seg.targetState == k || (isPendingContent && pendingScope)) cached.exit = ExitTransition{};
                            else if (k != seg.initialState && k != seg.targetState) cached.exit = transitionSpec(*ScopeFor(*root, k, seg.initialState)).exit;
                            else cached.exit = transitionSpec(*root).exit;
                        }
                        auto& visibility = CreateChildTransition<bool, std::uint64_t>(t, [k](const std::uint64_t& s) { return s == k; });
                        std::shared_ptr<MutableTransform> transform;
                        if (mutableData) transform = isPendingContent ? mutableData->targetTransform : k == target ? mutableData->initialTransform : nullptr;
                        const bool forceVisible = deferred && int(index) >= int(order.size()) - MaxInterruptionRetention;
                        const char* role = k == target ? "target" : isPendingContent && k != current ? "pending" : "other";
                        Modifier im = LayoutId(ZIndex(Modifier{}, cached.spec.targetContentZIndex), role);
                        // targetSizeMap[state] (the AnimatedVisibilityScope's targetSize): the
                        // content's own lookahead size, else its measured one, inside the
                        // enter/exit modifiers (an expanding content counts at its full size).
                        auto& sawLookahead = cc.Remember<std::shared_ptr<bool>>([] { return std::make_shared<bool>(false); });
                        auto seen = sawLookahead;
                        Modifier sizeRecorder = LayoutMod(Modifier{}, [sizes, k, seen, isTarget = k == target](MeasureScope& s, Measurable& measurable, const Constraints& cs) {
                            Placeable& p = measurable.Measure(cs);
                            const IntSize sz{ p.Width(), p.Height() };
                            if (s.IsLookingAhead()) *seen = true;
                            if (s.IsLookingAhead() || !*seen) {
                                sizes->targetSizes[k] = sz;
                                if (isTarget) sizes->target = sz;
                            }
                            Placeable* pp = &p;
                            return s.Layout(sz.width, sz.height, [pp](PlacementScope& place) { place.Place(*pp, 0, 0); });
                        });
                        cc.DisposableEffect(rt::Keys(k), [sizes, k] {
                            return kiln::Function<void()>([sizes, k] { sizes->targetSizes.erase(k); });
                        });
                        AnimatedEnterExit(visibility, im, [content, k] { content(StateKey(k)); }, cached.enter, cached.exit, {}, transform, forceVisible,
                                          sizeRecorder);
                    }, rt::Key(std::int64_t(keys[index])));
                }
            });
        }
    }

    void AnimatedContent(rt::Key target, const Modifier& modifier, kiln::Function<void(rt::Key)> content,
                         kiln::Function<ContentTransform(AnimatedContentTransitionScope&)> transitionSpec,
                         Alignment alignment, rt::Key key, kiln::Function<std::uint64_t(std::uint64_t)> contentKey) {
        auto& t = UpdateTransition<std::uint64_t>(target.value, key);
        AnimatedContentImpl(t, modifier, std::move(content), std::move(transitionSpec), alignment, {}, key, std::move(contentKey));
    }

    void DeferredAnimatedContent(Transition<std::uint64_t>& transition, const Modifier& modifier, kiln::Function<void(rt::Key)> content,
                                 kiln::Function<ContentTransform(AnimatedContentTransitionScope&)> transitionSpec, Alignment alignment,
                                 kiln::Function<std::shared_ptr<MutableContentTransform>(AnimatedContentTransitionScope&)> mutableTransformSpec, rt::Key key,
                                 kiln::Function<std::uint64_t(std::uint64_t)> contentKey) {
        AnimatedContentImpl(transition, modifier, std::move(content), std::move(transitionSpec), alignment, std::move(mutableTransformSpec), key, std::move(contentKey));
    }

    void AnimatedContent(Transition<std::uint64_t>& transition, const Modifier& modifier, kiln::Function<void(rt::Key)> content,
                         kiln::Function<ContentTransform(AnimatedContentTransitionScope&)> transitionSpec, Alignment alignment, rt::Key key,
                         kiln::Function<std::uint64_t(std::uint64_t)> contentKey) {
        AnimatedContentImpl(transition, modifier, std::move(content), std::move(transitionSpec), alignment, {}, key, std::move(contentKey));
    }

    void AnimatedContent(rt::Key target, const Modifier& modifier, kiln::Function<void(rt::Key)> content,
                         kiln::Function<ContentTransform()> transformFn, Alignment alignment, rt::Key key,
                         kiln::Function<std::uint64_t(std::uint64_t)> contentKey) {
        kiln::Function<ContentTransform(AnimatedContentTransitionScope&)> spec;
        if (transformFn) spec = [transformFn](AnimatedContentTransitionScope&) { return transformFn(); };
        AnimatedContent(target, modifier, std::move(content), std::move(spec), alignment, key, std::move(contentKey));
    }

}
