#pragma once

// Animation as numbers and callbacks, for languages without C++'s templates and coroutines (the C
// API, kiln++ and Rust). C++ apps use kiln/foundation/Transition.h, AnimatedVisibility.h,
// SharedTransition.h and kiln/animation.

#include "kiln/Internal.h"
#include "kiln/LongLived.h"
#include "kiln/animation/Animatable.h"
#include "kiln/animation/Decay.h"
#include "kiln/animation/Spec.h"
#include "kiln/foundation/AnimatedVisibility.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/SharedTransition.h"
#include "kiln/foundation/Transition.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace kiln::foundation {

    // --- How values move -------------------------------------------------------------------------

    using EasingPtr = std::shared_ptr<const anim::Easing>;
    // The named curves of animation-core and easings.net.
    enum class EasingCurve : std::uint8_t {
        FastOutSlowIn, LinearOutSlowIn, FastOutLinearIn, Linear, Ease, EaseIn, EaseOut, EaseInOut,
        EaseInSine, EaseOutSine, EaseInOutSine, EaseInCubic, EaseOutCubic, EaseInOutCubic, EaseInQuint, EaseOutQuint, EaseInOutQuint,
        EaseInCirc, EaseOutCirc, EaseInOutCirc, EaseInQuad, EaseOutQuad, EaseInOutQuad, EaseInQuart, EaseOutQuart, EaseInOutQuart,
        EaseInExpo, EaseOutExpo, EaseInOutExpo, EaseInBack, EaseOutBack, EaseInOutBack,
        EaseInElastic, EaseOutElastic, EaseInOutElastic, EaseInBounce, EaseOutBounce, EaseInOutBounce,
    };
    EasingPtr EasingOf(EasingCurve curve);
    EasingPtr EasingCubicBezier(float a, float b, float c, float d);
    // Your own curve: from 0..1 of the time to 0..1 of the way.
    EasingPtr EasingBy(kiln::Function<float(float)> curve);
    // How far along the way a curve is at `fraction` of the time.
    float EasingAt(EasingPtr easing, float fraction);

    // tween with any curve; none: fast out, slow in.
    anim::SpecPtr AnimEased(int durationMillis, EasingPtr easing, int delayMillis = 0);
    // At once, after a delay.
    anim::SpecPtr AnimSnap(int delayMillis = 0);
    // spring that counts as arrived this close to its target.
    anim::SpecPtr AnimSpringWithin(float dampingRatio, float stiffness, float visibilityThreshold);
    // Where the value is at a moment: one number in x; an offset or a size in x and y; a rectangle in all
    // four; for a colour see KeyframeColor. `easing` shapes the way to the next one (none: linear).
    enum class KeyframeArc : std::uint8_t { Linear, Below, Above };
    struct AnimKeyframe {
        int atMillis = 0;
        float x = 0, y = 0, z = 0, w = 0;
        EasingPtr easing;
        KeyframeArc arc = KeyframeArc::Linear;
    };
    AnimKeyframe KeyframeColor(int atMillis, ui::Color color, EasingPtr easing = nullptr);
    anim::SpecPtr AnimKeyframes(int durationMillis, const std::vector<AnimKeyframe>& keyframes, int delayMillis = 0);
    // A smooth curve through the keyframes; looping: its ends meet without a kink when repeated.
    anim::SpecPtr AnimSmoothKeyframes(int durationMillis, const std::vector<AnimKeyframe>& keyframes, int delayMillis = 0, bool looping = false);
    // An offset that goes along a quarter of an ellipse.
    anim::SpecPtr AnimArc(KeyframeArc arc, int durationMillis, EasingPtr easing = nullptr, int delayMillis = 0);
    // Again and again; `reverse`: back and forth. iterations 0: without end. startOffsetMillis: waits so
    // long first, or, negative, starts that far in. Only of what has a duration, not of a spring.
    anim::SpecPtr AnimRepeated(int iterations, anim::SpecPtr spec, bool reverse = false, int startOffsetMillis = 0);
    // Another one for when it takes over from a running animation.
    anim::SpecPtr AnimInterruptible(anim::SpecPtr spec, anim::SpecPtr whenInterrupted);

    using DecayPtr = std::shared_ptr<const anim::DecaySpec>;
    // Slowing down to a stop: exponentially, or as a fling of a list does (pass the density).
    DecayPtr DecayExponential(float frictionMultiplier = 1, float absVelocityThreshold = 0.1f);
    DecayPtr DecaySpline(float density);
    // Where a decay from `value` at `velocity` a second ends.
    float DecayTarget(DecayPtr decay, float value, float velocity);

    // What a spec does with a number, without running it (TargetBasedAnimation).
    std::int64_t AnimDurationMillis(anim::SpecPtr spec, float from, float to, float velocity = 0);
    float AnimValueAt(anim::SpecPtr spec, std::int64_t atMillis, float from, float to, float velocity = 0);
    float AnimVelocityAt(anim::SpecPtr spec, std::int64_t atMillis, float from, float to, float velocity = 0);
    // The system's animation speed: 1, or 0 when people turned animations off.
    float AnimationDurationScale();

    // --- Values that are told where to go (Animatable) ---------------------------------------------

    enum class AnimationEnd : std::uint8_t { Finished, Interrupted, BoundReached };
    // Reading Value runs what reads it (content, layout, drawing) again as it moves. A new animation takes
    // over from the running one at its speed.
    class FloatAnimatable {
    public:
        explicit FloatAnimatable(float initial) : m_A(initial) {}
        float Value() const { return m_A.Float(); }
        float Velocity() const { return m_A.Velocity()[0]; }
        float TargetValue() const { return m_A.Target()[0]; }
        bool IsRunning() const { return m_A.IsRunning(); }
        void SnapTo(float value) { m_A.SnapTo(value); }
        void Stop() { m_A.Stop(); }
        // Not past these; an animation that reaches one ends there.
        void SetBounds(std::optional<float> lower, std::optional<float> upper);
        rt::Task<AnimationEnd> AnimateTo(float target, anim::SpecPtr spec = nullptr);
        // From a speed of its own, as a finger's when it lets go.
        rt::Task<AnimationEnd> Fling(float target, float initialVelocity, anim::SpecPtr spec = nullptr);
        rt::Task<AnimationEnd> AnimateDecay(float initialVelocity, DecayPtr decay = nullptr);
    private:
        anim::Animatable m_A;
    };
    class OffsetAnimatable {
    public:
        explicit OffsetAnimatable(ui::Offset initial) : m_A(anim::Vec{ initial.x, initial.y }, 2) {}
        ui::Offset Value() const { return { m_A.Value()[0], m_A.Value()[1] }; }
        ui::Offset Velocity() const { return { m_A.Velocity()[0], m_A.Velocity()[1] }; }
        ui::Offset TargetValue() const { return { m_A.Target()[0], m_A.Target()[1] }; }
        bool IsRunning() const { return m_A.IsRunning(); }
        void SnapTo(ui::Offset value) { m_A.SnapTo(anim::Vec{ value.x, value.y }); }
        void Stop() { m_A.Stop(); }
        void SetBounds(std::optional<ui::Offset> lower, std::optional<ui::Offset> upper);
        rt::Task<AnimationEnd> AnimateTo(ui::Offset target, anim::SpecPtr spec = nullptr);
        rt::Task<AnimationEnd> Fling(ui::Offset target, ui::Offset initialVelocity, anim::SpecPtr spec = nullptr);
    private:
        anim::Animatable m_A;
    };
    class ColorAnimatable {
    public:
        explicit ColorAnimatable(ui::Color initial);
        ui::Color Value() const;
        ui::Color TargetValue() const;
        bool IsRunning() const { return m_A.IsRunning(); }
        void SnapTo(ui::Color value);
        void Stop() { m_A.Stop(); }
        rt::Task<AnimationEnd> AnimateTo(ui::Color target, anim::SpecPtr spec = nullptr);
    private:
        anim::Animatable m_A;
    };
    FloatAnimatable& RememberFloatAnimatable(float initial, rt::Key key = {});
    OffsetAnimatable& RememberOffsetAnimatable(ui::Offset initial, rt::Key key = {});
    ColorAnimatable& RememberColorAnimatable(ui::Color initial, rt::Key key = {});

    // A value that animates, to read where it is used: read in a layer's or a drawing's callback, only that
    // runs again each frame, not the content.
    class AnimatedNumber {
    public:
        float Value() const { return m_Read ? m_Read() : 0; }
        KILN_INTERNAL void Set(kiln::Function<float()> read) { m_Read = std::move(read); }
    private:
        kiln::Function<float()> m_Read;
    };
    class AnimatedTint {
    public:
        ui::Color Value() const { return m_Read ? m_Read() : ui::Color{}; }
        KILN_INTERNAL void Set(kiln::Function<ui::Color()> read) { m_Read = std::move(read); }
    private:
        kiln::Function<ui::Color()> m_Read;
    };
    AnimatedNumber& RememberAnimatedNumber(float target, anim::SpecPtr spec = nullptr, rt::Key key = {});
    AnimatedTint& RememberAnimatedTint(ui::Color target, anim::SpecPtr spec = nullptr, rt::Key key = {});

    // rememberInfiniteTransition: values that go on and on. The specs are AnimRepeated's with 0 iterations.
    // Its values may be read anywhere, best in a layer's or a drawing's callback.
    class RepeatingTransition {
    public:
        explicit RepeatingTransition(InfiniteTransition& t) : m_T(&t) {}
        float Number(float initial, float target, anim::SpecPtr spec) { return AnimateFloat(*m_T, initial, target, std::move(spec)); }
        ui::Color Tint(ui::Color initial, ui::Color target, anim::SpecPtr spec) { return AnimateColor(*m_T, initial, target, std::move(spec)); }
    private:
        InfiniteTransition* m_T;
    };
    RepeatingTransition& RememberRepeatingTransition(rt::Key key = {});

    // --- Transitions between states ----------------------------------------------------------------

    // updateTransition over states that are numbers (pages, an enum, 0 and 1): every value and content
    // on it moves together from state to state.
    class StateTransition {
    public:
        explicit StateTransition(Transition<std::uint64_t>& t) : m_T(&t) {}
        std::int64_t CurrentState() const { return std::int64_t(m_T->CurrentState()); }
        std::int64_t TargetState() const { return std::int64_t(m_T->TargetState()); }
        // What a deferred transition waits to go to.
        std::optional<std::int64_t> PendingTargetState() const;
        bool IsRunning() const { return m_T->IsRunning(); }
        KILN_INTERNAL Transition<std::uint64_t>& Get() const { return *m_T; }
    private:
        Transition<std::uint64_t>* m_T;
    };
    StateTransition& RememberStateTransition(std::int64_t target, rt::Key key = {});

    // SeekableTransitionState: a transition moved by hand, as by the predictive back gesture.
    class SeekableStates {
    public:
        explicit SeekableStates(std::int64_t initial) : m_S(std::uint64_t(initial)) {}
        std::int64_t CurrentState() const { return std::int64_t(m_S.CurrentState()); }
        std::int64_t TargetState() const { return std::int64_t(m_S.TargetState()); }
        float Fraction() const { return m_S.Fraction(); }
        rt::Task<> SnapTo(std::int64_t target) { return m_S.SnapTo(std::uint64_t(target)); }
        // 0 to 1 of the way to `target`.
        rt::Task<> SeekTo(float fraction, std::int64_t target);
        rt::Task<> AnimateTo(std::int64_t target, anim::SpecPtr spec = nullptr) { return m_S.AnimateTo(std::uint64_t(target), std::move(spec)); }
        KILN_INTERNAL SeekableTransitionState<std::uint64_t>& Get() { return m_S; }
    private:
        SeekableTransitionState<std::uint64_t> m_S;
    };
    SeekableStates& RememberSeekableStates(std::int64_t initial, rt::Key key = {});
    StateTransition& RememberSeekableTransition(SeekableStates& states, rt::Key key = {});

    // DeferredTransitionState: Defer composes the next content and lets it be moved by hand; AnimateTo
    // starts the animations from there.
    class DeferredStates {
    public:
        explicit DeferredStates(std::int64_t initial) : m_S(std::uint64_t(initial)) {}
        std::int64_t CurrentState() const { return std::int64_t(m_S.CurrentState()); }
        std::int64_t TargetState() const { return std::int64_t(m_S.TargetState()); }
        std::optional<std::int64_t> PendingTargetState() const;
        void Defer(std::int64_t target) { m_S.Defer(std::uint64_t(target)); }
        void AnimateTo(std::int64_t target) { m_S.AnimateTo(std::uint64_t(target)); }
        KILN_INTERNAL DeferredTransitionState<std::uint64_t>& Get() { return m_S; }
    private:
        DeferredTransitionState<std::uint64_t> m_S;
    };
    DeferredStates& RememberDeferredStates(std::int64_t initial, rt::Key key = {});
    StateTransition& RememberDeferredStateTransition(DeferredStates& states, rt::Key key = {});

    // createChildTransition: its state is made from the parent's.
    StateTransition& RememberChildTransition(StateTransition& parent, kiln::Function<std::int64_t(std::int64_t)> state, rt::Key key = {});

    // A value for each state, on the transition's clock. `spec` (from, to) says how it moves; none: a spring.
    using StateSpec = kiln::Function<anim::SpecPtr(std::int64_t, std::int64_t)>;
    float TransitionFloat(StateTransition& transition, kiln::Function<float(std::int64_t)> value, StateSpec spec = {}, rt::Key key = {});
    ui::Dp TransitionDp(StateTransition& transition, kiln::Function<ui::Dp(std::int64_t)> value, StateSpec spec = {}, rt::Key key = {});
    int TransitionInt(StateTransition& transition, kiln::Function<int(std::int64_t)> value, StateSpec spec = {}, rt::Key key = {});
    ui::Color TransitionColor(StateTransition& transition, kiln::Function<ui::Color(std::int64_t)> value, StateSpec spec = {}, rt::Key key = {});
    ui::Offset TransitionOffset(StateTransition& transition, kiln::Function<ui::Offset(std::int64_t)> value, StateSpec spec = {}, rt::Key key = {});
    ui::Size TransitionSize(StateTransition& transition, kiln::Function<ui::Size(std::int64_t)> value, StateSpec spec = {}, rt::Key key = {});
    ui::Rect TransitionRect(StateTransition& transition, kiln::Function<ui::Rect(std::int64_t)> value, StateSpec spec = {}, rt::Key key = {});
    ui::IntOffset TransitionIntOffset(StateTransition& transition, kiln::Function<ui::IntOffset(std::int64_t)> value, StateSpec spec = {}, rt::Key key = {});
    ui::IntSize TransitionIntSize(StateTransition& transition, kiln::Function<ui::IntSize(std::int64_t)> value, StateSpec spec = {}, rt::Key key = {});
    AnimatedNumber& RememberTransitionNumber(StateTransition& transition, kiln::Function<float(std::int64_t)> value, StateSpec spec = {}, rt::Key key = {});
    AnimatedTint& RememberTransitionTint(StateTransition& transition, kiln::Function<ui::Color(std::int64_t)> value, StateSpec spec = {}, rt::Key key = {});

    // A value on the transition's clock that is asked for while measuring, placing or drawing: what it is in
    // each state may depend on what is only known there. One of them moves one kind of value.
    class TransitionValue : public LongLived {
    public:
        KILN_INTERNAL explicit TransitionValue(DeferredAnimation<std::uint64_t>& a) : m_A(&a) {}
        float Number(kiln::Function<float(std::int64_t)> value, StateSpec spec = {});
        ui::Offset Position(kiln::Function<ui::Offset(std::int64_t)> value, StateSpec spec = {});
        ui::IntSize Dimensions(kiln::Function<ui::IntSize(std::int64_t)> value, StateSpec spec = {});
        ui::Rect Bounds(kiln::Function<ui::Rect(std::int64_t)> value, StateSpec spec = {});
        KILN_INTERNAL void Set(DeferredAnimation<std::uint64_t>& a) { m_A = &a; }
    private:
        DeferredAnimation<std::uint64_t>* m_A;
    };
    TransitionValue& RememberTransitionValue(StateTransition& transition, rt::Key key = {});

    // Content on a transition: shown in some states (AnimatedVisibility), one for each state
    // (AnimatedContent), or faded from one to the next (Crossfade). States with one contentKey are one content.
    void TransitionVisibility(StateTransition& transition, kiln::Function<bool(std::int64_t)> visible, const Modifier& modifier, kiln::Function<void()> content,
                              EnterTransition enter = FadeIn() + ExpandIn(), ExitTransition exit = ShrinkOut() + FadeOut(), rt::Key key = {});
    void TransitionContent(StateTransition& transition, const Modifier& modifier, kiln::Function<void(std::int64_t)> content,
                           kiln::Function<ContentTransform(AnimatedContentTransitionScope&)> transitionSpec = {}, Alignment contentAlignment = Alignment::TopStart(),
                           kiln::Function<std::int64_t(std::int64_t)> contentKey = {}, rt::Key key = {});
    void TransitionCrossfade(StateTransition& transition, const Modifier& modifier, kiln::Function<void(std::int64_t)> content, anim::SpecPtr spec = anim::Tween(),
                             kiln::Function<std::int64_t(std::int64_t)> contentKey = {}, rt::Key key = {});
    // What moves content by hand while a deferred transition waits (RememberDeferredStateTransition). The
    // velocities (px a second) and the progress of shared elements are handed to the animations after it.
    struct TransformByHand {
        kiln::Function<void(TransformScope&, IntSize)> block;
        kiln::Function<ui::Offset()> offsetVelocity;
        kiln::Function<float()> sharedElementProgress;
        bool veilMatchesParentSize = false;
    };
    void DeferredTransitionVisibility(StateTransition& transition, kiln::Function<bool(std::int64_t)> visible, const Modifier& modifier, kiln::Function<void()> content,
                                      TransformByHand byHand = {}, EnterTransition enter = FadeIn() + ExpandIn(), ExitTransition exit = ShrinkOut() + FadeOut(),
                                      rt::Key key = {});
    void DeferredTransitionContent(StateTransition& transition, const Modifier& modifier, kiln::Function<void(std::int64_t)> content,
                                   TransformByHand leaving = {}, TransformByHand entering = {},
                                   kiln::Function<ContentTransform(AnimatedContentTransitionScope&)> transitionSpec = {}, Alignment contentAlignment = Alignment::TopStart(),
                                   kiln::Function<std::int64_t(std::int64_t)> contentKey = {}, rt::Key key = {});

    // --- Shared elements ---------------------------------------------------------------------------

    // Where elements are shared between contents that come and go (SharedTransitionLayout).
    // Good for as long as its content is there.
    class SharedArea : public LongLived {
    public:
        explicit SharedArea(SharedTransitionScope& scope) : m_S(&scope) {}
        bool IsTransitionActive() const { return m_S->IsTransitionActive(); }
        KILN_INTERNAL SharedTransitionScope& Get() const { return *m_S; }
    private:
        SharedTransitionScope* m_S;
    };
    void SharedTransitionArea(const Modifier& modifier, kiln::Function<void(SharedArea&)> content, rt::Key key = {});

    // One of the elements that share a name, to ask and tell something of: pass it with its options.
    class SharedContent : public LongLived {
    public:
        // The other one is there, and this one moves between them. Content that asks runs again when that changes.
        bool IsMatchFound() const { return m_S && m_S->IsMatchFound(); }
        // The speed it was let go with, px a second, for the way to the other one.
        void StartWithVelocity(ui::Offset velocity) { if (m_S) m_S->PrepareTransitionWithInitialVelocity(velocity); }
        KILN_INTERNAL void Set(std::shared_ptr<SharedContentState> s) { m_S = std::move(s); }
    private:
        std::shared_ptr<SharedContentState> m_S;
    };
    SharedContent& RememberSharedContent(rt::Key key = {});
    struct SharedElementOptions {
        kiln::Function<anim::SpecPtr(ui::Rect, ui::Rect)> boundsTransform;   // how it moves from the first to the second
        bool placeholderFollowsAnimation = false;   // its place in the layout takes the animated size
        bool renderInOverlay = true;                // above everything else in the area while it moves
        float zIndexInOverlay = 0;
        std::shared_ptr<const gfx::Shape> clipInOverlay;
        kiln::Function<bool()> enabled;             // shared only while it says so
        bool keepEnabledForOngoingAnimation = true;
        DeferredTransitionBehavior deferredTransitionBehavior = DeferredTransitionBehavior::FollowContainer;
        // Where to go when the target leaves while it moves: from its last bounds and the area's size.
        kiln::Function<ui::Rect(ui::Rect, ui::Size)> targetBoundsAfterRemoval;
        // Shown or not, when that is not up to an AnimatedVisibility or an AnimatedContent around it.
        std::optional<bool> visible;
        std::shared_ptr<SharedContent> content;
        // Its place in the layout while it moves, from the size it has and the one it is drawn at.
        kiln::Function<ui::IntSize(ui::IntSize size, ui::IntSize animated)> placeholderSize;
    };
    // The element named `shared` in each content: the same element, moving from one place to the other.
    // Inside AnimatedVisibility, AnimatedContent or their transition's, or with `visible`.
    Modifier SharedElement(Modifier m, SharedArea& area, rt::Key shared, SharedElementOptions options = {});
    // Bounds that move as one, with other content in each: it fades (enter, exit) as they move.
    Modifier SharedBounds(Modifier m, SharedArea& area, rt::Key shared, std::optional<EnterTransition> enter = std::nullopt, std::optional<ExitTransition> exit = std::nullopt,
                          std::optional<ResizeMode> resizeMode = std::nullopt, SharedElementOptions options = {});
    // Laid out at its size at the end, or where it will be, while the bounds around it move.
    Modifier SkipToLookaheadSize(Modifier m, SharedArea& area, kiln::Function<bool()> enabled = {});
    Modifier SkipToLookaheadPosition(Modifier m, SharedArea& area, kiln::Function<bool()> enabled = {});
    // Not shared, but drawn above the shared ones while they move.
    Modifier RenderInSharedOverlay(Modifier m, SharedArea& area, float zIndex = 0, kiln::Function<bool()> enabled = {});
    // animateBounds: moves to where the layout puts it, and to its size, instead of jumping.
    Modifier AnimateBoundsIn(Modifier m, SharedArea& area, Modifier inner = {}, kiln::Function<anim::SpecPtr(ui::Rect, ui::Rect)> boundsTransform = {},
                             bool animateMotionFrameOfReference = false);

}
