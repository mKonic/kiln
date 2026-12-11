#include "kiln/animation/Animation.h"
#include <kiln/Function.h>

namespace kiln::anim {

    struct AnimationRunner {
        // animateTo / animateDecay's loop: samples `animation` on each frame (the play time
        // scaled by the animator duration scale for spec animations), updating the state and the
        // scope, until it finishes, the block cancels it or a newer animation of the state starts.
        static rt::Task<> Run(AnimationState& state, std::shared_ptr<const Animation> animation, bool scaled, kiln::Function<void(AnimationScope&)> block,
                              std::int64_t startTimeNanos = -1) {
            const std::uint64_t gen = state.NextGeneration();
            AnimationScope scope;
            scope.value = state.Value();
            scope.velocity = state.Velocity();
            scope.targetValue = animation->TargetValue();
            scope.dims = state.Dims();
            state.SetRunning(true);
            const bool infinite = animation->IsInfinite();
            std::int64_t start = startTimeNanos;
            // One frame: the play time (scaled by the animator duration scale for spec
            // animations); the state is updated before the block, so a cancel keeps the velocity.
            auto frameAt = [&](std::int64_t frame) {
                const float durationScale = scaled ? DurationScale() : 1.0f;
                const std::int64_t play = durationScale == 0 ? animation->DurationNanos() : std::int64_t(double(frame - start) / durationScale);
                const bool finished = animation->IsFinishedFromNanos(play);   // an infinite one only at scale 0
                scope.value = animation->ValueFromNanos(play);
                scope.velocity = animation->VelocityFromNanos(play);
                scope.lastFrameTimeNanos = frame;
                if (finished) { scope.finishedTimeNanos = frame; scope.m_Running = false; }
                state.Set(scope.value, scope.velocity);
                state.SetFrameTimes(frame, scope.finishedTimeNanos);
                if (block) block(scope);
                if (!scope.IsRunning()) state.SetRunning(false);
            };
            if (start >= 0) {
                // sequentialAnimation: the first frame now, at the previous animation's last
                // frame time, so no frame is skipped between the two.
                scope.startTimeNanos = start;
                frameAt(start);
                if (!scope.IsRunning()) co_return;
            }
            for (;;) {
                const std::int64_t frame = infinite ? co_await WithInfiniteAnimationFrameNanos() : co_await rt::NextFrame{};
                if (gen != state.Generation()) co_return;   // a newer animation took over
                if (start < 0) { start = frame; scope.startTimeNanos = frame; }
                frameAt(frame);
                if (!scope.IsRunning()) co_return;
            }
        }
    };

    rt::Task<> AnimateTo(AnimationState& state, Vec target, SpecPtr spec, bool sequentialAnimation, kiln::Function<void(AnimationScope&)> block) {
        const Vec v0 = state.Velocity();
        auto animation = std::make_shared<TargetBasedAnimation>(std::move(spec), state.Value(), target, v0, state.Dims());
        co_await AnimationRunner::Run(state, animation, true, std::move(block), sequentialAnimation ? state.LastFrameTimeNanos() : -1);
    }

    rt::Task<> AnimateDecay(AnimationState& state, std::shared_ptr<const DecaySpec> decay, bool sequentialAnimation, kiln::Function<void(AnimationScope&)> block) {
        auto animation = std::make_shared<DecayAnimation>(std::move(decay), state.Value()[0], state.Velocity()[0]);
        co_await AnimationRunner::Run(state, animation, false, std::move(block), sequentialAnimation ? state.LastFrameTimeNanos() : -1);
    }

    rt::Task<> AnimateDecay(float initialValue, float initialVelocity, std::shared_ptr<const DecaySpec> decay,
                            kiln::Function<void(float, float)> block) {
        AnimationState state(initialValue, initialVelocity);
        co_await AnimateDecay(state, std::move(decay), false, [&block](AnimationScope& s) { block(s.value[0], s.velocity[0]); });
    }

    namespace {
        thread_local InfiniteAnimationPolicy* g_InfinitePolicy = nullptr;
        rt::Task<std::int64_t> NextFrameNanos() { co_return co_await rt::NextFrame{}; }
    }
    void SetInfiniteAnimationPolicy(InfiniteAnimationPolicy* policy) { g_InfinitePolicy = policy; }
    InfiniteAnimationPolicy* CurrentInfiniteAnimationPolicy() { return g_InfinitePolicy; }

    rt::Task<std::int64_t> WithInfiniteAnimationFrameNanos() {
        if (InfiniteAnimationPolicy* p = g_InfinitePolicy) co_return co_await p->OnInfiniteOperation([] { return NextFrameNanos(); });
        co_return co_await rt::NextFrame{};
    }
    rt::Task<std::int64_t> WithInfiniteAnimationFrameMillis() { co_return (co_await WithInfiniteAnimationFrameNanos()) / 1'000'000; }

    Vec DeferredTargetAnimation::UpdateTarget(Vec target, SpecPtr spec) {
        if (!m_Animatable) {
            m_Animatable = std::make_shared<Animatable>(target, m_Dims);
            m_PendingTarget.Set(target);
            return target;
        }
        if (!m_PendingTarget.Peek() || !(*m_PendingTarget.Peek() == target)) {
            m_PendingTarget.Set(target);
            auto a = m_Animatable;
            m_Job = rt::Launch(rt::Dispatcher::Main(), [](std::shared_ptr<Animatable> a, Vec t, SpecPtr s) -> rt::Task<> { co_await a->AnimateTo(t, s); }(a, target, std::move(spec)));
        }
        return m_Animatable->Value();
    }

}
