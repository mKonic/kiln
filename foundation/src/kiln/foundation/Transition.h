#pragma once

// Transition (animation-core Transition.kt): a state machine from currentState to targetState
// whose child animations (AnimateFloat / AnimateColor / AnimateValue) run together on one clock.
// A new target gives every child of that transition a new animation from its current value and
// velocity; a child interrupted mid-flight with a non-spring spec continues with the default
// spring (interruptionSpec). Mid-flight, the clock keeps running and a new animation starts
// delayed by the current play time (Transition.kt's delayed(spec, playTimeNanos)), so it starts
// at the frame it was composed in and the other children carry on undisturbed.
// InfiniteTransition runs repeatable specs on a free clock.

#include "kiln/animation/Animatable.h"
#include <kiln/Function.h>
#include "kiln/foundation/Animate.h"
#include "kiln/foundation/MutatorMutex.h"
#include "kiln/animation/Spec.h"
#include "kiln/runtime/Composition.h"
#include "kiln/runtime/State.h"
#include "kiln/runtime/Task.h"
#include "kiln/ui/ColorSpace.h"
#include "kiln/ui/Geometry.h"

#include <algorithm>
#include <any>
#include <string>
#include <string_view>
#include <functional>
#include <optional>
#include <memory>
#include <vector>

namespace kiln::foundation {

    class TransitionBase;

    // The type-erased part: children (Transition.TransitionAnimationState) and the clock. A child
    // transition's animations live in its parent's core.
    class TransitionCore {
    public:
        // SeekableTransitionState.SeekingAnimationState: a 0..1 progress, by `spec` or linear over
        // the duration when it has none.
        struct SeekingAnimation {
            std::int64_t progressNanos = 0;
            anim::SpecPtr spec;
            bool isComplete = false;
            float value = 0, start = 0;
            std::optional<float> initialVelocity;
            // The transition's total duration (when made, for initial value animations).
            std::int64_t durationNanos = 0;
            // The spec's duration (or the linear part of durationNanos).
            std::int64_t animationSpecDuration = 0;
        };
        // resetSnapValue: a fraction (>= 0) or one of these.
        static constexpr float NoReset = -1, ResetNoSnap = -2, ResetAnimationSnap = -3,
                               ResetAnimationSnapCurrent = -4, ResetAnimationSnapTarget = -5;

        // One animation of the transition (TargetBasedAnimation with mutable ends).
        struct Animation {
            anim::SpecPtr spec;
            anim::Vec initial{}, target{}, velocity{};
            int dims = 1;
            std::int64_t Duration() const { return spec->DurationNanos(initial, target, velocity, dims); }
            bool IsFinished(std::int64_t t) const { return t >= Duration(); }
            anim::Vec Value(std::int64_t t) const { return IsFinished(t) ? target : spec->ValueAt(t, initial, target, velocity, dims); }
            anim::Vec Velocity(std::int64_t t) const {
                return IsFinished(t) ? spec->EndVelocity(initial, target, velocity, dims) : spec->VelocityAt(t, initial, target, velocity, dims);
            }
        };

        struct Child {
            rt::State<anim::Vec, rt::NeverEqual> value;
            // The converter's round trip when T does not hold every vector (Int truncates,
            // IntOffset rounds): upstream holds the value as T, so what restarts from it does too.
            kiln::Function<anim::Vec(const anim::Vec&)> roundTrip;
            anim::Vec AsHeld(const anim::Vec& v) const { return roundTrip ? roundTrip(v) : v; }
            void Set(const anim::Vec& v) { value.Set(AsHeld(v)); }
            anim::Vec targetValue{}, velocity{};
            anim::SpecPtr spec;   // animationSpec: the segment's
            int dims = 1;
            Animation animation;
            bool finished = true;
            float resetSnapValue = NoReset;
            // When the target state changed but not the target value, the initial value
            // animation alone moves the value.
            bool useOnlyInitialValue = false;
            bool seeking = false;
            std::shared_ptr<SeekingAnimation> initialValueState;
            std::optional<Animation> initialValueAnimation;
            // The owning transition's segment the animation was made for.
            std::uint64_t segment = 0;
            // TransitionAnimationState.label, the transition it belongs to, and its value as its
            // type (for Transition.animations).
            std::string label;
            const TransitionBase* owner = nullptr;
            kiln::Function<std::any(const anim::Vec&)> box;
            Child(anim::Vec v, int d, std::uint64_t seg = 0);
            std::int64_t DurationNanos() const { return animation.Duration(); }
        };

        // updateTargetValue(targetValue, animationSpec, forcedInitialValue, forcedInitialVelocity):
        // true when the child took a new animation.
        bool UpdateTargetValue(Child& c, const anim::Vec& target, anim::SpecPtr spec, std::optional<anim::Vec> forcedInitial = std::nullopt,
                               std::optional<anim::Vec> forcedVelocity = std::nullopt);
        void Add(Child* c) { m_Children.push_back(c); DurationChanged(); }
        void Remove(Child* c) { if (std::erase(m_Children, c)) DurationChanged(); }
        void ObserveDuration() const { m_DurationVersion.Get(); }

        // Starts a new segment. From rest the clock restarts; mid-flight it keeps running (the
        // children retarget with a delay). A seekable transition's play time is its state's.
        void Begin();
        // Running on the clock with a start frame latched.
        bool InFlight() const { return m_Running.Peek() && m_StartNanos >= 0 && !m_Seeking; }
        // One frame of the clock: true while anything still runs.
        bool Step(std::int64_t frameNanos);
        // onFrame(scaledPlayTimeNanos, scaleToEnd): pulses the running children.
        bool OnFrame(std::int64_t playTime, bool scaleToEnd);
        // SeekableTransitionState's hooks (Transition.seekAnimations and friends).
        void SeekAnimations(std::int64_t playTime);
        void SetInitialAnimations(const std::shared_ptr<SeekingAnimation>& state);
        void ResetAnimationFraction(float fraction);
        void ClearInitialAnimations();
        void UpdateInitialValues();
        // onTransitionEnd: play time 0, not running.
        void OnTransitionEnd();
        // Transition.isSeeking (tooling: setPlaytimeAfterInitialAndTargetStateEstablished): the
        // clock stops and the play time is set by hand; animations run from the segment's
        // initial value to its target, re-seeked when one changes.
        void ToolSeek(std::int64_t playTime);
        bool ToolSeeking() const { return m_ToolSeeking; }
        std::int64_t LastSeekedNanos() const { return m_LastSeeked; }
        // updateInitialAndTargetValue: while tool seeking.
        void UpdateInitialAndTargetValue(Child& c, const anim::Vec& initial, const anim::Vec& target, anim::SpecPtr spec);
        const std::vector<Child*>& Children() const { return m_Children; }
        std::int64_t TotalDurationNanos() const;
        void SetPlayTime(std::int64_t t) { m_PlayTime = t; }
        // A seekable transition: no clock of its own.
        void SetSeeking(bool s) { m_Seeking = s; }
        bool Running() const { return m_Running.Peek(); }
        bool RunningObserved() const { return m_Running.Get(); }
        std::int64_t PlayTimeNanos() const { return m_PlayTime; }
        std::uint64_t Generation() const { return m_Generation.Get(); }

    private:
        static void OnPlayTimeChanged(Child& c, std::int64_t playTime, bool scaleToEnd);
        static void SeekTo(Child& c, std::int64_t playTime);
        void UpdateInitialValue(Child& c);
        void UpdateAnimation(Child& c, const anim::Vec& initial, bool interrupted);
        static void ResetAnimationValue(Child& c, float fraction);
        static void SetInitialValueAnimation(Child& c, const std::shared_ptr<SeekingAnimation>& state);
        // The duration depends on the animations and their endpoints, not the play time.
        void DurationChanged() { m_DurationVersion.Set(m_DurationVersion.Peek() + 1); }
        rt::State<std::uint64_t> m_DurationVersion{ 0 };
        std::vector<Child*> m_Children;
        std::int64_t m_StartNanos = -1, m_PlayTime = 0, m_LastSeeked = 0;
        bool m_Seeking = false, m_ToolSeeking = false;
        rt::State<bool> m_Running{ false };
        rt::State<std::uint64_t> m_Generation{ 0 };
    };

    rt::Task<> RunTransition(TransitionCore& core);

    // MutableTransitionState: lets a transition start somewhere other than its target (enter
    // animations on first composition).
    template<typename S>
    class MutableTransitionState {
    public:
        explicit MutableTransitionState(S initial) : m_Current(initial), m_Target(initial) {}
        S CurrentState() const { return m_Current.Get(); }
        S TargetState() const { return m_Target.Get(); }
        void SetTargetState(S s) { m_Target.Set(std::move(s)); }
        bool IsIdle() const { return m_Current.Get() == m_Target.Get() && !m_Running; }
        // internal
        rt::State<S> m_Current, m_Target;
        bool m_Running = false;
    };

    // DeferredTransitionState: Defer holds a new target as pending (the transition keeps its
    // target, so its content can be moved by hand, e.g. by a predictive back gesture) until
    // AnimateTo starts the automatic transition, to that state or another.
    template<typename S>
    class DeferredTransitionState {
    public:
        explicit DeferredTransitionState(S initial) : m_Current(initial), m_Target(initial) {}
        S CurrentState() const { return m_Current.Get(); }
        S TargetState() const { return m_Target.Get(); }
        std::optional<S> PendingTargetState() const { return m_Pending.Get(); }
        void Defer(S target) {
            std::optional<S> next;
            if (!(m_Target.Peek() == target)) next = std::move(target);
            if (!(m_Pending.Peek() == next)) m_Pending.Set(std::move(next));
        }
        void AnimateTo(S target) {
            if (m_Pending.Peek()) m_Pending.Set(std::nullopt);
            if (!(m_Target.Peek() == target)) m_Target.Set(std::move(target));
        }
        // internal
        rt::State<S> m_Current, m_Target;
        rt::State<std::optional<S>> m_Pending{ std::nullopt };
    };

    // What every Transition<S> shares: its label, its animations (Transition.animations, each
    // TransitionAnimationState's label and value), its child transitions and its timing.
    class TransitionBase {
    public:
        virtual ~TransitionBase() = default;
        std::string label;
        struct AnimationState {
            const TransitionCore::Child* child = nullptr;
            const std::string& Label() const { return child->label; }
            // The value as its type (float, ui::Color, ui::IntOffset, ...).
            // Reading it subscribes the reader (the value is a State).
            std::any Value() const { return child->box ? child->box(child->value.Get()) : std::any(child->value.Get()); }
            template<typename T> T ValueAs() const { return std::any_cast<T>(Value()); }
            std::int64_t DurationNanos() const { return child->DurationNanos(); }
        };
        std::vector<AnimationState> Animations() const {
            std::vector<AnimationState> out;
            for (const TransitionCore::Child* c : CoreRef().Children()) if (c->owner == this) out.push_back({ c });
            return out;
        }
        // The first animation whose label contains `part` (tests and tools).
        std::optional<AnimationState> AnimationLabelled(std::string_view part) const {
            for (const AnimationState& a : Animations()) if (a.Label().find(part) != std::string::npos) return a;
            return std::nullopt;
        }
        const std::vector<TransitionBase*>& Transitions() const { return m_Transitions; }
        // totalDurationNanos: the longest of its animations and child transitions.
        std::int64_t TotalDurationNanos() const {
            CoreRef().ObserveDuration();
            std::int64_t d = 0;
            for (const AnimationState& a : Animations()) d = std::max(d, a.DurationNanos());
            for (const TransitionBase* t : m_Transitions) d = std::max(d, t->TotalDurationNanos());
            return d;
        }
        std::int64_t PlayTimeNanos() const { return CoreRef().PlayTimeNanos(); }
        bool IsSeeking() const { return CoreRef().ToolSeeking(); }
        // onTransitionEnd: currentState becomes targetState, in its child transitions too.
        virtual void Finish() = 0;
        virtual bool TargetReached() const = 0;
        // A deferred transition (RememberDeferredTransition), or a child of one.
        virtual bool DeferredBase() const { return false; }
        // The DeferredTransition itself (no parent), not a transition derived from it.
        bool IsDeferredRoot() const { return DeferredBase() && !m_ParentTransition; }
        // A child transition whose animations belong to its parent (AnimatedVisibility's
        // EnterExitTransition): it reaches its target with the parent.
        bool followsParent = false;
        // onFrame's child pass: a child transition whose own animations and child transitions
        // have all finished reaches its target in that frame, before its parent does.
        void SettleFinishedChildren() {
            for (TransitionBase* t : std::vector<TransitionBase*>(m_Transitions)) {
                if (t->TargetReached()) continue;
                t->SettleFinishedChildren();
                if (!t->followsParent && t->AllFinished()) t->Finish();
            }
        }
        // The transition this one is a child of (createChildTransition), if any.
        const TransitionBase* ParentTransition() const { return m_ParentTransition; }
        // internal (createChildTransition)
        void AddTransition(TransitionBase* t) { m_Transitions.push_back(t); t->m_ParentTransition = this; }
        void RemoveTransition(TransitionBase* t) { std::erase(m_Transitions, t); if (t->m_ParentTransition == this) t->m_ParentTransition = nullptr; }

    protected:
        // An EnterExitTransition follows its parent: it cannot settle independently, but
        // both its animations and its own children (notably shared bounds) keep it alive.
        bool AllFinished() const {
            for (const auto* c : CoreRef().Children()) if (c->owner == this && !c->finished) return false;
            for (const auto* t : m_Transitions)
                if (t->followsParent ? !t->AllFinished() : !t->TargetReached()) return false;
            return true;
        }
        virtual const TransitionCore& CoreRef() const = 0;
        std::vector<TransitionBase*> m_Transitions;
        const TransitionBase* m_ParentTransition = nullptr;
    };

    template<typename S>
    class Transition : public TransitionBase {
    public:
        struct Segment {
            S initialState, targetState;
            bool IsTransitioningTo(const S& from, const S& to) const { return initialState == from && targetState == to; }
        };
        explicit Transition(S initial) : m_Current(initial), m_Segment(initial) {}
        Transition(const Transition&) = delete;
        Transition& operator=(const Transition&) = delete;

        S CurrentState() const { return m_Current.Get(); }
        S TargetState() const { return CurrentSegment().targetState; }
        // The initial state only seeds an animation outside tooling seeks. Finishing the
        // animation must not recompose its creator just to repeat that initialization.
        S InitialAnimationState() const { return IsSeeking() ? CurrentState() : m_Current.Peek(); }
        // Set while a deferred phase holds a new target (DeferredTransitionState, or a child of
        // such a transition).
        std::optional<S> PendingTargetState() const { return m_Pending.Get(); }
        bool IsDeferred() const { return m_Deferred; }
        bool DeferredBase() const override { return m_Deferred; }
        // A reference sees the segment settle in place; copy it for a point-in-time value.
        const Segment& CurrentSegment() const { return m_Segment.Get(); }
        bool IsRunning() const { return Core().RunningObserved(); }
        // A child transition runs its animations on its parent's clock.
        TransitionCore& Core() { return m_Parent ? *m_Parent : m_Core; }
        const TransitionCore& Core() const { return m_Parent ? *m_Parent : m_Core; }

        // createChildTransition: no clock of its own. Seeking, both states follow the parent's
        // (setPlaytimeAfterInitialAndTargetStateEstablished); otherwise only the target does
        // (updateTarget: on a change, currentState becomes the previous target) and the child
        // reaches it in a frame of its parent (or with it). `current` (the parent's current
        // state, transformed) is used only while the parent is not running, when nothing would
        // move the child.
        void AttachToParent(TransitionCore& parent) { m_Parent = &parent; }
        void SetStates(const S& current, const S& target, bool seeking) {
            const bool parentRunning = m_Parent && m_Parent->Running();
            if (seeking || !parentRunning) {
                SetCurrent(current);
                if (!(target == m_Segment.value.targetState)) m_Segment.Start(current, target);
            } else if (!(target == m_Segment.value.targetState)) {
                StartSegment(target);
            }
        }

        // Called by UpdateTransition each composition. The segment runs from the previous target
        // (currentState follows it, as upstream's updateTarget).
        void UpdateTarget(const S& target) {
            if (target == m_Segment.value.targetState) return;
            StartSegment(target);
            m_Core.Begin();
        }
        // Bumped when the target changes: every child animation is remade for the new segment.
        std::uint64_t SegmentId() const { return m_Segment.Version(); }
        bool TargetReached() const override { return m_Current.Peek() == m_Segment.value.targetState; }
        void Finish() override {
            SetCurrent(m_Segment.value.targetState);
            for (TransitionBase* child : std::vector<TransitionBase*>(m_Transitions)) child->Finish();
        }
        // Settle without notifying segment readers or restarting child animations.
        void SetCurrent(const S& s) {
            if (m_Current.Peek() == s) return;
            m_Current.Set(s);
            m_Segment.value.initialState = s;
        }

        // setPlaytimeAfterInitialAndTargetStateEstablished (tooling): stops the clock and shows
        // the segment initial -> target at playTimeNanos (child transitions included).
        void SetPlaytimeAfterInitialAndTargetStateEstablished(const S& initial, const S& target, std::int64_t playTimeNanos) {
            if (!Core().ToolSeeking() || !(m_Current.Peek() == initial) || !(m_Segment.value.targetState == target)) {
                SetCurrent(initial);
                m_Segment.Start(initial, target);
            }
            Core().ToolSeek(playTimeNanos);
        }

        // updatePendingTarget: a deferred phase that ends going back to the current state starts
        // from the pending state, so hand-moved content animates back (or settles at once).
        void UpdatePendingTarget(std::optional<S> value, rt::State<S>* stateCurrent = nullptr) {
            const std::optional<S> previous = m_Pending.Peek();
            const bool cleared = previous && !value && TargetReached();
            if (!(previous == value)) m_Pending.Set(value);
            if (cleared) {
                m_Current.Set(*previous);
                if (stateCurrent) stateCurrent->Set(*previous);
                m_Segment.Start(*previous, m_Segment.value.targetState);
                Core().Begin();
            }
        }
        void MarkDeferred() { m_Deferred = true; }

    protected:
        const TransitionCore& CoreRef() const override { return Core(); }

    private:
        struct SegmentState : rt::StateObject {
            explicit SegmentState(const S& initial) : value{ initial, initial } {}
            const Segment& Get() const { RecordRead(); return value; }
            void Start(const S& from, const S& to) {
                RequireWritable();
                value = { from, to };
                RecordWrite();
            }
            Segment value;
        };
        void StartSegment(const S& target) {
            m_Current.Set(m_Segment.value.targetState);
            m_Segment.Start(m_Current.Peek(), target);
        }
        rt::State<S> m_Current;
        SegmentState m_Segment;
        rt::State<std::optional<S>> m_Pending{ std::nullopt };
        bool m_Deferred = false;
        TransitionCore m_Core;
        TransitionCore* m_Parent = nullptr;
    };

    namespace detail {
        // onStep: after each frame that leaves the transition running (its child pass).
        rt::Task<> DriveTransition(TransitionCore& core, kiln::Function<void()> onFinished, kiln::Function<void()> onStep = {});
    }

    // updateTransition(targetState)
    template<typename S>
    Transition<S>& UpdateTransition(const S& target, rt::Key key = {}, std::string_view label = {}) {
        auto& c = rt::Composition::Here();
        auto& t = c.RememberNew<Transition<S>>({}, key, target);
        if (t.label != label) t.label = label;
        if (!t.IsSeeking()) t.UpdateTarget(target);
        auto* tp = &t;
        c.LaunchedEffect(rt::Keys(t.Core().Generation()), [tp] {
            return detail::DriveTransition(tp->Core(), [tp] { tp->Finish(); }, [tp] { tp->SettleFinishedChildren(); });
        }, key);
        return t;
    }

    // updateTransition(transitionState): follows the state object's target.
    template<typename S>
    Transition<S>& UpdateTransition(MutableTransitionState<S>& state, rt::Key key = {}, std::string_view label = {}) {
        auto& c = rt::Composition::Here();
        auto& t = c.RememberNew<Transition<S>>(rt::Keys(&state), key, state.m_Current.Peek());
        if (t.label != label) t.label = label;
        if (!t.IsSeeking()) t.UpdateTarget(state.TargetState());
        if (!(state.m_Current.Peek() == t.CurrentSegment().initialState)) state.m_Current.Set(t.CurrentSegment().initialState);
        auto* tp = &t;
        auto* sp = &state;
        sp->m_Running = t.Core().Running();
        c.LaunchedEffect(rt::Keys(tp, t.Core().Generation()), [tp, sp] {
            return detail::DriveTransition(tp->Core(), [tp, sp] {
                tp->Finish();
                sp->m_Running = false;
                sp->m_Current.Set(tp->TargetState());
            }, [tp] { tp->SettleFinishedChildren(); });
        }, key);
        return t;
    }

    // rememberDeferredTransition(transitionState): follows the state's target and pending target.
    template<typename S>
    Transition<S>& RememberDeferredTransition(DeferredTransitionState<S>& state, rt::Key key = {}) {
        auto& c = rt::Composition::Here();
        auto& t = c.RememberNew<Transition<S>>(rt::Keys(&state), key, state.m_Current.Peek());
        t.MarkDeferred();
        t.UpdateTarget(state.TargetState());
        if (!(state.m_Current.Peek() == t.CurrentSegment().initialState)) state.m_Current.Set(t.CurrentSegment().initialState);
        t.UpdatePendingTarget(state.PendingTargetState(), &state.m_Current);
        auto* tp = &t;
        auto* sp = &state;
        c.LaunchedEffect(rt::Keys(tp, t.Core().Generation()), [tp, sp] {
            return detail::DriveTransition(tp->Core(), [tp, sp] {
                tp->Finish();
                if (!(sp->m_Current.Peek() == tp->TargetState())) sp->m_Current.Set(tp->TargetState());
            }, [tp] { tp->SettleFinishedChildren(); });
        }, key);
        return t;
    }

    namespace detail {
        // A float child's and an Oklab colour child's value as their type.
        inline kiln::Function<std::any(const anim::Vec&)> BoxFloat() { return [](const anim::Vec& v) { return std::any(v[0]); }; }
        inline kiln::Function<std::any(const anim::Vec&)> BoxColor() {
            return [](const anim::Vec& v) { return std::any(ui::FromOklab({ v[0], v[1], v[2], v[3] })); };
        }

        // Retargets `child` to `target` (or restarts it from a new forced value).
        template<typename S>
        void UpdateChildTarget(Transition<S>& t, TransitionCore::Child& child, const anim::Vec& target,
                               const kiln::Function<anim::SpecPtr(const typename Transition<S>::Segment&)>& specFor,
                               std::optional<anim::Vec> forcedInitial, std::optional<anim::Vec> forcedVelocity) {
            // updateTarget's resetAnimation: a new segment remakes every animation of the transition.
            if (child.segment != t.SegmentId() && child.resetSnapValue == TransitionCore::NoReset) child.resetSnapValue = TransitionCore::ResetNoSnap;
            child.segment = t.SegmentId();
            t.Core().UpdateTargetValue(child, target, specFor ? specFor(t.CurrentSegment()) : anim::Spring(), forcedInitial, forcedVelocity);
        }

        // A child animation of `t` towards valueOf(target) with specFor(segment).
        // forcedInitial: restart from this value (with forcedVelocity) when it is new or the target
        // changes (DeferredAnimation.animate's forcedInitialValue).
        // The transition that lists the animations made while set (AnimatedEnterExit's are its
        // EnterExitTransition child's, as upstream creates them on that child, while running on
        // the parent's clock).
        const TransitionBase*& AnimationOwnerOverride();
        struct ScopedAnimationOwner {
            const TransitionBase* previous;
            explicit ScopedAnimationOwner(const TransitionBase* owner) : previous(AnimationOwnerOverride()) { AnimationOwnerOverride() = owner; }
            ~ScopedAnimationOwner() { Release(); }
            void Release() { AnimationOwnerOverride() = previous; }
            ScopedAnimationOwner(const ScopedAnimationOwner&) = delete;
            ScopedAnimationOwner& operator=(const ScopedAnimationOwner&) = delete;
        };
        // AnimateChildRef: the child animation itself, its value not read here (a State).
        template<typename S>
        TransitionCore::Child& AnimateChildRef(Transition<S>& t, int dims, const kiln::Function<anim::Vec(const S&)>& valueOf,
                                               const kiln::Function<anim::SpecPtr(const typename Transition<S>::Segment&)>& specFor, rt::Key key,
                                               std::optional<anim::Vec> forcedInitial = std::nullopt, std::optional<anim::Vec> forcedVelocity = std::nullopt,
                                               const kiln::Function<anim::Vec(const anim::Vec&)>* roundTrip = nullptr,
                                               std::string_view label = {}, const kiln::Function<std::any(const anim::Vec&)>* box = nullptr) {
            auto& c = rt::Composition::Here();
            const anim::Vec initial = valueOf(t.InitialAnimationState());
            auto& child = c.RememberNew<TransitionCore::Child>(rt::Keys(&t), key, initial, dims, t.SegmentId());
            if (roundTrip && !child.roundTrip) child.roundTrip = *roundTrip;
            child.owner = AnimationOwnerOverride() ? AnimationOwnerOverride() : &t;
            if (child.label != label) child.label = label;
            if (box && !child.box) child.box = *box;
            auto* core = &t.Core();
            auto* cp = &child;
            c.DisposableEffect(rt::Keys(core, cp), [core, cp] {
                core->Add(cp);
                return kiln::Function<void()>([core, cp] { core->Remove(cp); });
            }, key);
            const anim::Vec target = valueOf(t.TargetState());
            if (t.IsSeeking()) {
                // Seeking: from the segment's initial value (updateInitialAndTargetValue).
                child.segment = t.SegmentId();
                t.Core().UpdateInitialAndTargetValue(child, initial, target, specFor ? specFor(t.CurrentSegment()) : anim::Spring());
            } else {
                UpdateChildTarget(t, child, target, specFor, forcedInitial, forcedVelocity);
            }
            return child;
        }

        template<typename S>
        const anim::Vec& AnimateChild(Transition<S>& t, int dims, const kiln::Function<anim::Vec(const S&)>& valueOf,
                                      const kiln::Function<anim::SpecPtr(const typename Transition<S>::Segment&)>& specFor, rt::Key key,
                                      std::optional<anim::Vec> forcedInitial = std::nullopt, std::optional<anim::Vec> forcedVelocity = std::nullopt,
                                      std::string_view label = {}, const kiln::Function<std::any(const anim::Vec&)>* box = nullptr) {
            return AnimateChildRef<S>(t, dims, valueOf, specFor, key, forcedInitial, forcedVelocity, nullptr, label, box).value.Get();
        }

    }

    // Transition.animateFloat / animateColor as State: the animation's value read where Value()
    // is called (a layout or draw lambda, a child scope), so the caller's scope does not
    // recompose on each frame. Valid while the call that made it stays composed.
    struct AnimatedFloat {
        const TransitionCore::Child* child = nullptr;
        float Value() const { return child->value.Get()[0]; }
        float operator()() const { return Value(); }
    };
    struct AnimatedColor {
        const TransitionCore::Child* child = nullptr;
        ui::Color Value() const {
            const anim::Vec& v = child->value.Get();
            return ui::FromOklab({ v[0], v[1], v[2], v[3] });
        }
        ui::Color operator()() const { return Value(); }
    };

    // Transition.createDeferredAnimation: an animation of the transition whose target is only
    // known later (in measure or placement). Animate starts it on its first call and retargets
    // it after; recompositions of the transition keep it following the last valueOf.
    template<typename S>
    class DeferredAnimation {
    public:
        using SpecFor = kiln::Function<anim::SpecPtr(const typename Transition<S>::Segment&)>;
        using ValueOf = kiln::Function<anim::Vec(const S&)>;
        DeferredAnimation(Transition<S>& t, int dims) : m_Transition(&t), m_Dims(dims) {}
        ~DeferredAnimation() { Detach(); }
        // Leaves the transition's clock (its composition left; see CreateDeferredAnimation).
        void Detach() {
            if (m_Child && m_Core) m_Core->Remove(m_Child.get());
            m_Core = nullptr;
            m_Child.reset();
            if (m_HasData.Peek()) m_HasData.Set(false);
        }
        DeferredAnimation(const DeferredAnimation&) = delete;
        DeferredAnimation& operator=(const DeferredAnimation&) = delete;

        // animate(transitionSpec, forcedInitialValue, forcedInitialVelocity, targetValueByState).
        const anim::Vec& Animate(SpecFor specFor, ValueOf valueOf, std::optional<anim::Vec> forcedInitial = std::nullopt,
                                 std::optional<anim::Vec> forcedVelocity = std::nullopt) {
            Set(std::move(specFor), std::move(valueOf), forcedInitial, forcedVelocity);
            return m_Child->value.Get();
        }
        // animate, its value not read here: for a measure whose placement alone follows it.
        void Set(SpecFor specFor, ValueOf valueOf, std::optional<anim::Vec> forcedInitial = std::nullopt,
                 std::optional<anim::Vec> forcedVelocity = std::nullopt) {
            m_SpecFor = std::move(specFor);
            m_ValueOf = std::move(valueOf);
            if (!m_Child) {
                m_Child = std::make_unique<TransitionCore::Child>(m_ValueOf(m_Transition->CurrentState()), m_Dims, m_Transition->SegmentId());
                m_Child->owner = owner ? owner : m_Transition;
                m_Child->label = label;
                m_Child->roundTrip = roundTrip;
                m_Core = &m_Transition->Core();
                m_Core->Add(m_Child.get());
                m_HasData.Set(true);
            }
            Update(forcedInitial, forcedVelocity);
        }
        // The value now (null before the first Animate).
        const anim::Vec* Value() const { return m_HasData.Get() ? &m_Child->value.Get() : nullptr; }
        // updateAnimationStates on a recomposition of the transition.
        void Update(std::optional<anim::Vec> forcedInitial = std::nullopt, std::optional<anim::Vec> forcedVelocity = std::nullopt) {
            if (!m_Child || !m_ValueOf) return;
            m_Child->owner = owner ? owner : m_Transition;
            if (m_Transition->IsSeeking()) {
                m_Child->segment = m_Transition->SegmentId();
                m_Transition->Core().UpdateInitialAndTargetValue(*m_Child, m_ValueOf(m_Transition->CurrentState()), m_ValueOf(m_Transition->TargetState()),
                                                                 m_SpecFor ? m_SpecFor(m_Transition->CurrentSegment()) : anim::Spring());
                return;
            }
            detail::UpdateChildTarget(*m_Transition, *m_Child, m_ValueOf(m_Transition->TargetState()), m_SpecFor, forcedInitial, forcedVelocity);
        }
        void Rebind(Transition<S>& t) { m_Transition = &t; }
        // Its name in Transition.animations, the transition it is listed under (null: its own), and
        // its value as its type holds it (an IntOffset rounds). Set before the first Animate.
        std::string label = "DeferredAnimation";
        const TransitionBase* owner = nullptr;
        kiln::Function<anim::Vec(const anim::Vec&)> roundTrip;

    private:
        Transition<S>* m_Transition;
        int m_Dims;
        std::unique_ptr<TransitionCore::Child> m_Child;
        TransitionCore* m_Core = nullptr;
        SpecFor m_SpecFor;
        ValueOf m_ValueOf;
        rt::State<bool> m_HasData{ false };
    };

    template<typename S>
    DeferredAnimation<S>& CreateDeferredAnimation(Transition<S>& t, int dims = 4, rt::Key key = {}) {
        auto& c = rt::Composition::Here();
        auto& a = c.Remember<std::shared_ptr<DeferredAnimation<S>>>([&] { return std::make_shared<DeferredAnimation<S>>(t, dims); }, rt::Keys(reinterpret_cast<std::uintptr_t>(&t)), key);
        a->Rebind(t);
        a->Update();
        // Leave the clock while the transition is still there (the slots may outlive it).
        std::weak_ptr<DeferredAnimation<S>> w = a;
        c.DisposableEffect(rt::Keys(reinterpret_cast<std::uintptr_t>(a.get())), [w] {
            return kiln::Function<void()>([w] { if (auto p = w.lock()) p->Detach(); });
        }, key);
        return *a;
    }

    using SegmentSpec = kiln::Function<anim::SpecPtr()>;

    // Transition.createChildTransition(transformToChildState): a transition over a derived
    // state. Its animations are part of the parent's: they share its clock (or its seeking) and
    // count towards its running state and duration.
    template<typename T, typename S>
    Transition<T>& CreateChildTransition(Transition<S>& parent, kiln::Function<T(const S&)> transform, rt::Key key = {},
                                         std::string_view label = "ChildTransition") {
        auto& c = rt::Composition::Here();
        const T initial = transform(parent.InitialAnimationState());
        auto& child = c.RememberNew<Transition<T>>(rt::Keys(&parent), key, initial);
        if (parent.label.empty()) child.label = label;
        else child.label = (parent.label + " > ").append(label);
        child.AttachToParent(parent.Core());
        TransitionBase* pp = &parent;
        TransitionBase* cp = &child;
        c.DisposableEffect(rt::Keys(reinterpret_cast<std::uintptr_t>(pp), reinterpret_cast<std::uintptr_t>(cp)), [pp, cp] {
            pp->AddTransition(cp);
            return kiln::Function<void()>([pp, cp] { pp->RemoveTransition(cp); });
        }, key);
        child.SetStates(initial, transform(parent.TargetState()), parent.IsSeeking());
        const std::optional<S> pending = parent.PendingTargetState();
        child.UpdatePendingTarget(pending ? std::optional<T>(transform(*pending)) : std::nullopt);
        if (parent.IsDeferred()) child.MarkDeferred();
        return child;
    }

    namespace detail {
        // T holds only some vectors (whole numbers): the child keeps its value as T would.
        template<typename T> constexpr bool HoldsWholeNumbers = std::is_integral_v<T> || std::is_same_v<T, ui::IntOffset> || std::is_same_v<T, ui::IntSize>;
        template<typename T, typename S>
        TransitionCore::Child& AnimateValueRef(Transition<S>& t, const VectorConverter<T>& converter, const kiln::Function<T(const S&)>& valueOf,
                                               const kiln::Function<anim::SpecPtr(const typename Transition<S>::Segment&)>& spec, rt::Key key,
                                               std::string_view label) {
            const kiln::Function<anim::Vec(const S&)> toVector = [&](const S& s) { return converter.toVector(valueOf(s)); };
            const kiln::Function<std::any(const anim::Vec&)> box = [converter](const anim::Vec& v) { return std::any(converter.fromVector(v)); };
            if constexpr (HoldsWholeNumbers<T>) {
                const kiln::Function<anim::Vec(const anim::Vec&)> roundTrip = [converter](const anim::Vec& v) { return converter.toVector(converter.fromVector(v)); };
                return AnimateChildRef<S>(t, converter.dims, toVector, spec, key, std::nullopt, std::nullopt, &roundTrip, label, &box);
            } else {
                return AnimateChildRef<S>(t, converter.dims, toVector, spec, key, std::nullopt, std::nullopt, nullptr, label, &box);
            }
        }
    }

    // Transition.animateValue(typeConverter, transitionSpec, targetValueByState)
    template<typename T, typename S>
    T AnimateValue(Transition<S>& t, const VectorConverter<T>& converter, kiln::Function<T(const S&)> valueOf,
                   kiln::Function<anim::SpecPtr(const typename Transition<S>::Segment&)> spec = {}, rt::Key key = {},
                   std::string_view label = "ValueAnimation") {
        return converter.fromVector(detail::AnimateValueRef<T, S>(t, converter, valueOf, spec, key, label).value.Get());
    }
    // ... as State: read where Value() is called (draw, layout), not by the calling scope.
    template<typename T>
    struct AnimatedValue {
        const TransitionCore::Child* child = nullptr;
        VectorConverter<T> converter;
        T Value() const { return converter.fromVector(child->value.Get()); }
        T operator()() const { return Value(); }
    };
    template<typename T, typename S>
    AnimatedValue<T> AnimateValueState(Transition<S>& t, const VectorConverter<T>& converter, kiln::Function<T(const S&)> valueOf,
                                       kiln::Function<anim::SpecPtr(const typename Transition<S>::Segment&)> spec = {}, rt::Key key = {},
                                       std::string_view label = "ValueAnimation") {
        return { &detail::AnimateValueRef<T, S>(t, converter, valueOf, spec, key, label), converter };
    }
    template<typename S>
    ui::Dp AnimateDp(Transition<S>& t, kiln::Function<ui::Dp(const S&)> valueOf,
                     kiln::Function<anim::SpecPtr(const typename Transition<S>::Segment&)> spec = {}, rt::Key key = {}, std::string_view label = "DpAnimation") {
        return AnimateValue<ui::Dp, S>(t, converters::Dp(), std::move(valueOf), std::move(spec), key, label);
    }
    template<typename S>
    ui::Offset AnimateOffset(Transition<S>& t, kiln::Function<ui::Offset(const S&)> valueOf,
                             kiln::Function<anim::SpecPtr(const typename Transition<S>::Segment&)> spec = {}, rt::Key key = {}, std::string_view label = "OffsetAnimation") {
        return AnimateValue<ui::Offset, S>(t, converters::Offset(), std::move(valueOf), std::move(spec), key, label);
    }
    template<typename S>
    ui::Size AnimateSize(Transition<S>& t, kiln::Function<ui::Size(const S&)> valueOf,
                         kiln::Function<anim::SpecPtr(const typename Transition<S>::Segment&)> spec = {}, rt::Key key = {}, std::string_view label = "SizeAnimation") {
        return AnimateValue<ui::Size, S>(t, converters::Size(), std::move(valueOf), std::move(spec), key, label);
    }
    template<typename S>
    ui::Rect AnimateRect(Transition<S>& t, kiln::Function<ui::Rect(const S&)> valueOf,
                         kiln::Function<anim::SpecPtr(const typename Transition<S>::Segment&)> spec = {}, rt::Key key = {}, std::string_view label = "RectAnimation") {
        return AnimateValue<ui::Rect, S>(t, converters::Rect(), std::move(valueOf), std::move(spec), key, label);
    }
    template<typename S>
    int AnimateInt(Transition<S>& t, kiln::Function<int(const S&)> valueOf,
                   kiln::Function<anim::SpecPtr(const typename Transition<S>::Segment&)> spec = {}, rt::Key key = {}, std::string_view label = "IntAnimation") {
        return AnimateValue<int, S>(t, converters::Int(), std::move(valueOf), std::move(spec), key, label);
    }
    template<typename S>
    ui::IntOffset AnimateIntOffset(Transition<S>& t, kiln::Function<ui::IntOffset(const S&)> valueOf,
                                   kiln::Function<anim::SpecPtr(const typename Transition<S>::Segment&)> spec = {}, rt::Key key = {}, std::string_view label = "IntOffsetAnimation") {
        return AnimateValue<ui::IntOffset, S>(t, converters::IntOffset(), std::move(valueOf), std::move(spec), key, label);
    }
    template<typename S>
    ui::IntSize AnimateIntSize(Transition<S>& t, kiln::Function<ui::IntSize(const S&)> valueOf,
                               kiln::Function<anim::SpecPtr(const typename Transition<S>::Segment&)> spec = {}, rt::Key key = {}, std::string_view label = "IntSizeAnimation") {
        return AnimateValue<ui::IntSize, S>(t, converters::IntSize(), std::move(valueOf), std::move(spec), key, label);
    }

    // forcedInitial / forcedVelocity: see detail::AnimateChild.
    template<typename S>
    float AnimateFloat(Transition<S>& t, kiln::Function<float(const S&)> valueOf,
                       kiln::Function<anim::SpecPtr(const typename Transition<S>::Segment&)> spec = {}, rt::Key key = {},
                       std::optional<anim::Vec> forcedInitial = std::nullopt, std::optional<anim::Vec> forcedVelocity = std::nullopt,
                       std::string_view label = "FloatAnimation") {
        const kiln::Function<std::any(const anim::Vec&)> box = detail::BoxFloat();
        return detail::AnimateChild<S>(t, 1, [&](const S& s) { return anim::Vec{ valueOf(s), 0, 0, 0 }; }, spec, key, forcedInitial, forcedVelocity, label, &box)[0];
    }

    template<typename S>
    AnimatedFloat AnimateFloatState(Transition<S>& t, kiln::Function<float(const S&)> valueOf,
                                    kiln::Function<anim::SpecPtr(const typename Transition<S>::Segment&)> spec = {}, rt::Key key = {},
                                    std::string_view label = "FloatAnimation") {
        const kiln::Function<std::any(const anim::Vec&)> box = detail::BoxFloat();
        return { &detail::AnimateChildRef<S>(t, 1, [&](const S& s) { return anim::Vec{ valueOf(s), 0, 0, 0 }; }, spec, key, std::nullopt, std::nullopt, nullptr, label, &box) };
    }
    template<typename S>
    AnimatedColor AnimateColorState(Transition<S>& t, kiln::Function<ui::Color(const S&)> valueOf,
                                    kiln::Function<anim::SpecPtr(const typename Transition<S>::Segment&)> spec = {}, rt::Key key = {},
                                    std::string_view label = "ColorAnimation") {
        const kiln::Function<std::any(const anim::Vec&)> box = detail::BoxColor();
        return { &detail::AnimateChildRef<S>(t, 4, [&](const S& s) {
            const auto lab = ui::ToOklab(valueOf(s));
            return anim::Vec{ lab[0], lab[1], lab[2], lab[3] };
        }, spec, key, std::nullopt, std::nullopt, nullptr, label, &box) };
    }

    // Colours interpolate in Oklab (ColorVectorConverter).
    template<typename S>
    ui::Color AnimateColor(Transition<S>& t, kiln::Function<ui::Color(const S&)> valueOf,
                           kiln::Function<anim::SpecPtr(const typename Transition<S>::Segment&)> spec = {}, rt::Key key = {},
                           std::string_view label = "ColorAnimation") {
        const kiln::Function<std::any(const anim::Vec&)> box = detail::BoxColor();
        const anim::Vec v = detail::AnimateChild<S>(t, 4, [&](const S& s) {
            const auto lab = ui::ToOklab(valueOf(s));
            return anim::Vec{ lab[0], lab[1], lab[2], lab[3] };
        }, spec, key, std::nullopt, std::nullopt, label, &box);
        return ui::FromOklab({ v[0], v[1], v[2], v[3] });
    }

    // SeekableTransitionState (Transition.kt): a transition moved by hand. SeekTo sets the
    // progress (`Fraction`, of the total duration) towards a target; AnimateTo runs it to the end
    // on the clock (linearly over the remaining duration, or with a 0..1 spec); SnapTo jumps.
    // Changing the target mid-way animates the values' starting points (initial value
    // animations) to the former target while the progress keeps following the caller. One
    // mutation at a time: a new one cancels the caller of the running one (its whole job).
    template<typename S>
    class SeekableTransitionState {
    public:
        explicit SeekableTransitionState(S initial) : m_Current(initial), m_Target(initial), m_ComposedTarget(initial) {}
        SeekableTransitionState(const SeekableTransitionState&) = delete;
        SeekableTransitionState& operator=(const SeekableTransitionState&) = delete;
        S CurrentState() const { return m_Current.Get(); }
        S TargetState() const { return m_Target.Get(); }
        // 0..1 towards TargetState(); 0 when CurrentState() is TargetState().
        float Fraction() const { return m_Fraction.Get(); }

        // snapTo(targetState): current and target become `target`, every value rests there, no
        // animation runs.
        rt::Task<> SnapTo(S target) {
            if (!m_Transition) co_return;
            if (m_Current.Peek() == target && m_Target.Peek() == target) co_return;   // nothing to change
            Hold hold(&m_Mutex, co_await Mutate());
            EndAllAnimations();
            m_LastFrame = Unspecified;
            m_FirstFrameAfterComposition = false;
            m_Fraction.Set(0);
            const float reset = target == m_Current.Peek() ? TransitionCore::ResetAnimationSnapCurrent
                              : target == m_Target.Peek()  ? TransitionCore::ResetAnimationSnapTarget
                                                           : TransitionCore::ResetAnimationSnap;
            UpdateTarget(target);
            Core().SetPlayTime(0);
            SetTarget(target);
            SetCurrent(target);
            Core().ResetAnimationFraction(reset);
            // The values changed completely: wait for the composition to have them.
            if (reset == TransitionCore::ResetAnimationSnap) co_await WaitForCompositionAfterTargetStateChange();
            Core().OnTransitionEnd();
        }

        // seekTo(fraction, targetState): to a new target, the current state becomes the former
        // target and the values' starting points animate there; returns once they arrived and the
        // fraction is applied. To the same target it only stops an animation and moves the
        // fraction. Throws std::invalid_argument outside 0..1.
        rt::Task<> SeekTo(float fraction, std::optional<S> target = std::nullopt) {
            if (!(fraction >= 0 && fraction <= 1)) throw std::invalid_argument("Expecting fraction between 0 and 1");
            if (!m_Transition) co_return;
            const S newTarget = target ? *target : m_Target.Peek();
            const S oldTarget = m_Target.Peek();
            Hold hold(&m_Mutex, co_await Mutate());
            if (!(newTarget == oldTarget)) {
                MoveAnimationToInitialState();
            } else {
                m_CurrentAnimation.reset();
                if (m_Current.Peek() == newTarget) co_return;   // nothing to seek between
            }
            if (!(newTarget == oldTarget)) {
                // A new target and fraction.
                UpdateTarget(newTarget);
                Core().SetPlayTime(0);
                SetTarget(newTarget);
                Core().ResetAnimationFraction(fraction);
            }
            m_Fraction.Set(fraction);
            rt::Job animations;
            std::shared_ptr<Joined> joined;
            if (!m_InitialValueAnimations.empty()) {
                joined = std::make_shared<Joined>();
                animations = rt::Launch(*m_Dispatcher, [](SeekableTransitionState* s, std::shared_ptr<Joined> j) -> rt::Task<> {
                    co_await s->RunAnimations();
                    j->Complete();
                }(this, joined));
            } else {
                m_LastFrame = Unspecified;
                m_FirstFrameAfterComposition = false;
            }
            co_await WaitForCompositionAfterTargetStateChange();
            SeekToFraction();
            if (joined) co_await Join{ joined.get() };   // coroutineScope: the launched animations too
        }

        // animateTo(targetState, animationSpec): to the target from where it is, linearly over
        // the remaining duration or with `spec` (a 0..1 spec); a running animation hands over
        // its velocity.
        rt::Task<> AnimateTo(std::optional<S> target = std::nullopt, anim::SpecPtr spec = nullptr) {
            if (!m_Transition) co_return;
            const S newTarget = target ? *target : m_Target.Peek();
            Hold hold(&m_Mutex, co_await Mutate());
            const S oldTarget = m_Target.Peek();
            if (!(newTarget == oldTarget)) {
                MoveAnimationToInitialState();
                m_Fraction.Set(0);
                UpdateTarget(newTarget);
                Core().SetPlayTime(0);
                SetCurrent(oldTarget);
                SetTarget(newTarget);
            }
            if (!(newTarget == m_ComposedTarget)) {
                const bool wasRunning = m_LastFrame != Unspecified;
                co_await DoOneFrame();   // a frame for the composition, not skipped while waiting
                co_await WaitForCompositionAfterTargetStateChange();
                // The time spent composing and laying out the new target doesn't move the
                // animation by more than a frame.
                if (!wasRunning) m_FirstFrameAfterComposition = true;
            }
            if (!(m_Current.Peek() == newTarget)) {
                if (m_Fraction.Peek() < 1) {
                    auto running = m_CurrentAnimation;
                    if (!running || spec != running->spec) {
                        // A running animation changed: it hands over its velocity.
                        float oldVelocity = 0;
                        if (running && running->spec) {
                            oldVelocity = running->spec->VelocityAt(running->progressNanos, { running->start }, { 1 },
                                                                     { running->initialVelocity.value_or(0) }, 1)[0];
                        } else if (running && running->progressNanos != 0) {
                            const double seconds = double(running->durationNanos) / 1e9;
                            oldVelocity = seconds <= 0 ? 0 : float(1.0 / seconds);
                        }
                        auto animation = running ? running : std::make_shared<TransitionCore::SeekingAnimation>();
                        animation->spec = spec;
                        animation->isComplete = false;
                        animation->value = m_Fraction.Peek();
                        animation->start = m_Fraction.Peek();
                        animation->durationNanos = m_TotalDurationNanos;
                        animation->progressNanos = 0;
                        animation->initialVelocity = oldVelocity;
                        animation->animationSpecDuration = spec ? spec->DurationNanos({ animation->start }, { 1 }, { oldVelocity }, 1)
                                                                : std::llround(double(m_TotalDurationNanos) * (1.0 - double(m_Fraction.Peek())));
                        m_CurrentAnimation = animation;
                    }
                }
                co_await RunAnimations();
                SetCurrent(newTarget);
                m_Fraction.Set(0);
                Core().OnTransitionEnd();
                co_await WaitForComposition();
            }
        }

        // --- internal: the transition's side (rememberTransition) ---
        void TransitionConfigured(Transition<S>& t, rt::Dispatcher& d) {
            if (m_Transition && m_Transition != &t)
                throw std::logic_error("A SeekableTransitionState has been used in different Transitions");
            m_Transition = &t;
            m_Dispatcher = &d;
            t.Core().SetSeeking(true);
        }
        void TransitionRemoved() { m_Transition = nullptr; m_DurationWatch.Unsubscribe(); }
        // LaunchedEffect(currentState, targetState): the composition caught up with
        // `composedTarget`. A later target is still being composed: its waiter keeps waiting.
        void Composed(const S& composedTarget) {
            CheckTotalDuration();
            if (!(composedTarget == m_Target.Peek())) return;
            m_ComposedTarget = m_Target.Peek();
            if (m_Waiter) {
                auto h = std::exchange(m_Waiter, {});
                auto job = m_WaiterJob.lock();
                m_WaiterJob.reset();
                if (!job || job->cancelled) return;
                job->unregister = nullptr;
                m_WaitResult = m_Target.Peek();
                rt::ResumeJob(job, h);
            }
        }
        // onTotalDurationChanged, and observeTotalDuration for the next change: animations also
        // come and change in layout (slides).
        void CheckTotalDuration() {
            const std::int64_t previous = m_TotalDurationNanos;
            m_TotalDurationNanos = 0;
            if (m_Transition)
                rt::Observation::Track(m_DurationWatch, [this] {
                    Core().ObserveDuration();
                    m_TotalDurationNanos = Core().TotalDurationNanos();
                });
            if (previous == m_TotalDurationNanos) return;
            if (auto animation = m_CurrentAnimation) {
                if (animation->progressNanos > m_TotalDurationNanos) {
                    EndAllAnimations();
                } else {
                    animation->durationNanos = m_TotalDurationNanos;
                    if (!animation->spec) animation->animationSpecDuration = std::llround((1.0 - double(animation->start)) * double(m_TotalDurationNanos));
                }
            } else if (m_TotalDurationNanos != 0) {
                // seekTo() with a fraction: follow it (a running animation moves it by itself).
                SeekToFraction();
            }
        }
        std::uint64_t StateVersion() const { return m_Version.Get(); }

    private:
        static constexpr std::int64_t Unspecified = std::numeric_limits<std::int64_t>::min();
        static constexpr std::int64_t MaxFirstFrameDeltaNanos = 16'666'667;
        TransitionCore& Core() { return m_Transition->Core(); }

        void SetCurrent(const S& s) { if (!(m_Current.Peek() == s)) { m_Current.Set(s); m_Version.Set(m_Version.Peek() + 1); } m_Transition->SetCurrent(s); }
        void SetTarget(const S& s) { if (!(m_Target.Peek() == s)) { m_Target.Set(s); m_Version.Set(m_Version.Peek() + 1); } }
        struct DurationWatch final : rt::Subscriber {
            explicit DurationWatch(SeekableTransitionState& s) : state(s) {}
            void OnStateChanged() override { state.CheckTotalDuration(); }
            SeekableTransitionState& state;
        };
        // transition.updateTarget: the current state becomes the former target.
        void UpdateTarget(const S& s) {
            m_Transition->UpdateTarget(s);
            const S current = m_Transition->CurrentState();
            if (!(m_Current.Peek() == current)) { m_Current.Set(current); m_Version.Set(m_Version.Peek() + 1); }
        }

        // mutatorMutex.mutate: holds the mutex, cancelling the job of the running mutation.
        struct Hold {
            MutatorMutex* mutex = nullptr;
            std::uint64_t token = 0;
            Hold() = default;
            Hold(MutatorMutex* m, std::uint64_t t) : mutex(m), token(t) {}
            Hold(const Hold&) = delete;
            Hold& operator=(const Hold&) = delete;
            ~Hold() { if (mutex) mutex->Release(token); }
        };
        rt::Task<std::uint64_t> Mutate() {
            std::weak_ptr<rt::JobState> self = co_await rt::ThisJob{};
            co_return m_Mutex.Acquire(MutatePriority::Default, [self] { if (auto j = self.lock()) rt::CancelJob(j); });
        }

        // A launched child job's completion, awaited (coroutineScope's join).
        struct Joined {
            bool done = false;
            std::coroutine_handle<> waiter;
            std::weak_ptr<rt::JobState> job;
            void Complete() {
                done = true;
                if (!waiter) return;
                auto h = std::exchange(waiter, {});
                auto j = job.lock();
                if (!j || j->cancelled) return;
                j->unregister = nullptr;
                // Resumed from the child's own frame: hand it to the dispatcher.
                j->dispatcher->Post([j, h] { if (!j->cancelled) rt::ResumeJob(j, h); });
            }
        };
        struct Join {
            Joined* joined;
            bool await_ready() const noexcept { return joined->done; }
            template<typename P> void await_suspend(std::coroutine_handle<P> h) {
                auto job = rt::detail::JobOf(h);
                joined->waiter = h;
                joined->job = job;
                Joined* j = joined;
                job->unregister = [j] { j->waiter = {}; j->job.reset(); };
            }
            void await_resume() const noexcept {}
        };

        struct CompositionWait {
            SeekableTransitionState* s;
            bool await_ready() const noexcept { return false; }
            template<typename P> void await_suspend(std::coroutine_handle<P> h) {
                auto job = rt::detail::JobOf(h);
                s->m_Waiter = h;
                s->m_WaiterJob = job;
                SeekableTransitionState* self = s;
                job->unregister = [self] { self->m_Waiter = {}; self->m_WaiterJob.reset(); };
            }
            S await_resume() const { return *s->m_WaitResult; }
        };
        // Composed with a different target than expected: this mutation is cancelled.
        rt::Task<> CancelSelf() {
            m_LastFrame = Unspecified;
            auto self = co_await rt::ThisJob{};
            rt::CancelJob(self);
            co_await rt::AwaitCancellation{};
        }
        rt::Task<> WaitForCompositionAfterTargetStateChange() {
            const S expected = m_Target.Peek();
            if (expected == m_ComposedTarget) co_return;
            const S state = co_await CompositionWait{ this };
            if (!(state == expected)) co_await CancelSelf();
        }
        rt::Task<> WaitForComposition() {
            const S expected = m_Target.Peek();
            const S state = co_await CompositionWait{ this };
            if (!(state == expected)) co_await CancelSelf();
        }

        void MoveAnimationToInitialState() {
            std::shared_ptr<TransitionCore::SeekingAnimation> animation = m_CurrentAnimation;
            if (!animation && !(m_TotalDurationNanos <= 0 || m_Fraction.Peek() == 1 || m_Current.Peek() == m_Target.Peek())) {
                animation = std::make_shared<TransitionCore::SeekingAnimation>();
                animation->value = m_Fraction.Peek();
                animation->durationNanos = m_TotalDurationNanos;
                animation->animationSpecDuration = std::llround(double(m_TotalDurationNanos) * (1.0 - double(m_Fraction.Peek())));
                animation->start = m_Fraction.Peek();
            }
            if (animation) {
                animation->durationNanos = m_TotalDurationNanos;
                m_InitialValueAnimations.push_back(animation);
                Core().SetInitialAnimations(animation);
            }
            m_CurrentAnimation.reset();
        }

        void EndAllAnimations() {
            if (m_Transition) Core().ClearInitialAnimations();
            m_InitialValueAnimations.clear();
            if (m_CurrentAnimation) {
                m_CurrentAnimation.reset();
                m_Fraction.Set(1);
                SeekToFraction();
            }
        }

        void SeekToFraction() {
            if (!m_Transition) return;
            const double play = double(m_Fraction.Peek()) * double(Core().TotalDurationNanos());
            Core().SeekAnimations(std::isfinite(play) ? std::llround(play) : 0);
        }

        // The animation's value after `delta` more play time (no duration scale applied).
        static void Recalculate(TransitionCore::SeekingAnimation& a, std::int64_t delta) {
            const std::int64_t play = a.progressNanos + delta;
            a.progressNanos = play;
            const std::int64_t duration = a.animationSpecDuration;
            if (duration <= 0 || play >= duration) {
                a.value = 1;
                return;
            }
            const float v = a.spec ? a.spec->ValueAt(play, { a.start }, { 1 }, { a.initialVelocity.value_or(0) }, 1)[0]
                                   : a.start + (1 - a.start) * (float(play) / float(duration));
            a.value = std::isnan(v) ? 1.0f : std::clamp(v, 0.0f, 1.0f);
        }

        void AnimateOneFrameAt(std::int64_t frame) {
            CheckTotalDuration();
            // An unspecified last frame (or a clock going back) moves nothing.
            std::int64_t delta = m_LastFrame == Unspecified || frame == Unspecified ? 0 : frame - m_LastFrame;
            if (m_FirstFrameAfterComposition) {
                m_FirstFrameAfterComposition = false;
                delta = std::min(delta, MaxFirstFrameDeltaNanos);
            }
            m_LastFrame = frame;
            const float scale = m_DurationScale;
            const std::int64_t deltaPlay = scale <= 0 || std::isnan(scale) ? 0 : std::llround(double(delta) / double(scale));
            if (!m_InitialValueAnimations.empty()) {
                for (auto& a : m_InitialValueAnimations) {
                    // UpdateInitialValues marks the ones not done.
                    Recalculate(*a, deltaPlay);
                    a->isComplete = true;
                }
                Core().UpdateInitialValues();
                std::erase_if(m_InitialValueAnimations, [](const auto& a) { return a->isComplete; });
            }
            if (auto current = m_CurrentAnimation) {
                current->durationNanos = m_TotalDurationNanos;
                Recalculate(*current, deltaPlay);
                m_Fraction.Set(current->value);
                if (current->value == 1) m_CurrentAnimation.reset();   // all done
                SeekToFraction();
            }
        }
        // withFrameNanos: the frame's work runs in the frame (before its recomposition); the code
        // after it resumes through the dispatcher, after the recomposition, as in Compose.
        rt::Task<std::int64_t> FirstFrame() {
            m_LastFrame = co_await rt::NextFrame{};
            co_await rt::Yield{};
            co_return m_LastFrame;
        }
        rt::Task<> AnimateOneFrame() {
            const float scale = anim::DurationScale();
            if (scale <= 0 || std::isnan(scale)) {
                EndAllAnimations();
                co_return;
            }
            m_DurationScale = scale;
            const std::int64_t frame = co_await rt::NextFrame{};
            if (m_LastFrame == Unspecified) m_LastFrame = frame;
            else AnimateOneFrameAt(frame);
            co_await rt::Yield{};
        }
        rt::Task<> DoOneFrame() {
            if (m_LastFrame == Unspecified) co_await FirstFrame();
            else co_await AnimateOneFrame();
        }
        rt::Task<> RunAnimations() {
            if (m_InitialValueAnimations.empty() && !m_CurrentAnimation) co_return;
            const float scale = anim::DurationScale();
            if (scale <= 0 || std::isnan(scale)) {
                EndAllAnimations();
                m_LastFrame = Unspecified;
                m_FirstFrameAfterComposition = false;
                co_return;
            }
            if (m_LastFrame == Unspecified) co_await FirstFrame();   // the start time
            while (!m_InitialValueAnimations.empty() || m_CurrentAnimation) co_await AnimateOneFrame();
            m_LastFrame = Unspecified;
            m_FirstFrameAfterComposition = false;
        }

        rt::State<S> m_Current, m_Target;
        rt::State<std::uint64_t> m_Version{ 0 };
        S m_ComposedTarget;
        rt::State<float> m_Fraction{ 0 };
        Transition<S>* m_Transition = nullptr;
        rt::Dispatcher* m_Dispatcher = nullptr;
        std::int64_t m_TotalDurationNanos = 0;
        DurationWatch m_DurationWatch{ *this };
        MutatorMutex m_Mutex;
        std::int64_t m_LastFrame = Unspecified;
        // The next frame is the first after waiting for the new target's composition.
        bool m_FirstFrameAfterComposition = false;
        float m_DurationScale = 1;
        std::vector<std::shared_ptr<TransitionCore::SeekingAnimation>> m_InitialValueAnimations;
        std::shared_ptr<TransitionCore::SeekingAnimation> m_CurrentAnimation;
        std::coroutine_handle<> m_Waiter;
        std::weak_ptr<rt::JobState> m_WaiterJob;
        std::optional<S> m_WaitResult;
    };

    template<typename S>
    Transition<S>& UpdateTransition(SeekableTransitionState<S>& state, rt::Key key = {}) {
        auto& c = rt::Composition::Here();
        auto& t = c.RememberNew<Transition<S>>({}, key, state.CurrentState());
        state.TransitionConfigured(t, c.GetDispatcher());
        auto* sp = &state;
        auto* tp = &t;
        c.DisposableEffect(rt::Keys(reinterpret_cast<std::uintptr_t>(tp)), [sp, tp] {
            return kiln::Function<void()>([sp, tp] { tp->Core().OnTransitionEnd(); sp->TransitionRemoved(); });
        }, key);
        // The composition caught up with the state (and its children with their durations).
        // The target this composition saw: a newer one is left to its own composition.
        c.LaunchedEffect(rt::Keys(state.StateVersion()), [sp, composed = state.TargetState()]() -> rt::Task<> { sp->Composed(composed); co_return; }, key);
        c.SideEffect([sp] { sp->CheckTotalDuration(); });
        return t;
    }

    // --- InfiniteTransition --------------------------------------------------------------------

    class InfiniteTransition {
    public:
        rt::State<std::int64_t> playTime{ 0 };
    };
    rt::Task<> RunInfinite(InfiniteTransition& t);
    InfiniteTransition& RememberInfiniteTransition(rt::Key key = {});
    // animateFloat(initialValue, targetValue, infiniteRepeatable(...)): read during composition
    // or (better) layout/draw, where only that phase re-runs each frame.
    // No spec: a tween, repeated.
    float AnimateFloat(InfiniteTransition& t, float initial, float target, anim::SpecPtr infiniteSpec);
    ui::Color AnimateColor(InfiniteTransition& t, ui::Color initial, ui::Color target, anim::SpecPtr infiniteSpec);

}
