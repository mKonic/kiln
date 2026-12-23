#include "kiln/animation/Animatable.h"
#include "kiln/animation/Animation.h"
#include <kiln/Function.h>

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace kiln::anim {

    namespace {
        rt::State<float>& Scale() {
            static rt::State<float> scale{ 1.0f };
            return scale;
        }
    }
    float DurationScale() { return Scale().Peek(); }
    const rt::State<float>& DurationScaleState() { return Scale(); }
    void SetDurationScale(float s) { Scale().Set(s < 0 ? 0 : s); }

    Animatable::Animatable(Vec initial, int dims) : m_Value(initial), m_Target(initial), m_Dims(dims) {}

    Vec Animatable::Clamp(const Vec& v, bool& clamped) const {
        Vec out = v;
        clamped = false;
        for (int i = 0; i < m_Dims; ++i) {
            if (m_Lower && out[i] < (*m_Lower)[i]) { out[i] = (*m_Lower)[i]; clamped = true; }
            if (m_Upper && out[i] > (*m_Upper)[i]) { out[i] = (*m_Upper)[i]; clamped = true; }
        }
        return out;
    }

    void Animatable::UpdateBounds(std::optional<Vec> lower, std::optional<Vec> upper) {
        constexpr float inf = std::numeric_limits<float>::infinity();
        for (int i = 0; i < m_Dims; ++i) {
            const float lo = lower ? (*lower)[i] : -inf, hi = upper ? (*upper)[i] : inf;
            if (!(lo <= hi)) throw std::invalid_argument("Animatable lower bound must be <= upper bound in every dimension");
        }
        m_Lower = std::move(lower);
        m_Upper = std::move(upper);
        if (!m_Running.Peek()) {
            bool clamped;
            const Vec value = Clamp(m_Value.Peek(), clamped);
            if (clamped) m_Value.Set(value);
        }
    }

    void Animatable::SnapTo(Vec value) {
        ++m_Generation;
        bool c;
        m_Value.Set(Clamp(value, c));
        m_Target.Set(m_Value.Peek());
        m_Velocity = {};
        m_LastFrame = -1;
        m_Running.Set(false);
    }

    void Animatable::Stop() {
        ++m_Generation;
        m_Velocity = {};
        m_LastFrame = -1;
        m_Running.Set(false);
    }

    Animatable::Lifetime Animatable::ActiveLifetime() {
        if (!m_Lifetime) m_Lifetime = std::make_shared<const char>(0);
        return m_Lifetime;
    }

    // Job cancellation destroys the suspended frame, so cleanup has to live in that frame.
    // A superseded job must never reset the new animation's velocity or running state.
    struct Animatable::RunningAnimation {
        Animatable& owner;
        const Lifetime& lifetime;
        std::uint64_t generation;
        ~RunningAnimation() {
            if (lifetime.expired() || generation != owner.m_Generation) return;
            owner.m_Velocity = {};
            owner.m_LastFrame = -1;
            owner.m_Running.Set(false);
        }
    };

    rt::Task<AnimationResult> Animatable::AnimateDecay(float v0, std::shared_ptr<const DecaySpec> decay,
                                                        kiln::Function<void(float)> onFrame) {
        // runAnimation reads the last frame time before taking over (the interrupted job clears it).
        return RunDecay(ActiveLifetime(), v0, std::move(decay), std::move(onFrame), m_LastFrame);
    }

    rt::Task<AnimationResult> Animatable::RunDecay(Lifetime lifetime, float v0, std::shared_ptr<const DecaySpec> decay,
                                                    kiln::Function<void(float)> onFrame, std::int64_t resumeFrame) {
        if (lifetime.expired()) co_return {EndReason::Interrupted, {}, {}};
        const std::uint64_t gen = ++m_Generation;
        RunningAnimation cleanup{*this, lifetime, gen};
        const float from = m_Value.Peek()[0];
        const std::int64_t duration = decay->DurationNanos(from, v0);
        const float target = decay->TargetValue(from, v0);
        m_Target.Set({ target, 0, 0, 0 });
        m_Velocity = {v0, 0, 0, 0};
        m_Running.Set(true);
        std::int64_t start = -1;
        Vec last = m_Value.Peek();
        for (;;) {
            std::int64_t frame = resumeFrame;
            if (frame < 0) {
                frame = co_await rt::NextFrame{};
                if (lifetime.expired()) co_return {EndReason::Interrupted, last, {}};
                if (gen != m_Generation) co_return { EndReason::Interrupted, m_Value.Peek(), m_Velocity };
            }
            resumeFrame = -1;
            if (start < 0) start = frame;
            m_LastFrame = frame;
            // Flings ignore the animator duration scale (DefaultFlingBehavior runs with scale 1).
            const std::int64_t play = frame - start;
            const bool done = play >= duration;
            const float value = done ? target : decay->ValueAt(play, from, v0);
            float velocity = decay->VelocityAt(done ? duration : play, from, v0);
            if (done) {
                const float threshold = std::max(0.f, decay->AbsVelocityThreshold());
                velocity = std::clamp(velocity, -threshold, threshold);
            }
            bool clamped;
            const Vec v = Clamp({ value, 0, 0, 0 }, clamped);
            const Vec endVelocity{velocity, 0, 0, 0};
            m_Velocity = endVelocity;
            m_Value.Set(last = v);
            if (onFrame) onFrame(v[0]);
            if (lifetime.expired() || gen != m_Generation) co_return { EndReason::Interrupted, v, endVelocity };
            if (clamped || done) co_return { clamped ? EndReason::BoundReached : EndReason::Finished, v, endVelocity };
        }
    }

    rt::Task<AnimationResult> Animatable::AnimateTo(Vec target, SpecPtr spec, std::optional<Vec> initialVelocity,
                                                     kiln::Function<void(const Vec&)> onFrame) {
        return RunTo(ActiveLifetime(), target, std::move(spec), initialVelocity, std::move(onFrame), m_LastFrame);
    }

    rt::Task<AnimationResult> Animatable::RunTo(Lifetime lifetime, Vec target, SpecPtr spec, std::optional<Vec> initialVelocity,
                                                 kiln::Function<void(const Vec&)> onFrame, std::int64_t resumeFrame) {
        if (lifetime.expired()) co_return {EndReason::Interrupted, {}, {}};
        if (!spec) spec = Spring();
        // An interruption-aware spec picks its interruption spec when we are already running.
        if (auto* aware = dynamic_cast<const InterruptionAwareSpec*>(spec.get()))
            spec = m_Running.Peek() ? aware->interruptionSpec : aware->animationSpec;
        const std::uint64_t gen = ++m_Generation;
        RunningAnimation cleanup{*this, lifetime, gen};
        const Vec from = m_Value.Peek();
        const Vec v0 = initialVelocity.value_or(m_Velocity);
        m_Target.Set(target);
        m_Velocity = v0;
        m_Running.Set(true);
        const std::int64_t duration = spec->DurationNanos(from, target, v0, m_Dims);
        const bool infinite = spec->Infinite();
        std::int64_t start = -1;
        Vec last = m_Value.Peek();
        for (;;) {
            std::int64_t frame = resumeFrame;
            if (frame < 0) {
                frame = infinite ? co_await WithInfiniteAnimationFrameNanos() : co_await rt::NextFrame{};
                if (lifetime.expired()) co_return {EndReason::Interrupted, last, {}};
                if (gen != m_Generation) co_return { EndReason::Interrupted, m_Value.Peek(), m_Velocity };
            }
            resumeFrame = -1;
            if (start < 0) start = frame;
            m_LastFrame = frame;
            const float scale = DurationScale();
            const bool finished = scale == 0 || (!infinite && double(frame - start) / scale >= double(duration));
            const auto play = finished ? duration : std::int64_t(double(frame - start) / scale);
            // TargetBasedAnimation: once finished, the spec's end velocity (a spring's is 0).
            const Vec velocity = finished ? (infinite ? Vec{} : spec->EndVelocity(from, target, v0, m_Dims)) : spec->VelocityAt(play, from, target, v0, m_Dims);
            bool clamped;
            const Vec value = Clamp(finished ? target : spec->ValueAt(play, from, target, v0, m_Dims), clamped);
            m_Velocity = velocity;
            m_Value.Set(last = value);
            if (onFrame) onFrame(value);
            if (lifetime.expired() || gen != m_Generation) co_return { EndReason::Interrupted, value, velocity };
            if (clamped || finished) co_return { clamped ? EndReason::BoundReached : EndReason::Finished, value, velocity };
        }
    }


}

#include "kiln/animation/Animation.h"

namespace kiln::anim {

    // AnimationState(initialValue, initialVelocity).animate(TargetBasedAnimation(...)), as upstream.
    rt::Task<> Animate(float initialValue, float targetValue, SpecPtr spec, kiln::Function<void(float, float)> block, float initialVelocity) {
        AnimationState state(initialValue, initialVelocity);
        co_await AnimateTo(state, Vec{ targetValue }, std::move(spec), false, [&block](AnimationScope& s) { block(s.value[0], s.velocity[0]); });
    }

}
