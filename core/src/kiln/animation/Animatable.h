#pragma once

// Animatable (animation-core Animatable.kt + SuspendAnimation.kt): a value animated by
// coroutines on the frame clock. Starting an animation (or SnapTo/Stop) interrupts the running
// one, which then returns Interrupted; the new one starts from the current value and velocity,
// so springs stay continuous. Frame time is divided by the animator duration scale (0 finishes
// immediately), the MotionDurationScale Compose reads from ANIMATOR_DURATION_SCALE.

#include "kiln/animation/Decay.h"
#include <kiln/Function.h>
#include "kiln/animation/Spec.h"
#include "kiln/runtime/State.h"
#include "kiln/runtime/Task.h"

#include <functional>
#include <memory>
#include <optional>

namespace kiln::anim {

    // Set by the host from Settings.Global.ANIMATOR_DURATION_SCALE.
    float DurationScale();
    void SetDurationScale(float scale);
    // The scale as state, for code that waits for it to change.
    const rt::State<float>& DurationScaleState();

    enum class EndReason : std::uint8_t { Finished, Interrupted, BoundReached };
    struct AnimationResult { EndReason reason; Vec endValue; Vec endVelocity; };

    class Animatable {
    public:
        explicit Animatable(Vec initial, int dims = 1);
        explicit Animatable(float initial) : Animatable(Vec{ initial, 0, 0, 0 }, 1) {}

        // Reading subscribes the reader (composition, layout or draw).
        const Vec& Value() const { return m_Value.Get(); }
        float Float() const { return m_Value.Get()[0]; }
        const Vec& Velocity() const { return m_Velocity; }
        // The value the running (or last) animation heads for; reading it subscribes too.
        const Vec& Target() const { return m_Target.Get(); }
        bool IsRunning() const { return m_Running.Get(); }
        int Dims() const { return m_Dims; }

        rt::Task<AnimationResult> AnimateTo(Vec target, SpecPtr spec = Spring(), std::optional<Vec> initialVelocity = {},
                                            kiln::Function<void(const Vec&)> onFrame = {});
        rt::Task<AnimationResult> AnimateTo(float target, SpecPtr spec = Spring()) {
            return AnimateTo(Vec{ target, 0, 0, 0 }, std::move(spec));
        }
        // 1D decay from the current value (animateDecay): runs until the decay ends, a bound is
        // reached, or another animation interrupts.
        rt::Task<AnimationResult> AnimateDecay(float initialVelocity, std::shared_ptr<const DecaySpec> decay,
                                               kiln::Function<void(float)> onFrame = {});
        void SnapTo(Vec value);
        void SnapTo(float value) { SnapTo(Vec{ value, 0, 0, 0 }); }
        void Stop();
        // Clamp idle values immediately. Running animations check the new bounds at their
        // next frame and return BoundReached with the frame's velocity if clamped.
        void UpdateBounds(std::optional<Vec> lower, std::optional<Vec> upper);
        const std::optional<Vec>& LowerBound() const { return m_Lower; }
        const std::optional<Vec>& UpperBound() const { return m_Upper; }

    private:
        using Lifetime = std::weak_ptr<const char>;
        Lifetime ActiveLifetime();
        struct RunningAnimation;
        rt::Task<AnimationResult> RunTo(Lifetime lifetime, Vec target, SpecPtr spec, std::optional<Vec> initialVelocity,
                                        kiln::Function<void(const Vec&)> onFrame, std::int64_t resumeFrame);
        rt::Task<AnimationResult> RunDecay(Lifetime lifetime, float initialVelocity, std::shared_ptr<const DecaySpec> decay,
                                           kiln::Function<void(float)> onFrame, std::int64_t resumeFrame);
        Vec Clamp(const Vec& v, bool& clamped) const;
        rt::State<Vec, rt::NeverEqual> m_Value;
        rt::State<bool> m_Running{ false };
        Vec m_Velocity{};
        rt::State<Vec> m_Target;
        int m_Dims;
        std::uint64_t m_Generation = 0;
        // internalState.lastFrameTimeNanos: the running animation's last frame, -1 once it ends.
        // A new animation started meanwhile takes its first frame there at once (no frame skipped).
        std::int64_t m_LastFrame = -1;
        std::optional<Vec> m_Lower, m_Upper;
        std::shared_ptr<const char> m_Lifetime; // allocated on first animation, destroyed before the state
    };


    // animate(initialValue, targetValue, initialVelocity, animationSpec) { value, velocity -> }
    // (SuspendAnimation.kt): runs the spec frame by frame, handing each value and its velocity
    // to `block`; returns when it ends (or with the caller's cancellation).
    rt::Task<> Animate(float initialValue, float targetValue, SpecPtr spec, kiln::Function<void(float, float)> block,
                       float initialVelocity = 0);

}
