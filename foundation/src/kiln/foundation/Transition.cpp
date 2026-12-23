#include "kiln/foundation/Transition.h"
#include <kiln/Function.h>

#include "kiln/animation/Animation.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace kiln::foundation {
    namespace detail {
        const TransitionBase*& AnimationOwnerOverride() {
            thread_local const TransitionBase* owner = nullptr;
            return owner;
        }
    }


    TransitionCore::Child::Child(anim::Vec v, int d, std::uint64_t seg) : value(v), targetValue(v), spec(anim::Spring()), dims(d), segment(seg) {
        animation = { spec, v, v, {}, d };
    }

    namespace {
        // The interruption spec: the default spring (its visibility threshold the default).
        anim::SpecPtr InterruptionSpec() { static const anim::SpecPtr s = anim::Spring(); return s; }
    }

    void TransitionCore::UpdateAnimation(Child& c, const anim::Vec& initial, bool interrupted) {
        if (c.initialValueAnimation && c.initialValueAnimation->target == c.targetValue) {
            // The target value did not change: the initial value animation moves it.
            c.animation = { InterruptionSpec(), initial, initial, {}, c.dims };
            c.useOnlyInitialValue = true;
            return;
        }
        // When interrupted, the default spring unless the spec is one or brings its own
        // interruption spec; an interruption-aware spec is its animation spec otherwise.
        const auto* aware = dynamic_cast<const anim::InterruptionAwareSpec*>(c.spec.get());
        anim::SpecPtr withoutDelay;
        if (interrupted && !c.seeking) withoutDelay = anim::detail::IsSpringSpec(c.spec) ? c.spec : aware ? aware->interruptionSpec : InterruptionSpec();
        else withoutDelay = aware ? aware->animationSpec : c.spec;
        c.animation = { m_PlayTime <= 0 ? withoutDelay : anim::detail::Delayed(withoutDelay, m_PlayTime), initial, c.targetValue, c.velocity, c.dims };
        c.useOnlyInitialValue = false;
    }

    bool TransitionCore::UpdateTargetValue(Child& c, const anim::Vec& target, anim::SpecPtr spec, std::optional<anim::Vec> forcedInitial,
                                           std::optional<anim::Vec> forcedVelocity) {
        if (c.useOnlyInitialValue && c.initialValueAnimation && target == c.initialValueAnimation->target)
            return false;   // already animating to it through the initial value
        if (c.targetValue == target && c.resetSnapValue == NoReset && (!forcedInitial || *forcedInitial == c.animation.initial))
            return false;   // nothing to change: the animation continues
        c.targetValue = target;
        c.spec = spec ? std::move(spec) : anim::Spring();
        const anim::Vec initial = forcedInitial ? *forcedInitial : c.resetSnapValue == ResetAnimationSnap ? target : c.value.Peek();
        if (forcedInitial) {
            c.Set(initial);
            if (forcedVelocity) c.velocity = *forcedVelocity;
        }
        UpdateAnimation(c, initial, !c.finished && !forcedInitial);
        DurationChanged();
        c.finished = c.resetSnapValue == ResetAnimationSnap;
        // The target can change during a transition.
        if (c.resetSnapValue >= 0) c.Set(c.animation.Value(std::int64_t(double(c.animation.Duration()) * double(c.resetSnapValue))));
        else if (c.resetSnapValue == ResetAnimationSnap) c.Set(target);
        c.useOnlyInitialValue = false;
        c.resetSnapValue = NoReset;
        if (!m_Seeking && !InFlight()) Begin();   // from rest, the clock starts
        return true;
    }

    void TransitionCore::OnPlayTimeChanged(Child& c, std::int64_t playTime, bool scaleToEnd) {
        const std::int64_t t = scaleToEnd ? c.animation.Duration() : playTime;
        c.Set(c.animation.Value(t));
        c.velocity = c.animation.Velocity(t);
        if (c.animation.IsFinished(t)) c.finished = true;
    }

    void TransitionCore::SeekTo(Child& c, std::int64_t playTime) {
        if (c.resetSnapValue != NoReset) return;
        c.seeking = true;   // a seeking transition does not use the interruption spec
        if (c.animation.target == c.animation.initial) {
            // Likely interrupted with the initial value changing and the target not: the initial
            // value animation alone moves the value.
            c.Set(c.animation.target);
        } else {
            c.Set(c.animation.Value(playTime));
            c.velocity = c.animation.Velocity(playTime);
        }
    }

    void TransitionCore::UpdateInitialValue(Child& c) {
        if (!c.initialValueState || !c.initialValueAnimation) return;
        const SeekingAnimation& state = *c.initialValueState;
        const std::int64_t initialPlayTime = std::llround(double(state.durationNanos) * double(state.value));
        const anim::Vec initial = c.AsHeld(c.initialValueAnimation->Value(initialPlayTime));
        if (c.animation.initial != initial) DurationChanged();
        if (c.useOnlyInitialValue) c.animation.target = initial;
        c.animation.initial = initial;
        if (c.resetSnapValue == ResetNoSnap || c.useOnlyInitialValue) c.Set(initial);
        else SeekTo(c, m_PlayTime);
        if (initialPlayTime >= state.durationNanos) {
            c.initialValueState.reset();
            c.initialValueAnimation.reset();
        } else {
            c.initialValueState->isComplete = false;
        }
    }

    void TransitionCore::ResetAnimationValue(Child& c, float fraction) {
        if (fraction == ResetAnimationSnapCurrent || fraction == ResetAnimationSnapTarget) {
            if (c.initialValueAnimation) {
                c.animation.initial = c.initialValueAnimation->target;
                c.initialValueState.reset();
                c.initialValueAnimation.reset();
            }
            const anim::Vec v = fraction == ResetAnimationSnapCurrent ? c.animation.initial : c.animation.target;
            c.animation.initial = v;
            c.animation.target = v;
            c.Set(v);
        } else {
            c.resetSnapValue = fraction;
        }
    }

    void TransitionCore::SetInitialValueAnimation(Child& c, const std::shared_ptr<SeekingAnimation>& state) {
        if (!(c.animation.target == c.animation.initial)) {
            // Continue the animation from where it is towards its target.
            c.initialValueAnimation = c.animation;
            c.initialValueState = state;
        }
        c.animation = { InterruptionSpec(), c.value.Peek(), c.value.Peek(), {}, c.dims };
        c.useOnlyInitialValue = true;
    }

    void TransitionCore::ToolSeek(std::int64_t playTime) {
        m_StartNanos = -1;
        if (m_Running.Peek()) m_Running.Set(false);
        m_ToolSeeking = true;
        for (Child* c : std::vector<Child*>(m_Children)) SeekTo(*c, playTime);
        m_PlayTime = playTime;
        m_LastSeeked = playTime;
    }

    void TransitionCore::UpdateInitialAndTargetValue(Child& c, const anim::Vec& initial, const anim::Vec& target, anim::SpecPtr spec) {
        c.targetValue = target;
        c.spec = spec ? std::move(spec) : anim::Spring();
        c.resetSnapValue = NoReset;
        if (c.animation.initial == initial && c.animation.target == target) return;
        const auto* aware = dynamic_cast<const anim::InterruptionAwareSpec*>(c.spec.get());
        c.animation = { aware ? aware->animationSpec : c.spec, initial, target, {}, c.dims };
        DurationChanged();
        c.useOnlyInitialValue = false;
        c.finished = false;
        // onChildAnimationUpdated: every animation shows the seeked time again.
        for (Child* other : std::vector<Child*>(m_Children)) SeekTo(*other, m_LastSeeked);
    }

    void TransitionCore::Begin() {
        if (m_Seeking || m_ToolSeeking || InFlight()) return;   // seekable: its state moves the play time; mid-flight: keep the clock
        // Already started and waiting for its first frame: the running loop takes it (a second
        // start would relaunch the loop behind other frame callers).
        if (m_Running.Peek() && m_StartNanos < 0) return;
        m_StartNanos = -1;
        m_PlayTime = 0;
        if (!m_Running.Peek()) m_Running.Set(true);
        m_Generation.Set(m_Generation.Peek() + 1);
    }

    std::int64_t TransitionCore::TotalDurationNanos() const {
        std::int64_t d = 0;
        for (const Child* c : m_Children) d = std::max(d, c->DurationNanos());
        return d;
    }

    bool TransitionCore::OnFrame(std::int64_t playTime, bool scaleToEnd) {
        bool allFinished = true;
        for (Child* c : std::vector<Child*>(m_Children)) {
            if (!c->finished) OnPlayTimeChanged(*c, playTime, scaleToEnd);
            if (!c->finished) allFinished = false;
        }
        if (allFinished) OnTransitionEnd();
        return !allFinished;
    }

    void TransitionCore::OnTransitionEnd() {
        m_StartNanos = -1;
        m_PlayTime = 0;
        if (m_Running.Peek()) m_Running.Set(false);
    }

    bool TransitionCore::Step(std::int64_t frame) {
        if (m_StartNanos < 0) m_StartNanos = frame;   // onTransitionStart
        const float scale = anim::DurationScale();
        // Duration scale 0 (animations off): every animation ends now (scaleToEnd).
        const bool toEnd = scale <= 0 || std::isnan(scale);
        m_PlayTime = toEnd ? frame - m_StartNanos : std::int64_t(std::llround(double(frame - m_StartNanos) / scale));
        return OnFrame(m_PlayTime, toEnd);
    }

    void TransitionCore::SeekAnimations(std::int64_t playTime) {
        if (m_StartNanos < 0) { m_StartNanos = playTime; if (!m_Running.Peek()) m_Running.Set(true); }
        m_PlayTime = playTime;
        for (Child* c : std::vector<Child*>(m_Children)) SeekTo(*c, playTime);
    }

    void TransitionCore::SetInitialAnimations(const std::shared_ptr<SeekingAnimation>& state) {
        for (Child* c : std::vector<Child*>(m_Children)) SetInitialValueAnimation(*c, state);
        DurationChanged();
    }

    void TransitionCore::ResetAnimationFraction(float fraction) {
        for (Child* c : std::vector<Child*>(m_Children)) ResetAnimationValue(*c, fraction);
        if (fraction == ResetAnimationSnapCurrent || fraction == ResetAnimationSnapTarget) DurationChanged();
    }

    void TransitionCore::ClearInitialAnimations() {
        for (Child* c : m_Children) {
            c->initialValueAnimation.reset();
            c->initialValueState.reset();
            c->useOnlyInitialValue = false;
        }
    }

    void TransitionCore::UpdateInitialValues() {
        for (Child* c : std::vector<Child*>(m_Children)) UpdateInitialValue(*c);
    }

    namespace detail {
        rt::Task<> DriveTransition(TransitionCore& core, kiln::Function<void()> onFinished, kiln::Function<void()> onStep) {
            while (core.Running() && !core.ToolSeeking()) {
                const std::int64_t t = co_await rt::NextFrame();
                if (core.ToolSeeking()) co_return;   // tooling took over the play time
                if (!core.Step(t)) break;
                if (onStep) onStep();
            }
            if (!core.ToolSeeking()) onFinished();
        }
    }

    rt::Task<> RunInfinite(InfiniteTransition& t) {
        std::int64_t start = -1;
        for (;;) {
            const std::int64_t now = co_await anim::WithInfiniteAnimationFrameNanos();
            if (start < 0) start = now;
            const float scale = anim::DurationScale();
            t.playTime.Set(scale <= 0 ? 0 : std::int64_t(double(now - start) / scale));
        }
    }

    InfiniteTransition& RememberInfiniteTransition(rt::Key key) {
        auto& c = *rt::Composition::Current();
        auto& t = c.RememberNew<InfiniteTransition>({}, key);
        auto* tp = &t;
        c.LaunchedEffect({}, [tp] { return RunInfinite(*tp); }, key);
        return t;
    }

    float AnimateFloat(InfiniteTransition& t, float initial, float target, anim::SpecPtr spec) {
        if (!spec) spec = anim::InfiniteRepeatable(nullptr);
        return spec->ValueAt(t.playTime.Get(), { initial, 0, 0, 0 }, { target, 0, 0, 0 }, {}, 1)[0];
    }

    ui::Color AnimateColor(InfiniteTransition& t, ui::Color initial, ui::Color target, anim::SpecPtr spec) {
        if (!spec) spec = anim::InfiniteRepeatable(nullptr);
        const auto a = ui::ToOklab(initial), b = ui::ToOklab(target);
        const anim::Vec v = spec->ValueAt(t.playTime.Get(), { a[0], a[1], a[2], a[3] }, { b[0], b[1], b[2], b[3] }, {}, 4);
        return ui::FromOklab({ v[0], v[1], v[2], v[3] });
    }

}
