#include "kiln/foundation/CallbackTransition.h"

#include "kiln/foundation/AnimateBounds.h"
#include "kiln/foundation/Animate.h"
#include "kiln/ui/ColorSpace.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace kiln::foundation {

    namespace {
        using States = Transition<std::uint64_t>;
        using anim::Vec;

        anim::Easing Named(EasingCurve c) {
            namespace e = anim::easing;
            switch (c) {
                case EasingCurve::FastOutSlowIn: return anim::FastOutSlowIn();
                case EasingCurve::LinearOutSlowIn: return anim::LinearOutSlowIn();
                case EasingCurve::FastOutLinearIn: return anim::FastOutLinearIn();
                case EasingCurve::Linear: return anim::Linear();
                case EasingCurve::Ease: return e::Ease();
#define KILN_CURVE(n) case EasingCurve::EaseIn##n: return e::EaseIn##n(); case EasingCurve::EaseOut##n: return e::EaseOut##n(); case EasingCurve::EaseInOut##n: return e::EaseInOut##n();
                KILN_CURVE() KILN_CURVE(Sine) KILN_CURVE(Cubic) KILN_CURVE(Quint) KILN_CURVE(Circ) KILN_CURVE(Quad)
                KILN_CURVE(Quart) KILN_CURVE(Expo) KILN_CURVE(Back) KILN_CURVE(Elastic) KILN_CURVE(Bounce)
#undef KILN_CURVE
            }
            return anim::Linear();
        }
        anim::Easing Or(const EasingPtr& e, anim::Easing (*fallback)()) { return e ? *e : fallback(); }
        anim::ArcMode Arc(KeyframeArc a) { return a == KeyframeArc::Below ? anim::ArcMode::Below : a == KeyframeArc::Above ? anim::ArcMode::Above : anim::ArcMode::Linear; }
        std::vector<anim::Keyframe> Frames(const std::vector<AnimKeyframe>& in) {
            std::vector<anim::Keyframe> out;
            out.reserve(in.size());
            for (const auto& k : in) out.push_back({ k.atMillis, Vec{ k.x, k.y, k.z, k.w }, Or(k.easing, anim::Linear), Arc(k.arc) });
            return out;
        }
        Vec Lab(ui::Color c) { const auto l = ui::ToOklab(c); return { l[0], l[1], l[2], l[3] }; }

        std::optional<std::int64_t> Signed(const std::optional<std::uint64_t>& s) { return s ? std::optional(std::int64_t(*s)) : std::nullopt; }
        kiln::Function<void(rt::Key)> ByState(kiln::Function<void(std::int64_t)> content) {
            return [content = std::move(content)](rt::Key k) { content(std::int64_t(k.value)); };
        }
        kiln::Function<std::uint64_t(std::uint64_t)> KeyOf(kiln::Function<std::int64_t(std::int64_t)> key) {
            if (!key) return {};
            return [key = std::move(key)](std::uint64_t s) { return std::uint64_t(key(std::int64_t(s))); };
        }
        kiln::Function<bool(const std::uint64_t&)> When(kiln::Function<bool(std::int64_t)> visible) {
            return [visible = std::move(visible)](const std::uint64_t& s) { return visible(std::int64_t(s)); };
        }
        template<typename T>
        kiln::Function<T(const std::uint64_t&)> Of(kiln::Function<T(std::int64_t)> value) {
            return [value = std::move(value)](const std::uint64_t& s) { return value(std::int64_t(s)); };
        }
        kiln::Function<anim::SpecPtr(const States::Segment&)> Moving(StateSpec spec) {
            if (!spec) return {};
            return [spec = std::move(spec)](const States::Segment& s) {
                auto p = spec(std::int64_t(s.initialState), std::int64_t(s.targetState));
                return p ? p : anim::Spring();
            };
        }
        void Fill(MutableTransform& t, TransformByHand h) {
            t.veilMatchParentSize = h.veilMatchesParentSize;
            t.offsetVelocityProvider = std::move(h.offsetVelocity);
            t.sharedElementProgressProvider = std::move(h.sharedElementProgress);
            t.block = std::move(h.block);
        }
        template<typename T, typename... A>
        T& Kept(rt::Key key, A&&... a) { return rt::Composition::Here().RememberNew<T>({}, key, std::forward<A>(a)...); }
        // A StateTransition for the transition: another one when that is another.
        StateTransition& Wrap(States& t, rt::Key key) { return rt::Composition::Here().RememberNew<StateTransition>(rt::Keys(&t), key, t); }
        AnimationEnd End(anim::EndReason r) {
            return r == anim::EndReason::Finished ? AnimationEnd::Finished : r == anim::EndReason::BoundReached ? AnimationEnd::BoundReached : AnimationEnd::Interrupted;
        }
        rt::Task<AnimationEnd> Run(anim::Animatable& a, Vec target, anim::SpecPtr spec, std::optional<Vec> velocity) {
            const auto r = co_await a.AnimateTo(target, spec ? std::move(spec) : anim::Spring(), velocity);
            co_return End(r.reason);
        }
    }

    EasingPtr EasingOf(EasingCurve curve) { return std::make_shared<const anim::Easing>(Named(curve)); }
    EasingPtr EasingCubicBezier(float a, float b, float c, float d) { return std::make_shared<const anim::Easing>(anim::Easing::CubicBezier(a, b, c, d)); }
    EasingPtr EasingBy(kiln::Function<float(float)> curve) { return std::make_shared<const anim::Easing>(std::move(curve)); }
    float EasingAt(EasingPtr easing, float fraction) { return Or(easing, anim::FastOutSlowIn).Transform(fraction); }

    anim::SpecPtr AnimEased(int durationMillis, EasingPtr easing, int delayMillis) { return anim::Tween(durationMillis, delayMillis, Or(easing, anim::FastOutSlowIn)); }
    anim::SpecPtr AnimSnap(int delayMillis) { return anim::Snap(delayMillis); }
    anim::SpecPtr AnimSpringWithin(float dampingRatio, float stiffness, float visibilityThreshold) { return anim::Spring(dampingRatio, stiffness, visibilityThreshold); }
    AnimKeyframe KeyframeColor(int atMillis, ui::Color color, EasingPtr easing) {
        const Vec v = Lab(color);
        return { atMillis, v[0], v[1], v[2], v[3], std::move(easing) };
    }
    anim::SpecPtr AnimKeyframes(int durationMillis, const std::vector<AnimKeyframe>& keyframes, int delayMillis) {
        return anim::Keyframes(durationMillis, Frames(keyframes), delayMillis);
    }
    anim::SpecPtr AnimSmoothKeyframes(int durationMillis, const std::vector<AnimKeyframe>& keyframes, int delayMillis, bool looping) {
        return anim::KeyframesWithSpline(durationMillis, Frames(keyframes), delayMillis, looping ? 0.5f : std::numeric_limits<float>::quiet_NaN());
    }
    anim::SpecPtr AnimArc(KeyframeArc arc, int durationMillis, EasingPtr easing, int delayMillis) {
        return anim::ArcAnimation(Arc(arc), durationMillis, delayMillis, Or(easing, anim::FastOutSlowIn));
    }
    anim::SpecPtr AnimRepeated(int iterations, anim::SpecPtr spec, bool reverse, int startOffsetMillis) {
        const auto mode = reverse ? anim::RepeatMode::Reverse : anim::RepeatMode::Restart;
        const auto offset = startOffsetMillis < 0 ? anim::StartOffset(-startOffsetMillis, anim::StartOffsetType::FastForward) : anim::StartOffset(startOffsetMillis);
        if (!spec) spec = anim::Tween();
        return iterations <= 0 ? anim::InfiniteRepeatable(std::move(spec), mode, offset) : anim::Repeatable(iterations, std::move(spec), mode, offset);
    }
    anim::SpecPtr AnimInterruptible(anim::SpecPtr spec, anim::SpecPtr whenInterrupted) {
        return anim::InterruptionAware(spec ? std::move(spec) : anim::Spring(), std::move(whenInterrupted));
    }

    DecayPtr DecayExponential(float frictionMultiplier, float absVelocityThreshold) { return std::make_shared<const anim::ExponentialDecay>(frictionMultiplier, absVelocityThreshold); }
    DecayPtr DecaySpline(float density) { return std::make_shared<const anim::SplineDecay>(density); }
    float DecayTarget(DecayPtr decay, float value, float velocity) { return (decay ? decay : DecayExponential())->TargetValue(value, velocity); }

    namespace {
        Vec One(float v) { return { v, 0, 0, 0 }; }
        std::int64_t Nanos(std::int64_t millis) { return millis * 1'000'000; }
        const anim::AnimationSpec& Or(anim::SpecPtr& spec) { if (!spec) spec = anim::Spring(); return *spec; }
    }
    std::int64_t AnimDurationMillis(anim::SpecPtr spec, float from, float to, float velocity) {
        const auto& s = Or(spec);
        return s.Infinite() ? std::numeric_limits<std::int64_t>::max() : s.DurationNanos(One(from), One(to), One(velocity), 1) / 1'000'000;
    }
    float AnimValueAt(anim::SpecPtr spec, std::int64_t atMillis, float from, float to, float velocity) {
        const auto& s = Or(spec);
        if (!s.Infinite() && Nanos(atMillis) >= s.DurationNanos(One(from), One(to), One(velocity), 1)) return to;
        return s.ValueAt(Nanos(atMillis), One(from), One(to), One(velocity), 1)[0];
    }
    float AnimVelocityAt(anim::SpecPtr spec, std::int64_t atMillis, float from, float to, float velocity) {
        const auto& s = Or(spec);
        if (!s.Infinite() && Nanos(atMillis) >= s.DurationNanos(One(from), One(to), One(velocity), 1)) return s.EndVelocity(One(from), One(to), One(velocity), 1)[0];
        return s.VelocityAt(Nanos(atMillis), One(from), One(to), One(velocity), 1)[0];
    }
    float AnimationDurationScale() { return anim::DurationScaleState().Get(); }

    void FloatAnimatable::SetBounds(std::optional<float> lower, std::optional<float> upper) {
        const auto v = [](const std::optional<float>& f) { return f ? std::optional(One(*f)) : std::nullopt; };
        m_A.UpdateBounds(v(lower), v(upper));
    }
    rt::Task<AnimationEnd> FloatAnimatable::AnimateTo(float target, anim::SpecPtr spec) { return Run(m_A, One(target), std::move(spec), std::nullopt); }
    rt::Task<AnimationEnd> FloatAnimatable::Fling(float target, float initialVelocity, anim::SpecPtr spec) { return Run(m_A, One(target), std::move(spec), One(initialVelocity)); }
    rt::Task<AnimationEnd> FloatAnimatable::AnimateDecay(float initialVelocity, DecayPtr decay) {
        const auto r = co_await m_A.AnimateDecay(initialVelocity, decay ? std::move(decay) : DecayExponential());
        co_return End(r.reason);
    }
    void OffsetAnimatable::SetBounds(std::optional<ui::Offset> lower, std::optional<ui::Offset> upper) {
        const auto v = [](const std::optional<ui::Offset>& o) { return o ? std::optional(Vec{ o->x, o->y }) : std::nullopt; };
        m_A.UpdateBounds(v(lower), v(upper));
    }
    rt::Task<AnimationEnd> OffsetAnimatable::AnimateTo(ui::Offset target, anim::SpecPtr spec) { return Run(m_A, { target.x, target.y }, std::move(spec), std::nullopt); }
    rt::Task<AnimationEnd> OffsetAnimatable::Fling(ui::Offset target, ui::Offset initialVelocity, anim::SpecPtr spec) {
        return Run(m_A, { target.x, target.y }, std::move(spec), Vec{ initialVelocity.x, initialVelocity.y });
    }
    ColorAnimatable::ColorAnimatable(ui::Color initial) : m_A(Lab(initial), 4) {}
    ui::Color ColorAnimatable::Value() const { return converters::Color().fromVector(m_A.Value()); }
    ui::Color ColorAnimatable::TargetValue() const { return converters::Color().fromVector(m_A.Target()); }
    void ColorAnimatable::SnapTo(ui::Color value) { m_A.SnapTo(Lab(value)); }
    rt::Task<AnimationEnd> ColorAnimatable::AnimateTo(ui::Color target, anim::SpecPtr spec) { return Run(m_A, Lab(target), std::move(spec), std::nullopt); }
    FloatAnimatable& RememberFloatAnimatable(float initial, rt::Key key) { return Kept<FloatAnimatable>(key, initial); }
    OffsetAnimatable& RememberOffsetAnimatable(ui::Offset initial, rt::Key key) { return Kept<OffsetAnimatable>(key, initial); }
    ColorAnimatable& RememberColorAnimatable(ui::Color initial, rt::Key key) { return Kept<ColorAnimatable>(key, initial); }

    AnimatedNumber& RememberAnimatedNumber(float target, anim::SpecPtr spec, rt::Key key) {
        const auto& s = AnimateValueAsStateRef<float>(target, converters::Float(), spec ? std::move(spec) : anim::Spring(), {}, key);
        auto& r = Kept<AnimatedNumber>(key);
        r.Set([&s] { return s.Value(); });
        return r;
    }
    AnimatedTint& RememberAnimatedTint(ui::Color target, anim::SpecPtr spec, rt::Key key) {
        const auto& s = AnimateValueAsStateRef<ui::Color>(target, converters::Color(), spec ? std::move(spec) : anim::Spring(), {}, key);
        auto& r = Kept<AnimatedTint>(key);
        r.Set([&s] { return s.Value(); });
        return r;
    }
    RepeatingTransition& RememberRepeatingTransition(rt::Key key) {
        auto& t = RememberInfiniteTransition(key);
        return Kept<RepeatingTransition>(key, t);
    }

    std::optional<std::int64_t> StateTransition::PendingTargetState() const { return Signed(m_T->PendingTargetState()); }
    StateTransition& RememberStateTransition(std::int64_t target, rt::Key key) { return Wrap(UpdateTransition<std::uint64_t>(std::uint64_t(target), key), key); }
    rt::Task<> SeekableStates::SeekTo(float fraction, std::int64_t target) { return m_S.SeekTo(std::isnan(fraction) ? 0 : std::clamp(fraction, 0.f, 1.f), std::uint64_t(target)); }
    SeekableStates& RememberSeekableStates(std::int64_t initial, rt::Key key) { return Kept<SeekableStates>(key, initial); }
    StateTransition& RememberSeekableTransition(SeekableStates& states, rt::Key key) { return Wrap(UpdateTransition(states.Get(), key), key); }
    std::optional<std::int64_t> DeferredStates::PendingTargetState() const { return Signed(m_S.PendingTargetState()); }
    DeferredStates& RememberDeferredStates(std::int64_t initial, rt::Key key) { return Kept<DeferredStates>(key, initial); }
    StateTransition& RememberDeferredStateTransition(DeferredStates& states, rt::Key key) { return Wrap(RememberDeferredTransition(states.Get(), key), key); }
    StateTransition& RememberChildTransition(StateTransition& parent, kiln::Function<std::int64_t(std::int64_t)> state, rt::Key key) {
        return Wrap(CreateChildTransition<std::uint64_t, std::uint64_t>(parent.Get(), [state = std::move(state)](const std::uint64_t& s) { return std::uint64_t(state(std::int64_t(s))); }, key), key);
    }

#define KILN_TRANSITION_VALUE(name, type, animate) \
    type Transition##name(StateTransition& t, kiln::Function<type(std::int64_t)> value, StateSpec spec, rt::Key key) { \
        return animate<std::uint64_t>(t.Get(), Of(std::move(value)), Moving(std::move(spec)), key); \
    }
    KILN_TRANSITION_VALUE(Float, float, AnimateFloat)
    KILN_TRANSITION_VALUE(Dp, ui::Dp, AnimateDp)
    KILN_TRANSITION_VALUE(Int, int, AnimateInt)
    KILN_TRANSITION_VALUE(Color, ui::Color, AnimateColor)
    KILN_TRANSITION_VALUE(Offset, ui::Offset, AnimateOffset)
    KILN_TRANSITION_VALUE(Size, ui::Size, AnimateSize)
    KILN_TRANSITION_VALUE(Rect, ui::Rect, AnimateRect)
    KILN_TRANSITION_VALUE(IntOffset, ui::IntOffset, AnimateIntOffset)
    KILN_TRANSITION_VALUE(IntSize, ui::IntSize, AnimateIntSize)
#undef KILN_TRANSITION_VALUE
    float TransitionValue::Number(kiln::Function<float(std::int64_t)> value, StateSpec spec) {
        return m_A->Animate(Moving(std::move(spec)), [value = std::move(value)](const std::uint64_t& s) { return anim::Vec{ value(std::int64_t(s)) }; })[0];
    }
    ui::Offset TransitionValue::Position(kiln::Function<ui::Offset(std::int64_t)> value, StateSpec spec) {
        const anim::Vec& v = m_A->Animate(Moving(std::move(spec)), [value = std::move(value)](const std::uint64_t& s) {
            const ui::Offset o = value(std::int64_t(s));
            return anim::Vec{ o.x, o.y };
        });
        return { v[0], v[1] };
    }
    ui::IntSize TransitionValue::Dimensions(kiln::Function<ui::IntSize(std::int64_t)> value, StateSpec spec) {
        const anim::Vec& v = m_A->Animate(Moving(std::move(spec)), [value = std::move(value)](const std::uint64_t& s) {
            const ui::IntSize o = value(std::int64_t(s));
            return anim::Vec{ float(o.width), float(o.height) };
        });
        return { std::max(0, int(std::lround(v[0]))), std::max(0, int(std::lround(v[1]))) };
    }
    ui::Rect TransitionValue::Bounds(kiln::Function<ui::Rect(std::int64_t)> value, StateSpec spec) {
        const anim::Vec& v = m_A->Animate(Moving(std::move(spec)), [value = std::move(value)](const std::uint64_t& s) {
            const ui::Rect r = value(std::int64_t(s));
            return anim::Vec{ r.left, r.top, r.right, r.bottom };
        });
        return { v[0], v[1], v[2], v[3] };
    }
    TransitionValue& RememberTransitionValue(StateTransition& t, rt::Key key) {
        auto& a = CreateDeferredAnimation(t.Get(), 4, key);
        auto& r = rt::Composition::Here().RememberNew<TransitionValue>({}, key, a);
        r.Set(a);
        return r;
    }

    AnimatedNumber& RememberTransitionNumber(StateTransition& t, kiln::Function<float(std::int64_t)> value, StateSpec spec, rt::Key key) {
        const auto s = AnimateFloatState<std::uint64_t>(t.Get(), Of(std::move(value)), Moving(std::move(spec)), key);
        auto& r = Kept<AnimatedNumber>(key);
        r.Set([s] { return s.Value(); });
        return r;
    }
    AnimatedTint& RememberTransitionTint(StateTransition& t, kiln::Function<ui::Color(std::int64_t)> value, StateSpec spec, rt::Key key) {
        const auto s = AnimateColorState<std::uint64_t>(t.Get(), Of(std::move(value)), Moving(std::move(spec)), key);
        auto& r = Kept<AnimatedTint>(key);
        r.Set([s] { return s.Value(); });
        return r;
    }

    void TransitionVisibility(StateTransition& t, kiln::Function<bool(std::int64_t)> visible, const Modifier& modifier, kiln::Function<void()> content,
                              EnterTransition enter, ExitTransition exit, rt::Key key) {
        AnimatedVisibility<std::uint64_t>(t.Get(), When(std::move(visible)), modifier, std::move(content), std::move(enter), std::move(exit), key);
    }
    void TransitionContent(StateTransition& t, const Modifier& modifier, kiln::Function<void(std::int64_t)> content,
                           kiln::Function<ContentTransform(AnimatedContentTransitionScope&)> transitionSpec, Alignment contentAlignment,
                           kiln::Function<std::int64_t(std::int64_t)> contentKey, rt::Key key) {
        AnimatedContent(t.Get(), modifier, ByState(std::move(content)), std::move(transitionSpec), contentAlignment, key, KeyOf(std::move(contentKey)));
    }
    void TransitionCrossfade(StateTransition& t, const Modifier& modifier, kiln::Function<void(std::int64_t)> content, anim::SpecPtr spec,
                             kiln::Function<std::int64_t(std::int64_t)> contentKey, rt::Key key) {
        Crossfade(t.Get(), modifier, ByState(std::move(content)), std::move(spec), KeyOf(std::move(contentKey)), key);
    }
    void DeferredTransitionVisibility(StateTransition& t, kiln::Function<bool(std::int64_t)> visible, const Modifier& modifier, kiln::Function<void()> content,
                                      TransformByHand byHand, EnterTransition enter, ExitTransition exit, rt::Key key) {
        // One for the call, whose callbacks are the latest.
        auto& transform = rt::Composition::Here().Remember<std::shared_ptr<MutableTransform>>([] { return std::make_shared<MutableTransform>(); }, {}, key);
        Fill(*transform, std::move(byHand));
        DeferredAnimatedVisibility<std::uint64_t>(t.Get(), When(std::move(visible)), modifier, std::move(content), std::move(enter), std::move(exit), transform, key);
    }
    void DeferredTransitionContent(StateTransition& t, const Modifier& modifier, kiln::Function<void(std::int64_t)> content, TransformByHand leaving, TransformByHand entering,
                                   kiln::Function<ContentTransform(AnimatedContentTransitionScope&)> transitionSpec, Alignment contentAlignment,
                                   kiln::Function<std::int64_t(std::int64_t)> contentKey, rt::Key key) {
        const auto given = [](const TransformByHand& h) { return h.block || h.offsetVelocity || h.sharedElementProgress; };
        const auto byHand = [any = given(leaving) || given(entering), leaving = std::move(leaving),
                             entering = std::move(entering)](AnimatedContentTransitionScope&) -> std::shared_ptr<MutableContentTransform> {
            if (!any) return nullptr;   // moved by neither: what comes waits as its enter transition begins
            auto m = std::make_shared<MutableContentTransform>();
            Fill(*m->initialTransform, leaving);
            Fill(*m->targetTransform, entering);
            return m;
        };
        DeferredAnimatedContent(t.Get(), modifier, ByState(std::move(content)), std::move(transitionSpec), contentAlignment, byHand, key, KeyOf(std::move(contentKey)));
    }

    void SharedTransitionArea(const Modifier& modifier, kiln::Function<void(SharedArea&)> content, rt::Key key) {
        SharedTransitionLayout(modifier, [content = std::move(content)](SharedTransitionScope& s) {
            content(rt::Composition::Here().RememberNew<SharedArea>(rt::Keys(&s), {}, s));
        }, key);
    }

    namespace {
        BoundsTransform Bounds(kiln::Function<anim::SpecPtr(ui::Rect, ui::Rect)> f) {
            if (!f) return {};
            return [f = std::move(f)](const ui::Rect& a, const ui::Rect& b) { return f(a, b); };
        }
        SharedContentState& StateOf(SharedTransitionScope& s, rt::Key shared, SharedElementOptions& o) {
            SharedContentConfig c = SharedTransitionScope::MakeSharedContentConfig(o.deferredTransitionBehavior);
            if (o.enabled) c.isEnabled = [f = std::move(o.enabled)](const SharedContentState&) { return f(); };
            c.shouldKeepEnabledForOngoingAnimation = o.keepEnabledForOngoingAnimation;
            if (o.targetBoundsAfterRemoval)
                c.alternativeTargetBoundsAfterRemoval = [f = std::move(o.targetBoundsAfterRemoval)](const SharedContentState&, const ui::Rect& r, ui::Size size) { return std::optional(f(r, size)); };
            auto& state = s.RememberSharedContentState(shared, std::move(c));
            if (o.content) o.content->Set(state.shared_from_this());
            return state;
        }
        OverlayClipPtr Clip(SharedTransitionScope& s, SharedElementOptions& o) { return o.clipInOverlay ? s.MakeOverlayClip(std::move(o.clipInOverlay)) : nullptr; }
        PlaceholderSize Place(SharedElementOptions& o) {
            if (o.placeholderSize) return { std::move(o.placeholderSize) };
            return o.placeholderFollowsAnimation ? PlaceholderSize::AnimatedSize() : PlaceholderSize::ContentSize();
        }
        const AnimatedVisibilityScope& Around() {
            const auto* v = rt::Composition::Here().Read(LocalAnimatedVisibilityScope);
            if (!v) throw std::logic_error("a shared element needs an AnimatedVisibility or AnimatedContent around it, or the visible option");
            return *v;
        }
    }
    SharedContent& RememberSharedContent(rt::Key key) { return rt::Composition::Here().RememberNew<SharedContent>({}, key); }
    Modifier SharedElement(Modifier m, SharedArea& area, rt::Key shared, SharedElementOptions o) {
        auto& s = area.Get();
        auto& state = StateOf(s, shared, o);
        if (o.visible)
            return s.SharedElementWithCallerManagedVisibility(std::move(m), state, *o.visible, Bounds(std::move(o.boundsTransform)), Place(o), o.renderInOverlay, o.zIndexInOverlay, Clip(s, o));
        return s.SharedElement(std::move(m), state, Around(), Bounds(std::move(o.boundsTransform)), Place(o), o.renderInOverlay, o.zIndexInOverlay, Clip(s, o));
    }
    Modifier SharedBounds(Modifier m, SharedArea& area, rt::Key shared, std::optional<EnterTransition> enter, std::optional<ExitTransition> exit,
                          std::optional<ResizeMode> resizeMode, SharedElementOptions o) {
        auto& s = area.Get();
        auto& state = StateOf(s, shared, o);
        if (o.visible)
            return s.SharedBoundsWithCallerManagedVisibility(std::move(m), state, *o.visible, Bounds(std::move(o.boundsTransform)), Place(o), o.renderInOverlay, o.zIndexInOverlay, Clip(s, o));
        return s.SharedBounds(std::move(m), state, Around(), std::move(enter), std::move(exit), Bounds(std::move(o.boundsTransform)), resizeMode, Place(o), o.renderInOverlay,
                              o.zIndexInOverlay, Clip(s, o));
    }
    Modifier SkipToLookaheadSize(Modifier m, SharedArea& area, kiln::Function<bool()> enabled) { return area.Get().SkipToLookaheadSize(std::move(m), std::move(enabled)); }
    Modifier SkipToLookaheadPosition(Modifier m, SharedArea& area, kiln::Function<bool()> enabled) { return area.Get().SkipToLookaheadPosition(std::move(m), std::move(enabled)); }
    Modifier RenderInSharedOverlay(Modifier m, SharedArea& area, float zIndex, kiln::Function<bool()> enabled) {
        return area.Get().RenderInSharedTransitionScopeOverlay(std::move(m), zIndex, std::move(enabled));
    }
    Modifier AnimateBoundsIn(Modifier m, SharedArea& area, Modifier inner, kiln::Function<anim::SpecPtr(ui::Rect, ui::Rect)> boundsTransform, bool animateMotionFrameOfReference) {
        return AnimateBounds(std::move(m), area.Get().Lookahead(), std::move(inner), Bounds(std::move(boundsTransform)), animateMotionFrameOfReference);
    }

}
