// animation-core's clock-driven and remaining tests (commonTest: AnimationTest, AnimatableTest,
// SuspendAnimationTest, DurationScaleTest, DeferredTargetAnimationTest; androidHostTest:
// SpringEstimationTest on a sampled grid), ported case by case.
// Frames come from the main dispatcher (upstream's TestFrameClock). Not ported: AnimationVectorTest
// and TypeConverterTest (kiln's values are plain float arrays, no vector classes or converters),
// the generic-type and IntSize variants (same reason), toString checks, and DelayedAnimationTest's
// internal delayed() spec (kiln's Transition has no such spec; its retargeting is reviewed with
// TransitionTest).
#include "Check.h"

#include "kiln/animation/Animation.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

using namespace kiln;
using namespace kiln::anim;

namespace {
    constexpr std::int64_t Ms = 1'000'000;
    // Upstream queues frame times on a test clock before the animation starts; here each test runs
    // its frames from a base far past earlier tests' frame times.
    struct Clock {
        std::int64_t base = 0;
        Clock() { static std::int64_t next = 1'000'000 * Ms; base = next; next += 100'000 * Ms; }
        void Frame(std::int64_t ms) { rt::Dispatcher::Main().RunFrame(base + ms * Ms); }
    };
    struct DurationScaleOverride {
        float saved = DurationScale();
        explicit DurationScaleOverride(float s) { SetDurationScale(s); }
        ~DurationScaleOverride() { SetDurationScale(saved); }
    };
}

// AnimationTest

TEST(SnapSpecsSwitchAtTheirDelay) {
    struct Case { int delay; Vec start, end; int dims; };
    for (const Case& c : { Case{ 200, { 0 }, { 1 }, 1 }, Case{ 2, { 0, 50 }, { 1, -50 }, 2 }, Case{ 0, { 0, 20, -100 }, { -40, 0, 200 }, 3 },
                           Case{ 5, { 48, 26, 88, 177 }, { 64, 286, -999, 40 }, 4 } }) {
        const SpecPtr snap = Snap(c.delay);
        auto at = [&](std::int64_t ms) { return snap->ValueAt(ms * Ms, c.start, c.end, c.start, c.dims); };
        if (c.delay > 0) CHECK(at(0) == c.start);
        CHECK(at(c.delay - 1) == c.start);
        CHECK(at(c.delay) == c.end);
        CHECK(at(c.delay + 100) == c.end);
    }
}

TEST(KeyframesWithAFlatFirstHalf) {
    constexpr int delay = 120;
    const Vec start{ 100, 200, 300 }, end{ 200, 100, 0 };
    const SpecPtr k = Keyframes(200, { { 0, start, Linear() }, { 100, start, FastOutLinearIn() } }, delay);
    auto at = [&](std::int64_t ms) { return k->ValueAt(ms * Ms, start, end, start, 3); };
    CHECK(at(0) == start);
    CHECK(at(delay) == start);
    for (int i = 0; i <= 200; i += 50) {
        const float f = i <= 100 ? 0.0f : FastOutLinearIn().Transform((i - 100) / 100.0f);
        Vec expected{};
        for (int d = 0; d < 3; ++d) expected[std::size_t(d)] = start[std::size_t(d)] + (end[std::size_t(d)] - start[std::size_t(d)]) * f;
        CHECK(at(delay + i) == expected);
    }
    CHECK(at(500) == end);
}

TEST(TweensInEveryDimension) {
    struct Case { SpecPtr spec; int duration, delay; Easing easing; Vec start, end; int dims; };
    const std::vector<Case> cases{
        { Tween(), 300, 0, FastOutSlowIn(), { 0 }, { 1 }, 1 },
        { Tween(200, 0, Linear()), 200, 0, Linear(), { 0, 50 }, { 1, -50 }, 2 },
        { Tween(300, 10, FastOutLinearIn()), 300, 10, FastOutLinearIn(), { 0, 20, -100 }, { -40, 0, 200 }, 3 },
        { Tween(), 300, 0, FastOutSlowIn(), { 48, 26, 88, 177 }, { 64, 286, -999, 40 }, 4 },
    };
    for (const Case& c : cases) {
        auto at = [&](std::int64_t ms) { return c.spec->ValueAt(ms * Ms, c.start, c.end, c.start, c.dims); };
        CHECK(at(0) == c.start);
        CHECK(at(c.delay - 1) == c.start);
        CHECK(at(c.delay) == c.start);
        const float f = c.easing.Transform(100.0f / float(c.duration));
        Vec expected{};
        for (int d = 0; d < c.dims; ++d) expected[std::size_t(d)] = c.start[std::size_t(d)] + (c.end[std::size_t(d)] - c.start[std::size_t(d)]) * f;
        CHECK(at(c.delay + 100) == expected);
    }
}

TEST(VectorSpringRunsOneSpringPerComponent) {   // testSpringAnimation
    const SpecPtr spring3 = Spring(spring::DampingRatioHighBouncy, spring::StiffnessMedium);
    const Vec start{ 75, 1000, -256 }, end{ 1296, -357, 500 }, v0{ 0, 75, 5 };
    auto one = [&](int d) { return spring3->DurationNanos(Vec{ start[std::size_t(d)] }, Vec{ end[std::size_t(d)] }, Vec{ v0[std::size_t(d)] }, 1) / Ms; };
    const std::int64_t duration = std::max(one(0), std::max(one(1), one(2)));
    CHECK_EQ(spring3->DurationNanos(start, end, v0, 3) / Ms, duration);
    for (std::int64_t i = 0; i <= duration; i += 100) {
        const Vec v = spring3->ValueAt(i * Ms, start, end, v0, 3);
        for (int d = 0; d < 3; ++d)
            CHECK_EQ(v[std::size_t(d)], spring3->ValueAt(i * Ms, Vec{ start[std::size_t(d)] }, Vec{ end[std::size_t(d)] }, Vec{ v0[std::size_t(d)] }, 1)[0]);
    }
}

TEST(TargetBasedAnimationSamplesItsSpec) {   // testAnimation
    const Vec start{ 78, -64, 1020, 0 }, end{ 438, 554, -298, 18 }, v0{ 0, 74, -20, 0 };
    for (const SpecPtr& spec : { Spring(spring::DampingRatioLowBouncy, spring::StiffnessLow, 0.1f), Tween(1000, 0, FastOutLinearIn()), Snap(200),
                                 Keyframes(800, { { 200, start } }) }) {
        TargetBasedAnimation anim(spec, start, end, v0, 4);
        const std::int64_t durationMs = anim.DurationNanos() / Ms;
        for (std::int64_t t = 0; t <= durationMs; t += 100) {
            const bool finished = anim.IsFinishedFromNanos(t * Ms);
            CHECK(anim.ValueFromNanos(t * Ms) == (finished ? end : spec->ValueAt(t * Ms, start, end, v0, 4)));
            if (!finished) CHECK(anim.VelocityFromNanos(t * Ms) == spec->VelocityAt(t * Ms, start, end, v0, 4));
        }
        CHECK_EQ(spec->DurationNanos(start, end, v0, 4) / Ms, durationMs);
    }
}

TEST(InfiniteRepeatableRepetitionsStartWithTheFirstEndVelocity) {   // testVectorizedInfiniteRepeatableSpec_velocityOnRepetitions
    // VectorizedAverageVelocitySpec: keeps the average velocity (target - initial) / duration, so
    // its instantaneous velocity depends on the initial one.
    struct AverageVelocity final : AnimationSpec {
        const float durationSeconds = 1;
        Vec VelocityAt(std::int64_t n, const Vec& f, const Vec& to, const Vec& v0, int dims) const override {
            const float t = float(n / 1000000) / 1000;
            Vec out{};
            for (int i = 0; i < dims; ++i) {
                const float average = (to[std::size_t(i)] - f[std::size_t(i)]) / durationSeconds;
                const float final = average * 2 - v0[std::size_t(i)];
                out[std::size_t(i)] = v0[std::size_t(i)] + (final - v0[std::size_t(i)]) * (t / durationSeconds);
            }
            return out;
        }
        Vec ValueAt(std::int64_t n, const Vec& f, const Vec& to, const Vec& v0, int dims) const override {
            const float t = float(n / 1000000) / 1000;
            Vec v = VelocityAt(n, f, to, v0, dims);
            for (int i = 0; i < dims; ++i) v[std::size_t(i)] *= t;
            return v;
        }
        std::int64_t DurationNanos(const Vec&, const Vec&, const Vec&, int) const override { return 1000 * Ms; }
    };
    const SpecPtr repeat = InfiniteRepeatable(std::make_shared<AverageVelocity>(), RepeatMode::Restart);
    const Vec start{ 0 }, end{ 3 }, v0{ 0 };
    const float a = repeat->VelocityAt(0, start, end, v0, 1)[0];
    const float b = repeat->VelocityAt(1000 * Ms - 1, start, end, v0, 1)[0];
    const float c = repeat->VelocityAt(1000 * Ms + 1, start, end, v0, 1)[0];
    CHECK_EQ(a, 0.0f);
    CHECK_NEAR(b, 6.0f, 0.01f);
    CHECK_NEAR(c, b, 0.01f);
}

// SuspendAnimationTest

TEST(AnimateFollowsATargetBasedAnimation) {
    TargetBasedAnimation anim(Spring(spring::DampingRatioMediumBouncy), 0.0f, 1.0f);
    Clock clock;
    std::int64_t play = 0;
    int calls = 0;
    auto job = rt::Launch(rt::Dispatcher::Main(), Animate(0, 1, Spring(spring::DampingRatioMediumBouncy), [&](float value, float velocity) {
        CHECK_NEAR(anim.ValueFromNanos(play * Ms)[0], value, 0.001f);
        CHECK_NEAR(anim.VelocityFromNanos(play * Ms)[0], velocity, 0.001f);
        play += 50;
        ++calls;
    }));
    for (std::int64_t t = 0; t <= 5000; t += 50) clock.Frame(t);
    CHECK(calls > 5);
    CHECK(job.Done());
}

TEST(AnimateDecayFollowsADecayAnimation) {
    constexpr float from = 666, velocity0 = 999;
    DecayAnimation anim(std::make_shared<ExponentialDecay>(), from, velocity0);
    Clock clock;
    std::int64_t play = 0;
    int calls = 0;
    auto job = rt::Launch(rt::Dispatcher::Main(), AnimateDecay(from, velocity0, std::make_shared<ExponentialDecay>(), [&](float value, float velocity) {
        CHECK_NEAR(anim.ValueFromNanos(play * Ms)[0], value, 0.001f);
        CHECK_NEAR(anim.VelocityFromNanos(play * Ms)[0], velocity, 0.001f);
        play += 50;
        ++calls;
    }));
    for (std::int64_t t = 0; t <= 5000; t += 50) clock.Frame(t);
    CHECK(calls > 5);
    CHECK(job.Done());
}

TEST(AnimationStateAnimateToSequentialCancelsFromTheBlock) {   // animateToTest
    const Vec from{ 666, 321 }, to{ 919, 864 };
    TargetBasedAnimation anim(Tween(500), from, to, Vec{}, 2);
    Clock clock;
    AnimationState state(from, Vec{}, 2);
    state.SetFrameTimes(clock.base, -1);
    std::int64_t play = 0;
    auto job = rt::Launch(rt::Dispatcher::Main(), AnimateTo(state, to, Tween(500), true, [&](AnimationScope& s) {
        CHECK(state.IsRunning());
        CHECK(s.IsRunning());
        const Vec expected = anim.ValueFromNanos(play * Ms);
        CHECK_NEAR(expected[0], s.value[0], 0.001f);
        CHECK_NEAR(expected[1], s.value[1], 0.001f);
        play = play == 0 ? 100 : play + 50;
        if (play == 300) {
            s.CancelAnimation();
            CHECK(!s.IsRunning());
        }
    }));
    for (std::int64_t t = 100; t <= 1000; t += 50) clock.Frame(t);
    CHECK_EQ(play, std::int64_t(300));
    CHECK(!state.IsRunning());
}

TEST(AnimationStateAnimateDecayUpdatesTheState) {   // animateDecayOnAnimationStateTest
    DecayAnimation anim(std::make_shared<ExponentialDecay>(), 9, 20);
    Clock clock;
    AnimationState state(9.0f, 20.0f);
    std::int64_t play = 0;
    auto job = rt::Launch(rt::Dispatcher::Main(), AnimateDecay(state, std::make_shared<ExponentialDecay>(), false, [&](AnimationScope& s) {
        CHECK_NEAR(anim.ValueFromNanos(play * Ms)[0], s.value[0], 0.001f);
        CHECK_NEAR(anim.VelocityFromNanos(play * Ms)[0], s.velocity[0], 0.001f);
        play += 50;
        CHECK_NEAR(s.value[0], state.Float(), 0.0001f);
        CHECK_NEAR(s.velocity[0], state.Velocity()[0], 0.0001f);
    }));
    for (std::int64_t t = 0; t <= 5000; t += 50) clock.Frame(t);
    CHECK(job.Done());
}

// AnimatableTest

TEST(AnimatableAnimateDecayFollowsTheDecay) {
    auto decay = std::make_shared<ExponentialDecay>();
    DecayAnimation anim(decay, 9, 20);
    Clock clock;
    Animatable animatable(9.0f);
    std::int64_t play = 0;
    std::optional<AnimationResult> result;
    auto jobBody = [&]() -> rt::Task<> {
        result = co_await animatable.AnimateDecay(20, decay, [&](float value) {
            CHECK(animatable.IsRunning());
            CHECK_EQ(animatable.Target()[0], anim.TargetValue()[0]);
            CHECK_NEAR(anim.ValueFromNanos(play * Ms)[0], value, 0.001f);
            CHECK_NEAR(anim.VelocityFromNanos(play * Ms)[0], animatable.Velocity()[0], 0.001f);
            play += 50;
            CHECK_NEAR(value, animatable.Float(), 0.0001f);
        });
    };
    auto job = rt::Launch(rt::Dispatcher::Main(), jobBody());
    for (std::int64_t t = 0; t <= 5000; t += 50) clock.Frame(t);
    CHECK(result.has_value());
    if (!result) return;
    CHECK_EQ(animatable.Float(), anim.TargetValue()[0]);
    CHECK(!animatable.IsRunning());
    CHECK_EQ(animatable.Velocity()[0], 0.0f);
    CHECK(result->reason == EndReason::Finished);
    CHECK(std::abs(result->endVelocity[0]) <= decay->AbsVelocityThreshold());
}

TEST(AnimatableAnimateToFollowsTheSpring) {
    TargetBasedAnimation anim(Spring(spring::DampingRatioMediumBouncy), 0.0f, 1.0f);
    Clock clock;
    Animatable animatable(0.0f);
    std::int64_t play = 0;
    std::optional<AnimationResult> result;
    auto jobBody = [&]() -> rt::Task<> {
        result = co_await animatable.AnimateTo(Vec{ 1 }, Spring(spring::DampingRatioMediumBouncy), std::nullopt, [&](const Vec& v) {
            CHECK(animatable.IsRunning());
            CHECK_EQ(animatable.Target()[0], 1.0f);
            CHECK_NEAR(anim.ValueFromNanos(play * Ms)[0], v[0], 0.001f);
            CHECK_NEAR(anim.VelocityFromNanos(play * Ms)[0], animatable.Velocity()[0], 0.001f);
            play += 50;
        });
    };
    auto job = rt::Launch(rt::Dispatcher::Main(), jobBody());
    for (std::int64_t t = 0; t <= 5000; t += 50) clock.Frame(t);
    CHECK(result.has_value());
    CHECK_EQ(animatable.Float(), 1.0f);
    CHECK_EQ(animatable.Velocity()[0], 0.0f);
    CHECK(!animatable.IsRunning());
    CHECK(result && result->reason == EndReason::Finished);
}

TEST(AnimatableStopFromAFrameKeepsTheTarget) {   // animateToGenericTypeTest, as two components
    const Vec from{ 666, 321 }, to{ 919, 864 };
    TargetBasedAnimation anim(Tween(500), from, to, Vec{}, 2);
    Clock clock;
    Animatable animatable(from, 2);
    std::int64_t play = 0;
    auto jobBody = [&]() -> rt::Task<> {
        co_await animatable.AnimateTo(to, Tween(500), std::nullopt, [&](const Vec& v) {
            CHECK(animatable.IsRunning());
            CHECK(animatable.Target() == to);
            const Vec expected = anim.ValueFromNanos(play * Ms);
            CHECK_NEAR(expected[0], v[0], 0.001f);
            CHECK_NEAR(expected[1], v[1], 0.001f);
            play += 50;
            if (play == 300) {
                animatable.Stop();
                CHECK(!animatable.IsRunning());
                CHECK(animatable.Target() == to);
                CHECK_EQ(animatable.Velocity()[0], 0.0f);
                CHECK_EQ(animatable.Velocity()[1], 0.0f);
            }
        });
    };
    auto job = rt::Launch(rt::Dispatcher::Main(), jobBody());
    for (std::int64_t t = 0; t <= 1000; t += 50) clock.Frame(t);
    CHECK_EQ(play, std::int64_t(300));
}

TEST(AnimatableInterruptedBySpringContinuesFromValueAndVelocity) {   // animateToWithInterruption
    TargetBasedAnimation anim1(Tween(200, 0, Linear()), 0.0f, 200.0f);
    Clock clock;
    Animatable animatable(0.0f);
    std::int64_t play = 0;
    std::optional<TargetBasedAnimation> anim2;
    std::optional<AnimationResult> first, second;
    auto job1Body = [&]() -> rt::Task<> {
        first = co_await animatable.AnimateTo(Vec{ 200 }, Tween(200, 0, Linear()), std::nullopt, [&](const Vec& v) {
            CHECK_EQ(animatable.Target()[0], 200.0f);
            CHECK_EQ(anim1.ValueFromNanos(play * Ms)[0], v[0]);
            CHECK_EQ(anim1.VelocityFromNanos(play * Ms)[0], animatable.Velocity()[0]);
            CHECK(play <= 100);
        });
    };
    auto job1 = rt::Launch(rt::Dispatcher::Main(), job1Body());
    for (; play <= 100; play += 50) clock.Frame(play);
    play = 100;
    // At 100 ms the spring takes over from the tween's value and velocity there.
    anim2.emplace(Spring(), animatable.Float(), 300.0f, animatable.Velocity()[0]);
    const std::int64_t start2 = play;
    auto job2Body = [&]() -> rt::Task<> {
        second = co_await animatable.AnimateTo(Vec{ 300 }, Spring(), std::nullopt, [&](const Vec& v) {
            CHECK_EQ(animatable.Target()[0], 300.0f);
            CHECK_EQ(anim2->ValueFromNanos((play - start2) * Ms)[0], v[0]);
            CHECK_EQ(anim2->VelocityFromNanos((play - start2) * Ms)[0], animatable.Velocity()[0]);
        });
    };
    auto job2 = rt::Launch(rt::Dispatcher::Main(), job2Body());
    for (play = 150; play <= 3000; play += 50) clock.Frame(play);
    CHECK(first && first->reason == EndReason::Interrupted);
    CHECK(second && second->reason == EndReason::Finished);
    CHECK(!animatable.IsRunning());
    CHECK_EQ(animatable.Target()[0], 300.0f);
    CHECK_EQ(animatable.Float(), 300.0f);
    CHECK_EQ(animatable.Velocity()[0], 0.0f);
}

TEST(AnimatableBoundsClampValuesAndRunningAnimations) {   // testUpdateBounds
    Animatable animatable(5.0f);
    animatable.UpdateBounds(Vec{ 0 }, Vec{ 4 });
    CHECK_EQ(animatable.Float(), 4.0f);
    Clock clock;
    auto jobBody = [&]() -> rt::Task<> {
        co_await animatable.AnimateTo(Vec{ 4 }, Tween(100), std::nullopt, [&](const Vec&) {
            if (animatable.UpperBound() && (*animatable.UpperBound())[0] == 4) animatable.UpdateBounds(Vec{ -4 }, Vec{ 0 });
        });
    };
    auto job = rt::Launch(rt::Dispatcher::Main(), jobBody());
    clock.Frame(0);
    clock.Frame(200);
    CHECK_EQ(animatable.Float(), 0.0f);
    animatable.SnapTo((*animatable.LowerBound())[0] - 100);
    CHECK_EQ(animatable.Float(), (*animatable.LowerBound())[0]);
}

TEST(AnimatableInterruptionAwareSpec) {
    const SpecPtr spec = InterruptionAware(Tween(200, 0, Linear()), Tween(100, 0, Linear()));
    Clock clock;
    Animatable animatable(0.0f);
    auto to = [&](float target) { return rt::Launch(rt::Dispatcher::Main(), [](Animatable& a, float t, SpecPtr s) -> rt::Task<> { co_await a.AnimateTo(Vec{ t }, s); }(animatable, target, spec)); };
    auto job1 = to(100);
    clock.Frame(0);
    clock.Frame(50);
    CHECK_NEAR(animatable.Float(), 25.0f, 0.1f);
    CHECK(animatable.IsRunning());
    auto job2 = to(0);
    clock.Frame(100);
    CHECK_NEAR(animatable.Float(), 12.5f, 0.1f);
    clock.Frame(150);
    CHECK(job2.Done());
    CHECK_EQ(animatable.Float(), 0.0f);
    CHECK(!animatable.IsRunning());
    auto job3 = to(100);
    clock.Frame(200);
    clock.Frame(300);
    CHECK_NEAR(animatable.Float(), 50.0f, 0.1f);
    CHECK(animatable.IsRunning());
    clock.Frame(400);
    CHECK(job3.Done());
    CHECK_EQ(animatable.Float(), 100.0f);
}

// DurationScaleTest

TEST(AnimateHonoursTheDurationScale) {
    {
        DurationScaleOverride scale(5);
        Clock clock;
        int play = 0, calls = 0;
        auto job = rt::Launch(rt::Dispatcher::Main(), Animate(0, 500, Tween(100, 0, Linear()), [&](float value, float) {
            CHECK_EQ(value, float(play));
            ++calls;
        }));
        clock.Frame(0);
        while (!job.Done() && play < 1000) {
            play += 10;
            clock.Frame(play);
        }
        CHECK(job.Done());
        CHECK(calls > 10);
    }
    {
        DurationScaleOverride scale(0);
        Clock clock;
        int calls = 0;
        auto job = rt::Launch(rt::Dispatcher::Main(), Animate(0, 500, Tween(100, 0, Linear()), [&](float value, float) {
            CHECK_EQ(value, 500.0f);   // finishes at once
            ++calls;
        }));
        clock.Frame(0);
        CHECK(job.Done());
        auto job2 = rt::Launch(rt::Dispatcher::Main(), Animate(0, 100, InfiniteRepeatable(Tween(100)), [&](float value, float) {
            CHECK_EQ(value, 100.0f);   // even an infinite one
            ++calls;
        }));
        clock.Frame(16);
        CHECK(job2.Done());
        CHECK(calls >= 2);
    }
}

// DeferredTargetAnimationTest

TEST(DeferredTargetAnimationValue) {
    Clock clock;
    DeferredTargetAnimation animation(2);
    CHECK(!animation.PendingTarget().has_value());
    const Vec initial = animation.UpdateTarget(Vec{ 10, 20 });
    CHECK(initial == (Vec{ 10, 20 }));
    animation.UpdateTarget(Vec{ 100, 200 });
    rt::Dispatcher::Main().RunPending();
    auto value = [&] { return animation.UpdateTarget(Vec{ 100, 200 }); };
    CHECK(value() == (Vec{ 10, 20 }));
    std::int64_t t = 0;
    clock.Frame(t);
    CHECK(value() == (Vec{ 10, 20 }));
    clock.Frame(t += 16);
    CHECK(!(value() == (Vec{ 10, 20 })));
    CHECK(!(value() == (Vec{ 100, 200 })));
    for (int i = 0; i < 100; ++i) clock.Frame(t += 16);
    CHECK(value() == (Vec{ 100, 200 }));
}

// SpringEstimationTest: every case of upstream's grid for an evenly spaced sample of its masses and
// spring constants (the full grid is ~70 million simulations). The estimated duration must land
// where the spring is within 1 unit (delta) of rest: an over/critically damped spring crosses 1
// within two 60 fps frames of it, an underdamped one stays under 1 two frames later.

TEST(SpringEstimationLandsWhereTheSpringSettles) {
    constexpr std::int64_t twoFrames = 33;
    std::vector<std::pair<double, double>> params;
    for (int m = 1; m <= 100; m += 10) for (int k = 1; k <= 1000; k += 100) params.push_back({ double(m * m), double(k * k) });
    params.push_back({ 10'000.0, 1.0 });
    int failures = 0, cases = 0;
    auto run = [&](double m, double k, double c, double v0, double p0) {
        ++cases;
        const double dampingRatio = c / (2.0 * std::sqrt(k * m)), stiffness = k / m;
        const std::int64_t endNanos = EstimateSpringDurationNanos(float(stiffness), float(dampingRatio), float(v0), float(p0), 1.0f);
        if (endNanos >= std::numeric_limits<std::int64_t>::max() / 2) { ++failures; return; }
        const std::int64_t end = endNanos / Ms;
        auto at = [&](std::int64_t ms) { return SpringStep(float(dampingRatio), float(stiffness), float(p0), float(v0), 0, double(ms) / 1000).value; };
        const float after = at(end + twoFrames), before = at(std::max<std::int64_t>(end - twoFrames, 0)), now = at(end);
        const bool pass = dampingRatio >= 1.0
            ? ((std::abs(before) >= 0.999f && std::abs(after) <= 1.001f) ||
               (std::abs(now) >= 0.999f && std::abs(before) < std::abs(now) && std::abs(after) < std::abs(now)))
            : std::abs(after) < 1.00f;
        if (!pass) ++failures;
    };
    for (auto [m, k] : params) {
        for (int c = 1; c <= 10'000; c += 500)
            for (int v0 = -200'000; v0 <= 200'000; v0 += 100'000)
                for (int p0 = -10'000; p0 <= 10'000; p0 += 100)
                    if (!(v0 == 0 && p0 == 0)) run(m, k, double(c), double(v0), double(p0));
        const double critical = 2.0 * std::sqrt(k * m);
        for (int v0 = -200'000; v0 <= 200'000; v0 += 10'000)
            for (int p0 = -10'000; p0 <= 10'000; p0 += 100)
                if (!(v0 == 0 && p0 == 0)) run(m, k, critical, double(v0), double(p0));
    }
    CHECK(cases > 2'000'000);
    CHECK_EQ(failures, 0);
}
