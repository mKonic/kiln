// animation-core's spec tests (commonTest: TweenAnimationTest, SnapAnimationTest,
// RepeatableAnimationTest, KeyframeAnimationTest, PhysicsAnimationTest, DecayAnimationTest,
// EasingUnitTest, IsInfiniteTest, KeyframeSplineAnimationTest, MonoSplineTest,
// KeyframeArcAnimationTest, ArcAnimationTest), ported case by case. Value equality of specs
// (KeyframesSpec / CubicBezierEasing equals and hashCode) has no counterpart: kiln's specs and
// easings are shared objects without value equality. Nanosecond tests follow the new default;
// kiln doesn't expose Compose's temporary rollback flags.
#include "Check.h"

#include "kiln/animation/Animation.h"
#include "kiln/animation/Spline.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <string>
#include <vector>
#include <cmath>
#include <cstdint>
#include <limits>

using namespace kiln;
using namespace kiln::anim;

namespace {
    constexpr std::int64_t Ms = 1'000'000;
    constexpr float Epsilon = 0.00001f;
    // VectorizedAnimationSpec<AnimationVector1D>.at(time): 0 -> 1 with no initial velocity.
    float At(const SpecPtr& s, std::int64_t ms) { return s->ValueAt(ms * Ms, Vec{ 0 }, Vec{ 1 }, Vec{ 0 }, 1)[0]; }
    float ValueMs(const SpecPtr& s, std::int64_t ms, float from, float to, float v0 = 0) { return s->ValueAt(ms * Ms, Vec{ from }, Vec{ to }, Vec{ v0 }, 1)[0]; }
    float VelocityMs(const SpecPtr& s, std::int64_t ms, float from, float to, float v0 = 0) { return s->VelocityAt(ms * Ms, Vec{ from }, Vec{ to }, Vec{ v0 }, 1)[0]; }
    float ValueMs(const Animation& a, std::int64_t ms) { return a.ValueFromNanos(ms * Ms)[0]; }
    float VelocityMs(const Animation& a, std::int64_t ms) { return a.VelocityFromNanos(ms * Ms)[0]; }
    std::int64_t DurationMs(const Animation& a) { return a.DurationNanos() / Ms; }
}

// TweenAnimationTest

TEST(TweenDelayCorrectness) {
    const SpecPtr tween = Tween(200, 100, Linear());
    auto at = [&](std::int64_t ms) { return ValueMs(tween, ms, 0, 1000); };
    CHECK_EQ(at(0), 0.0f);
    CHECK_EQ(at(50), 0.0f);
    CHECK_EQ(at(100), 0.0f);
    CHECK(at(101) != 0.0f);
}

TEST(TweenEasingIsApplied) {
    const Easing accelerate([](float f) { return f * 2; });
    const SpecPtr tween = Tween(300, 0, accelerate);
    CHECK_EQ(At(tween, std::int64_t(300 * 0.3f)), accelerate.Transform(0.3f));
}

TEST(TweenEndValueCalculatedForPlaytimeOverDuration) {
    CHECK_EQ(At(Tween(200), 210), 1.0f);
}

// SnapAnimationTest

TEST(SnapIsFinishedAtTheBeginning) {
    const SpecPtr snap = Snap();
    TargetBasedAnimation wrapper(snap, 0.0f, 0.0f);
    CHECK_EQ(At(snap, 0), 1.0f);
    CHECK(wrapper.IsFinishedFromNanos(0));
}

// RepeatableAnimationTest

namespace { constexpr int RepeatDelay = 13, RepeatDuration = 50; }

TEST(RepeatableTwoRepeatsValuesCalculation) {
    const SpecPtr repeat = Repeatable(2, Tween(RepeatDuration));
    TargetBasedAnimation wrapper(repeat, 0.0f, 0.0f);
    CHECK_EQ(At(repeat, 0), 0.0f);
    CHECK(At(repeat, RepeatDuration - 1) > 0.9f);
    CHECK(At(repeat, RepeatDuration + 1) < 0.1f);
    CHECK(At(repeat, RepeatDuration * 2 - 1) > 0.9f);
    CHECK_EQ(At(repeat, RepeatDuration * 2), 1.0f);
    CHECK(!wrapper.IsFinishedFromNanos((RepeatDuration * 2 - 1) * Ms));
    CHECK(wrapper.IsFinishedFromNanos(RepeatDuration * 2 * Ms));
}

TEST(RepeatableDuration) {
    const SpecPtr repeat = Repeatable(5, Tween(RepeatDuration, RepeatDelay));
    CHECK_EQ(repeat->DurationNanos(Vec{}, Vec{}, Vec{}, 1), std::int64_t(RepeatDelay + RepeatDuration) * 5 * Ms);
}

TEST(RepeatableRepeatModeReverse) {
    TargetBasedAnimation anim(Repeatable(9, Tween(100, 0, Linear()), RepeatMode::Reverse), 0.0f, 100.0f);
    for (std::int64_t t = 0; t <= 100; ++t) CHECK_NEAR(ValueMs(anim, t), float(t), 0.01f);
    for (std::int64_t t = 100; t <= 200; ++t) CHECK_NEAR(ValueMs(anim, t), 200.0f - float(t), 0.01f);
    CHECK_EQ(ValueMs(anim, 100), 100.0f);
    CHECK_EQ(ValueMs(anim, 101), 99.0f);
    CHECK_EQ(ValueMs(anim, 200), 0.0f);
    CHECK_EQ(ValueMs(anim, 300), 100.0f);
    CHECK_EQ(ValueMs(anim, 880), 80.0f);
    CHECK_EQ(ValueMs(anim, 900), 100.0f);
    CHECK_EQ(ValueMs(anim, 901), 100.0f);
}

TEST(RepeatableInfiniteRepeat) {
    const SpecPtr shortSpec = InfiniteRepeatable(Tween(100, 0, Linear()), RepeatMode::Reverse);
    constexpr int extraLong = 1000000000;
    const SpecPtr longSpec = InfiniteRepeatable(Tween(extraLong, 0, Linear()), RepeatMode::Restart);
    constexpr auto max = std::numeric_limits<std::int64_t>::max();
    CHECK_EQ(shortSpec->DurationNanos(Vec{ 0 }, Vec{ 100 }, Vec{ 0 }, 1), max);
    CHECK_EQ(longSpec->DurationNanos(Vec{ 0 }, Vec{ 100 }, Vec{ 0 }, 1), max);
    TargetBasedAnimation repeatShort(shortSpec, 0.0f, 100.0f);
    TargetBasedAnimation repeatLong(longSpec, 0.0f, float(extraLong));
    CHECK_EQ(repeatShort.DurationNanos(), max);
    CHECK_EQ(repeatLong.DurationNanos(), max);
    CHECK(!repeatShort.IsFinishedFromNanos(100000000000000000LL));
    CHECK_EQ(repeatShort.ValueFromNanos(31 * Ms)[0], 31.0f);
    CHECK_EQ(repeatShort.ValueFromNanos(133 * Ms)[0], 67.0f);
    CHECK_NEAR(repeatLong.ValueFromNanos(31 * Ms)[0], 31.0f, 0.1f);
    CHECK_NEAR(repeatLong.ValueFromNanos((std::int64_t(extraLong) + 31) * Ms)[0], 31.0f, 0.1f);
}

TEST(RepeatableStartOffset) {
    constexpr int duration = 600, offset = duration / 2;
    TargetBasedAnimation plain(Repeatable(5, Tween(duration, 0, Linear()), RepeatMode::Restart), 0.0f, 1000.0f);
    TargetBasedAnimation delayed(Repeatable(5, Tween(duration, 0, Linear()), RepeatMode::Restart, StartOffset(offset)), 0.0f, 1000.0f);
    TargetBasedAnimation forwarded(Repeatable(5, Tween(duration, 0, Linear()), RepeatMode::Restart,
                                              StartOffset(offset, StartOffsetType::FastForward)), 0.0f, 1000.0f);
    CHECK_EQ(plain.DurationNanos(), delayed.DurationNanos() - offset * Ms);
    CHECK_EQ(plain.DurationNanos(), forwarded.DurationNanos() + offset * Ms);
    for (std::int64_t t = 0; t <= duration * 3; t += 17) CHECK_EQ(ValueMs(plain, t), ValueMs(delayed, t + offset));
    for (std::int64_t t = 0; t <= offset; t += 10) CHECK_EQ(plain.ValueFromNanos(0)[0], ValueMs(delayed, t));
    for (std::int64_t t = 0; t <= duration * 3; t += 17) CHECK_EQ(ValueMs(plain, t), ValueMs(forwarded, t - offset));
}

TEST(RepeatableStartOffsetInfinite) {
    constexpr int duration = 600, offset = 31;
    TargetBasedAnimation plain(InfiniteRepeatable(Tween(duration), RepeatMode::Restart), 0.0f, 1000.0f);
    TargetBasedAnimation delayed(InfiniteRepeatable(Tween(duration), RepeatMode::Restart, StartOffset(offset)), 0.0f, 1000.0f);
    TargetBasedAnimation forwarded(InfiniteRepeatable(Tween(duration), RepeatMode::Restart, StartOffset(offset, StartOffsetType::FastForward)),
                                   0.0f, 1000.0f);
    CHECK_EQ(plain.DurationNanos(), delayed.DurationNanos());
    CHECK_EQ(plain.DurationNanos(), forwarded.DurationNanos());
    for (std::int64_t t = 0; t <= duration * 3; t += 17) CHECK_EQ(ValueMs(plain, t), ValueMs(delayed, t + offset));
    for (std::int64_t t = 0; t <= offset; t += 10) CHECK_EQ(plain.ValueFromNanos(0)[0], ValueMs(delayed, t));
    for (std::int64_t t = 0; t <= duration * 3; t += 17) CHECK_EQ(ValueMs(plain, t), ValueMs(forwarded, t - offset));
}

TEST(RepeatableInfiniteRejectsZeroDuration) {
    CHECK_THROWS(InfiniteRepeatable(Tween(0, 0)));
    CHECK_THROWS(InfiniteRepeatable(Snap(0)));
    CHECK_THROWS(InfiniteRepeatable(Keyframes(0, { { 0, Vec{ 0 } } }, 0)));
    CHECK_THROWS(InfiniteRepeatable(KeyframesWithSpline(0, { { 0, Vec{ 0 } } }, 0)));
    CHECK_THROWS(InfiniteRepeatable(ArcAnimation(ArcMode::Below, 0, 0)));
    // VectorizedRepeatableSpec: iterations below 1.
    CHECK_THROWS(Repeatable(0, Tween(100)));
}

// KeyframeAnimationTest

TEST(KeyframesEqualsStartAndEndValues) {
    const SpecPtr k = Keyframes(400, { { 100, Vec{ 0 } }, { 200, Vec{ 0.5f } }, { 300, Vec{ 0.8f } }, { 400, Vec{ 0 } } });
    CHECK_EQ(At(k, 0), 0.0f);
    CHECK_EQ(At(k, 250), 0.65f);
    CHECK_EQ(At(k, 400), 0.0f);
}

TEST(KeyframesPossibleToOverrideStartAndEndValues) {
    const SpecPtr k = Keyframes(100, { { 0, Vec{ 1 } }, { 100, Vec{ 0 } } });
    CHECK_EQ(At(k, 0), 1.0f);
    CHECK_EQ(At(k, 100), 0.0f);
}

TEST(KeyframesWithEasingOnFullDuration) {
    const Easing easing = FastOutSlowIn();
    const SpecPtr k = Keyframes(100, { { 0, Vec{ 0 }, easing }, { 100, Vec{ 1 } } });
    CHECK_EQ(At(k, 31), easing.Transform(0.31f));
}

TEST(KeyframesEasingOnTheSecondPart) {
    const Easing easing = FastOutSlowIn();
    const SpecPtr k = Keyframes(200, { { 100, Vec{ 1 }, easing }, { 200, Vec{ 2 } } });
    CHECK_EQ(At(k, 140), 1.0f + easing.Transform(0.4f));
}

TEST(KeyframesFirstPartIsLinearWithEasingOnTheSecondPart) {
    const SpecPtr k = Keyframes(100, { { 50, Vec{ 0.5f }, FastOutSlowIn() }, { 100, Vec{ 1 } } });
    CHECK_EQ(At(k, 25), 0.25f);
}

TEST(KeyframesMultiDimensWithEasing) {
    const Easing easing = FastOutLinearIn();
    const SpecPtr k = Keyframes(400, { { 200, Vec{ 200, 300 }, easing } });
    auto lerp = [](float a, float b, float f) { return a + (b - a) * f; };
    for (int time = 0; time <= 400; time += 50) {
        float v1, v2;
        if (time < 200) {
            v1 = lerp(0, 200, time / 200.0f);
            v2 = lerp(0, 300, time / 200.0f);
        } else {
            v1 = 200;
            v2 = lerp(300, 400, easing.Transform((time - 200) / 200.0f));
        }
        const Vec v = k->ValueAt(time * Ms, Vec{ 0, 0 }, Vec{ 200, 400 }, Vec{ 0, 0 }, 2);
        CHECK_EQ(v[0], v1);
        CHECK_EQ(v[1], v2);
    }
}

TEST(KeyframesPercentageBased) {
    const SpecPtr k = Keyframes(400, { Keyframe::AtFraction(400, 0.25f, Vec{ 0 }), Keyframe::AtFraction(400, 0.5f, Vec{ 0.5f }),
                                       Keyframe::AtFraction(400, 0.75f, Vec{ 0.8f }), Keyframe::AtFraction(400, 1, Vec{ 0 }) });
    CHECK_EQ(At(k, 0), 0.0f);
    CHECK_EQ(At(k, 250), 0.65f);
    CHECK_EQ(At(k, 400), 0.0f);
}

TEST(KeyframesPercentageBasedWithEasing) {
    const SpecPtr k = Keyframes(100, { Keyframe::AtFraction(100, 0.5f, Vec{ 0.5f }, FastOutSlowIn()), Keyframe::AtFraction(100, 1, Vec{ 1 }) });
    CHECK_EQ(At(k, 25), 0.25f);
}

TEST(KeyframesOutOfRangeValuesOnly) {
    constexpr int duration = 100, delay = 200;
    const SpecPtr k = Keyframes(duration, { { -delay, Vec{ -1 } }, { -duration, Vec{ -2 } }, { duration + 50, Vec{ -3 } } }, delay);
    CHECK_EQ(At(k, 0), 0.0f);
    CHECK_EQ(At(k, 100), 0.0f);
    CHECK_EQ(At(k, 200), 0.0f);
    CHECK_EQ(At(k, delay), 0.0f);
    CHECK_EQ(At(k, duration / 2 + delay), 0.5f);
    CHECK_EQ(At(k, duration + delay), 1.0f);
    CHECK_EQ(At(k, delay + duration + 1), 1.0f);
    CHECK_EQ(At(k, delay + duration + 50), 1.0f);
}

TEST(KeyframesOutOfRangeValuesWithForcedInitialAndTarget) {
    constexpr int duration = 100, delay = 200;
    const SpecPtr k = Keyframes(duration, { { -delay, Vec{ -1 } }, { -duration, Vec{ -2 } }, { duration + 50, Vec{ -3 } },
                                            { 0, Vec{ 4 } }, { duration, Vec{ 5 } } }, delay);
    CHECK_EQ(At(k, 0), 4.0f);
    CHECK_EQ(At(k, 100), 4.0f);
    CHECK_EQ(At(k, 200), 4.0f);
    CHECK_EQ(At(k, delay), 4.0f);
    CHECK_EQ(At(k, duration / 2 + delay), 4.5f);
    CHECK_EQ(At(k, duration + delay), 5.0f);
    CHECK_EQ(At(k, delay + duration + 1), 5.0f);
    CHECK_EQ(At(k, delay + duration + 50), 5.0f);
}

TEST(KeyframesSampleSubMillisecondPositions) {
    const SpecPtr k = Keyframes(100, { { 0, Vec{ 0 } }, { 100, Vec{ 100 } } });
    CHECK_NEAR(k->ValueAt(500'000, Vec{ 0 }, Vec{ 100 }, Vec{ 0 }, 1)[0], 0.5f, 0.0001f);
    const SpecPtr delayed = Keyframes(100, { { 50, Vec{ 20 } } }, 10);
    CHECK_EQ(delayed->ValueAt(60 * Ms, {}, Vec{ 100 }, {}, 1)[0], 20.f);
    CHECK_NEAR(delayed->ValueAt(60 * Ms + 500'000, {}, Vec{ 100 }, {}, 1)[0], 20.8f, 0.0001f);
}

// PhysicsAnimationTest

TEST(SpringVelocityCalculation) {
    const SpecPtr spring = Spring();
    CHECK_EQ(VelocityMs(spring, 150, 200, 500), SpringStep(spring::DampingRatioNoBouncy, spring::StiffnessMedium, 200, 0, 500, 0.150).velocity);
}

TEST(SpringAnimationWithoutRangePreservesVelocity) {
    TargetBasedAnimation first(Spring(), 200.0f, 500.0f, 0.0f);
    const float value = ValueMs(first, 150), velocity = VelocityMs(first, 150);
    TargetBasedAnimation second(Spring(), value, value, velocity);
    const SpringMotion motion = SpringStep(spring::DampingRatioNoBouncy, spring::StiffnessMedium, value, velocity, value, 0.015);
    CHECK_EQ(ValueMs(second, 15), motion.value);
    CHECK_EQ(VelocityMs(second, 15), motion.velocity);
}

TEST(SpringDurationsByDamping) {   // testCriticallydampedDuration / Overdamped / Underdamped
    auto duration = [](float damping) { return DurationMs(TargetBasedAnimation(Spring(damping, 100, 1), 100.0f, 0.0f, 3000.0f)); };
    CHECK_EQ(duration(1), std::int64_t(811));
    CHECK_EQ(duration(5), std::int64_t(4830));
    CHECK_EQ(duration(0.5f), std::int64_t(1206));
}

TEST(SpringEndSnapping) {
    TargetBasedAnimation anim(Spring(), 0.0f, 100.0f, 0.0f);
    CHECK_EQ(anim.VelocityFromNanos(anim.DurationNanos())[0], 0.0f);
    CHECK_EQ(anim.ValueFromNanos(anim.DurationNanos())[0], 100.0f);
}

TEST(SpringNanosecondPrecision) {
    const SpecPtr spring = Spring();
    const Vec from{ 0 }, to{ 100 }, v0{ 0 };
    CHECK(spring->ValueAt(500'000, from, to, v0, 1)[0] > spring->ValueAt(0, from, to, v0, 1)[0]);
    CHECK(spring->VelocityAt(500'000, from, to, v0, 1)[0] > 0.0f);
    CHECK(spring->DurationNanos(from, to, v0, 1) % Ms != 0);
}

TEST(SpringVectorAnimationDurationAndValues) {   // per-component springs, the slowest sets the duration
    const SpecPtr spring = Spring(spring::DampingRatioNoBouncy, spring::StiffnessMedium, 1);
    const Vec from{ 100, 100, 100 }, to{ 0, 0, 0 }, v0{};
    const std::int64_t duration = spring->DurationNanos(from, to, v0, 3) / Ms;
    CHECK_EQ(duration, spring->DurationNanos(Vec{ 100 }, Vec{ 0 }, Vec{ 0 }, 1) / Ms);
    for (std::int64_t t = 0; t < duration; ++t) {
        const Vec v = spring->ValueAt(t * Ms, from, to, v0, 3);
        const float one = ValueMs(spring, t, 100, 0);
        CHECK_NEAR(v[0], one, Epsilon);
        CHECK_NEAR(v[2], one, Epsilon);
    }
}

TEST(SpringDurationWithZeroDampingRatio) {
    const Vec initial{ 100 }, target{ 0 }, velocity{ 0 };
    const std::int64_t infinite = Spring(0, spring::StiffnessMedium, 1)->DurationNanos(initial, target, velocity, 1);
    constexpr auto max = std::numeric_limits<std::int64_t>::max();
    CHECK(max > infinite);
    CHECK(infinite > max - 1'000'000);
    CHECK(infinite > 0);
    CHECK(infinite > Spring(0.001f, spring::StiffnessMedium, 1)->DurationNanos(initial, target, velocity, 1));
}

TEST(InterruptionAwareSpecKeepsBothSpecs) {
    const SpecPtr forward = Tween(300), interruption = Spring(spring::DampingRatioNoBouncy, spring::StiffnessLow);
    InterruptionAwareSpec combined(forward, interruption);
    CHECK(combined.animationSpec == forward);
    CHECK(combined.interruptionSpec == interruption);
    InterruptionAwareSpec self(forward, nullptr);
    CHECK(self.animationSpec == forward);
    CHECK(self.interruptionSpec == forward);
}

// DecayAnimationTest

TEST(ExponentialDecaySamplesAndFinishes) {
    auto decay = std::make_shared<ExponentialDecay>(1.0f, 2.0f);
    constexpr float start = 200, velocity0 = -800;
    DecayAnimation anim(decay, start, velocity0);
    const float finish = anim.ValueFromNanos(std::numeric_limits<std::int32_t>::max())[0];
    const std::int64_t finishNanos = anim.DurationNanos();
    for (std::int64_t ms = 0; ms <= 4000; ms += 200) {
        const std::int64_t t = ms * Ms;
        const float value = decay->ValueAt(t, start, velocity0), velocity = decay->VelocityAt(t, start, velocity0);
        const bool finished = t >= finishNanos;
        CHECK(finished == anim.IsFinishedFromNanos(t));
        if (!finished) {
            CHECK(std::abs(velocity) >= 2.0f);
            CHECK_NEAR(value, anim.ValueFromNanos(t)[0], Epsilon);
            CHECK_NEAR(velocity, anim.VelocityFromNanos(t)[0], Epsilon);
        } else {
            CHECK(std::abs(velocity) < 2.0f);
            CHECK_NEAR(finish, anim.ValueFromNanos(t)[0], Epsilon);
        }
    }
}

TEST(ExponentialDecayStopsAtTheVelocityThreshold) {
    constexpr float threshold = 500, start = 2000, velocity0 = 800;
    auto withThreshold = std::make_shared<ExponentialDecay>(1.0f, threshold);
    auto none = std::make_shared<ExponentialDecay>(1.0f, 0.0f);
    constexpr std::int64_t late = std::numeric_limits<std::int32_t>::max();
    const float finish = DecayAnimation(none, start, velocity0).ValueFromNanos(late)[0];
    const float finish1 = DecayAnimation(withThreshold, start, velocity0).ValueFromNanos(late)[0];
    const float finishVelocity1 = DecayAnimation(withThreshold, start, velocity0).VelocityFromNanos(late)[0];
    CHECK_NEAR(finishVelocity1, threshold, Epsilon);
    CHECK_NEAR(DecayAnimation(none, finish1, finishVelocity1).ValueFromNanos(late)[0], finish, 2.0f);
}

TEST(ExponentialDecayNanosecondPrecision) {
    const ExponentialDecay decay;
    CHECK(decay.ValueAt(500'000, 0, 1000) > decay.ValueAt(0, 0, 1000));
    CHECK(decay.VelocityAt(500'000, 0, 1000) < decay.VelocityAt(0, 0, 1000));
    CHECK(decay.DurationNanos(0, 1000) % Ms != 0);
    CHECK_EQ(decay.DurationNanos(0, 0), std::int64_t(0));
}

// EasingUnitTest

TEST(CubicBezierEndpointsAndOvershoot) {
    CHECK_EQ(FastOutSlowIn().Transform(0), 0.0f);
    CHECK_EQ(FastOutLinearIn().Transform(1), 1.0f);
    CHECK(Easing::CubicBezier(0, 0, 0.15f, 1).Transform(0.999999f) <= 1.0f);
    CHECK(Easing::CubicBezier(0.34f, 1.56f, 0.64f, 1.0f).Transform(0.6f) > 1.0f);
}

TEST(CubicBezierSolvesSmallFractions) {
    const Easing curve = Easing::CubicBezier(0.3f, 0.0f, 0.7f, 1.0f);
    for (std::uint32_t bits : { 0x3e800000u, 0x3e000000u, 0x3d800000u, 0x3a800000u, 0x36000000u, 0x34800000u, 0x34000000u,
                                0x34210fb0u, 0x33800000u, 0x33000000u, 0x00000000u }) {
        const float t = curve.Transform(std::bit_cast<float>(bits));
        CHECK(t >= 0.0f && t <= 1.0f);
    }
}

// IsInfiniteTest

TEST(OnlyInfiniteRepeatableIsInfinite) {
    auto infinite = [](const SpecPtr& s) { return s->Infinite() && TargetBasedAnimation(s, 0.0f, 0.0f).IsInfinite(); };
    auto finite = [](const SpecPtr& s) { return !s->Infinite() && !TargetBasedAnimation(s, 0.0f, 0.0f).IsInfinite(); };
    CHECK(finite(Tween()));
    CHECK(finite(Snap()));
    CHECK(finite(Keyframes(100, {})));
    CHECK(finite(Spring()));
    CHECK(finite(Repeatable(10, Tween())));
    CHECK(infinite(InfiniteRepeatable(Tween())));
    CHECK(!DecayAnimation(std::make_shared<ExponentialDecay>(), 0, 0).IsInfinite());
}

// KeyframeSplineAnimationTest (Offset values: two components; start (0, 0), end (2, 2) unless given)

namespace {
    Vec SplineValue(const SpecPtr& s, std::int64_t ms, Vec start = { 0, 0 }, Vec end = { 2, 2 }, Vec v0 = {}) { return s->ValueAt(ms * Ms, start, end, v0, 2); }
    Vec SplineVelocity(const SpecPtr& s, std::int64_t ms, Vec start = { 0, 0 }, Vec end = { 2, 2 }, Vec v0 = {}) { return s->VelocityAt(ms * Ms, start, end, v0, 2); }
    bool Same2(const Vec& a, const Vec& b) { return a[0] == b[0] && a[1] == b[1]; }
}

TEST(KeyframesWithSplineInterpolatedValues) {
    const SpecPtr k = KeyframesWithSpline(500, { { 250, Vec{ 1, 2 } } });
    CHECK(Same2(SplineValue(k, 125), Vec{ 0.5f, 1.25f }));
    CHECK(Same2(SplineVelocity(k, 125), Vec{ 4, 10 }));
    CHECK(Same2(SplineValue(k, 375), Vec{ 1.5f, 2 }));
    CHECK(Same2(SplineVelocity(k, 375), Vec{ 4, 0 }));
    CHECK(Same2(SplineValue(k, 375, { 2, 2 }, { 0, 0 }), Vec{ 0.5f, 1.25f }));
    CHECK(Same2(SplineVelocity(k, 375, { 2, 2 }, { 0, 0 }), Vec{ -4, -10 }));
}

TEST(KeyframesWithSplinePeriodicBias) {
    auto make = [](float bias) { return KeyframesWithSpline(1000, { { 500, Vec{ 1 }, Linear() } }, 0, bias); };
    auto startVelocity = [](const SpecPtr& s) { return s->VelocityAt(1, Vec{ 0 }, Vec{ 0 }, Vec{ 0 }, 1)[0]; };
    auto endVelocity = [](const SpecPtr& s) { return s->VelocityAt(1000 * Ms, Vec{ 0 }, Vec{ 0 }, Vec{ 0 }, 1)[0]; };
    const SpecPtr regular = make(std::numeric_limits<float>::quiet_NaN()), balanced = make(0.5f), startBias = make(0), endBias = make(1);
    const float regularV0 = startVelocity(regular), regularV1 = endVelocity(regular);
    CHECK_NEAR(startVelocity(balanced), endVelocity(balanced), 0.0001f);
    CHECK_NEAR(startVelocity(startBias), endVelocity(startBias), 0.0001f);
    CHECK_NEAR(startVelocity(endBias), endVelocity(endBias), 0.001f);
    const float avg = (regularV0 + regularV1) / 2;
    CHECK_NEAR(avg, startVelocity(balanced), 0.00001f);
    CHECK_NEAR(avg, endVelocity(balanced), 0.00001f);
    CHECK_NEAR(endVelocity(startBias), regularV1, 0.00001f);
    CHECK_NEAR(startVelocity(endBias), regularV0, 0.00001f);
}

TEST(KeyframesWithSplineSampleSubMillisecondPositions) {
    const SpecPtr k = KeyframesWithSpline(500, { { 250, Vec{ 1, 2 } } });
    const Vec start{ 0, 0 }, end{ 2, 2 }, v0{};
    const auto first = k->ValueAt(500'000, start, end, v0, 2);
    CHECK(first[0] > 0 && first[1] > 0);
    CHECK(k->ValueAt(250 * Ms + 500'000, start, end, v0, 2)[0] > 1);
}

TEST(KeyframesWithSplineMultipleEasing) {
    const SpecPtr k = KeyframesWithSpline(300, { { 0, Vec{ 0, 0 }, easing::EaseInCubic() }, { 100, Vec{ 1, 1 }, easing::EaseOutCubic() },
                                                 { 200, Vec{ 2, 2 }, Linear() }, { 300, Vec{ 3, 3 }, LinearOutSlowIn() } });
    Vec v = SplineValue(k, 50);
    CHECK(v[0] < 0.5f);
    CHECK(v[1] < 0.5f);
    v = SplineValue(k, 150);
    CHECK(v[0] > 1.5f);
    CHECK(v[1] > 1.5f);
    v = SplineValue(k, 250);
    CHECK_NEAR(v[0], 2.5f, 0.001f);
    CHECK_NEAR(v[1], 2.5f, 0.001f);
}

TEST(KeyframesWithSplinePossibleToOverrideStartAndEndValues) {
    const SpecPtr k = KeyframesWithSpline(500, { { 0, Vec{ 0, 0 } }, { 250, Vec{ 1, 1 } }, { 500, Vec{ 2, 2 } } });
    CHECK(Same2(SplineValue(k, 0, { -1, -1 }, { -1, -1 }), Vec{ 0, 0 }));
    CHECK(Same2(SplineValue(k, 500, { -1, -1 }, { -1, -1 }), Vec{ 2, 2 }));
}

TEST(KeyframesWithSplineInitialVelocityIgnored) {
    const SpecPtr k = KeyframesWithSpline(500, { { 250, Vec{ 1, 1 } } });
    const Vec expected{ 4, 4 };
    CHECK(Same2(SplineVelocity(k, 0, { 0, 0 }, { 2, 2 }, { 0, 0 }), expected));
    CHECK(Same2(SplineVelocity(k, 0, { 0, 0 }, { 2, 2 }, { 100, 100 }), expected));
    CHECK(Same2(SplineVelocity(k, 10, { 0, 0 }, { 2, 2 }, { 0, 0 }), expected));
    CHECK(Same2(SplineVelocity(k, 10, { 0, 0 }, { 2, 2 }, { 100, 100 }), expected));
}

TEST(KeyframesWithSplineDelay) {
    const SpecPtr k = KeyframesWithSpline(500, { { 250, Vec{ 1, 1 } } }, 100);
    CHECK(Same2(SplineValue(k, 0, { 0, 0 }), Vec{ 0, 0 }));
    CHECK(Same2(SplineValue(k, 50, { 3, 3 }), Vec{ 3, 3 }));
    CHECK(Same2(SplineValue(k, 100, { 5, 5 }), Vec{ 5, 5 }));
    CHECK(Same2(SplineValue(k, 225), Vec{ 0.5f, 0.5f }));
    CHECK(Same2(SplineValue(k, 350), Vec{ 1, 1 }));
    CHECK(Same2(SplineValue(k, 600), Vec{ 2, 2 }));
}

// MonoSplineTest and ArcAnimationTest's graphs (drawTextGraph, with Kotlin's Float.toString)

namespace {
    std::string KotlinFloat(float v) {
        char buf[32];
        auto [end, ec] = std::to_chars(buf, buf + sizeof buf, v);
        std::string s(buf, end);
        if (s.find_first_of(".e") == std::string::npos) s += ".0";
        return s;
    }
    std::string DrawTextGraph(int dimx, int dimy, const std::vector<float>& x, const std::vector<float>& y) {
        float minX = x[0], maxX = x[0], minY = y[0], maxY = y[0];
        for (std::size_t i = 0; i < x.size(); ++i) {
            minX = std::min(minX, x[i]); maxX = std::max(maxX, x[i]);
            minY = std::min(minY, y[i]); maxY = std::max(maxY, y[i]);
        }
        std::vector<std::string> c(std::size_t(dimy), std::string(std::size_t(dimx), ' '));
        const int dimx1 = dimx - 1, dimy1 = dimy - 1;
        for (std::size_t j = 0; j < x.size(); ++j) {
            const int xp = int(float(dimx1) * (x[j] - minX) / (maxX - minX));
            const int yp = int(float(dimy1) * (y[j] - minY) / (maxY - minY));
            c[std::size_t(yp)][std::size_t(xp)] = '*';
        }
        auto round3 = [](float v) { return float(int(double(v * 1000) + 0.5)) / 1000.0f; };
        std::string ret;
        for (std::size_t i = 0; i < c.size(); ++i) {
            const float v = round3((maxY - minY) * (float(i) / (float(c.size()) - 1.0f)) + minY);
            ret += "|" + c[i] + "|";
            if (i % 5 == 0 || i == c.size() - 1) ret += " " + KotlinFloat(v);
            ret += "\n";
        }
        const std::string minStr = KotlinFloat(round3(minX)), maxStr = KotlinFloat(round3(maxX));
        std::string s = minStr + std::string(std::size_t(dimx), ' ');
        s = s.substr(0, std::size_t(dimx) - maxStr.size() + 2) + maxStr;
        return ret + s;
    }
    template<typename F> std::string Plot(F&& sample, float start, float end) {
        constexpr int count = 60;
        std::vector<float> x(count), y(count);
        for (int i = 0; i < count; ++i) {
            const float t = start + (end - start) * float(i) / float(count - 1);
            x[std::size_t(i)] = t;
            y[std::size_t(i)] = sample(t);
        }
        return DrawTextGraph(count, count / 4, x, y);
    }
    float MonoPos(const anim::detail::MonoSpline& s, float t, std::size_t j) {
        std::vector<float> out(2);
        s.Position(t, out);
        return out[j];
    }
}

TEST(MonoSplineCurveFit) {
    const anim::detail::MonoSpline spline({ 0, 5, 10 }, { { 0, 0 }, { 1, 1 }, { 2, 0 } }, std::numeric_limits<float>::quiet_NaN());
    CHECK_NEAR(MonoPos(spline, 5, 0), 1.0, 0.001);
    CHECK_NEAR(MonoPos(spline, 7, 0), 1.4, 0.001);
    CHECK_NEAR(MonoPos(spline, 7, 1), 0.744, 0.001);
}

TEST(MonoSplineStaysFlatOnFlatSegments) {
    const anim::detail::MonoSpline spline({ 0, 1, 2, 3, 4, 5 }, { { 0, 0 }, { 1, 1 }, { 1, 0 }, { 2, 0 }, { 2, 0 }, { 3, 0 } },
                                    std::numeric_limits<float>::quiet_NaN());
    for (float t : { 1.0f, 1.1f, 1.3f, 1.6f, 1.9f }) CHECK_NEAR(MonoPos(spline, t, 0), 1.0f, 0.001f);
    CHECK_NEAR(MonoPos(spline, 3.5f, 0), 2.0f, 0.001f);
    const std::string expect =
        "|***                                                         | 0.0\n"
        "|   **                                                       |\n"
        "|     **                                                     |\n"
        "|       **                                                   |\n"
        "|         ****************                                   |\n"
        "|                          **                                | 1.071\n"
        "|                            **                              |\n"
        "|                              **                            |\n"
        "|                                **                          |\n"
        "|                                  ****************          |\n"
        "|                                                   **       | 2.143\n"
        "|                                                     **     |\n"
        "|                                                       **   |\n"
        "|                                                         ** |\n"
        "|                                                           *| 3.0\n"
        "0.0                                                        5.0";
    CHECK_EQ(Plot([&](float t) { return MonoPos(spline, t, 0); }, 0, 5), expect);
}

// KeyframeArcAnimationTest (0 -> 600 over 3 s)

namespace {
    Vec Filled(float v) { return { v, v, v, v }; }
}

TEST(KeyframesArcInterpolatedValues) {
    const SpecPtr k = Keyframes(3000, { { 0, Vec{ 0, 0 }, Linear(), ArcMode::Above }, { 1000, Vec{ 200, 200 }, Linear(), ArcMode::Below },
                                        Keyframe::AtFraction(3000, 2.0f / 3.0f, Vec{ 400, 400 }, Linear(), ArcMode::Linear) });
    auto at = [&](int ms) { return k->ValueAt(ms * Ms, Filled(0), Filled(600), Filled(0), 2); };
    Vec arc = at(500);
    CHECK(arc[0] > 600 / 6.0f);
    CHECK(arc[1] < 600 / 6.0f);
    arc = at(1500);
    CHECK(arc[0] < 300);
    CHECK(arc[1] > 300);
    arc = at(2500);
    CHECK_NEAR(arc[0], 600 * 5 / 6.0f, 0.0001f);
    CHECK_NEAR(arc[1], 600 * 5 / 6.0f, 0.0001f);
}

TEST(KeyframesArcMultipleEasing) {
    const SpecPtr k = Keyframes(3000, { { 0, Vec{ 0, 0 }, easing::EaseInCubic(), ArcMode::Linear }, { 1000, Vec{ 200, 200 }, Linear(), ArcMode::Linear },
                                        Keyframe::AtFraction(3000, 2.0f / 3.0f, Vec{ 400, 400 }, easing::EaseOutCubic(), ArcMode::Linear) });
    auto at = [&](int ms) { return k->ValueAt(ms * Ms, Filled(0), Filled(600), Filled(0), 2); };
    Vec v = at(500);
    CHECK(v[0] < 100);
    CHECK(v[1] < 100);
    v = at(1500);
    CHECK_NEAR(v[0], 300, 0.0001f);
    CHECK_NEAR(v[1], 300, 0.0001f);
    v = at(2500);
    CHECK(v[0] > 500);
    CHECK(v[1] > 500);
}

// ArcAnimationTest (0 -> 300 over 1 s)

namespace {
    constexpr float ArcTarget = 300, ArcError = 0.01f;
    std::int64_t ArcPlay(float percent) { return std::int64_t(1000 * percent) * Ms; }
    Vec ArcValue(const SpecPtr& s, float percent, int dims) { return s->ValueAt(ArcPlay(percent), Filled(0), Filled(ArcTarget), Filled(0), dims); }
    Vec ArcVelocity(const SpecPtr& s, float percent, int dims) { return s->VelocityAt(ArcPlay(percent), Filled(0), Filled(ArcTarget), Filled(0), dims); }
    float ArcLinearAt(float percent) { return percent * ArcTarget; }
    // The value/velocity checks shared by ArcAbove in 2D and 3D (the first pair arcs).
    void CheckArcAbove(int dims) {
        const SpecPtr a = ArcAnimation(ArcMode::Above, 1000, 0, Linear());
        for (float p : { 0.25f, 0.5f, 0.75f }) {
            const Vec v = ArcValue(a, p, dims);
            CHECK(v[0] > ArcLinearAt(p));
            CHECK(v[1] < ArcLinearAt(p));
        }
        CHECK_NEAR(ArcTarget - ArcValue(a, 0.25f, dims)[0], ArcValue(a, 0.75f, dims)[1], ArcError);
        Vec vel = ArcVelocity(a, 0.5f, dims);
        CHECK_NEAR(vel[0], vel[1], ArcError);
        vel = ArcVelocity(a, 0, dims);
        CHECK_NEAR(0.0f, vel[1], ArcError);
        CHECK(vel[0] > ArcError);
        vel = ArcVelocity(a, 1, dims);
        CHECK_NEAR(0.0f, vel[0], ArcError);
        CHECK(vel[1] > ArcError);
    }
}

TEST(ArcAnimation2DAbove) { CheckArcAbove(2); }

TEST(ArcAnimation2DBelow) {
    const SpecPtr a = ArcAnimation(ArcMode::Below, 1000, 0, Linear());
    for (float p : { 0.25f, 0.5f, 0.75f }) {
        const Vec v = ArcValue(a, p, 2);
        CHECK(v[0] < ArcLinearAt(p));
        CHECK(v[1] > ArcLinearAt(p));
    }
    CHECK_NEAR(ArcTarget - ArcValue(a, 0.25f, 2)[1], ArcValue(a, 0.75f, 2)[0], ArcError);
    Vec vel = ArcVelocity(a, 0.5f, 2);
    CHECK_NEAR(vel[0], vel[1], ArcError);
    vel = ArcVelocity(a, 0, 2);
    CHECK_NEAR(0.0f, vel[0], ArcError);
    CHECK(vel[1] > ArcError);
    vel = ArcVelocity(a, 1, 2);
    CHECK_NEAR(0.0f, vel[1], ArcError);
    CHECK(vel[0] > ArcError);
}

TEST(ArcAnimation2DLinear) {
    const SpecPtr a = ArcAnimation(ArcMode::Linear, 1000, 0, Linear());
    for (float p : { 0.25f, 0.5f, 0.75f }) {
        const Vec v = ArcValue(a, p, 2);
        CHECK_EQ(v[0], ArcLinearAt(p));
        CHECK_EQ(v[1], ArcLinearAt(p));
        const Vec vel = ArcVelocity(a, p, 2);
        CHECK_NEAR(0.0f, vel[0] - vel[1], ArcError);
    }
}

TEST(ArcAnimation2DWithEasing) {
    const SpecPtr plain = ArcAnimation(ArcMode::Linear, 1000, 0, Linear()), eased = ArcAnimation(ArcMode::Linear, 1000, 0, FastOutSlowIn());
    Vec a = ArcValue(plain, 0.15f, 2), b = ArcValue(eased, 0.15f, 2);
    CHECK(a[0] > b[0]);
    CHECK(a[1] > b[1]);
    a = ArcValue(plain, 0.26f, 2); b = ArcValue(eased, 0.26f, 2);
    CHECK_NEAR(a[0], b[0], 1.0f);
    CHECK_NEAR(a[1], b[1], 1.0f);
    a = ArcValue(plain, 0.5f, 2); b = ArcValue(eased, 0.5f, 2);
    CHECK(a[0] < b[0]);
    CHECK(a[1] < b[1]);
}

TEST(ArcAnimation1DIsAlwaysLinear) {
    for (ArcMode mode : { ArcMode::Above, ArcMode::Below, ArcMode::Linear }) {
        const SpecPtr a = ArcAnimation(mode, 1000, 0, Linear());
        for (float p : { 0.25f, 0.5f, 0.75f }) CHECK_EQ(ArcValue(a, p, 1)[0], ArcLinearAt(p));
    }
}

TEST(ArcAnimation3DFirstPairArcs) { CheckArcAbove(3); }

TEST(ArcAnimation4DTwoPairsArc) {
    const SpecPtr a = ArcAnimation(ArcMode::Above, 1000, 0, Linear());
    for (float p : { 0.25f, 0.5f, 0.75f }) {
        const Vec v = ArcValue(a, p, 4);
        CHECK(v[0] > ArcLinearAt(p));
        CHECK(v[1] < ArcLinearAt(p));
        CHECK(v[2] > ArcLinearAt(p));
        CHECK(v[3] < ArcLinearAt(p));
    }
}

namespace {
    // A below arc from (0, 0) to (200, 400) over 5 s, plotted on one dimension.
    std::string PlotArc(int dimension, float startPercent, float endPercent) {
        const anim::detail::ArcSpline spline({ int(ArcMode::Below) }, { 0, 5 }, { { 0, 0 }, { 200, 400 } });
        return Plot([&](float t) {
            std::vector<float> out(2);
            spline.Position(t, out);
            return out[std::size_t(dimension)];
        }, 5 * startPercent, 5 * endPercent);
    }
}

TEST(ArcSplineGraphOverallCurve) {
    CHECK_EQ(PlotArc(0, 0, 1),
        "|*******************                                         | 0.0\n"
        "|                   ******                                   |\n"
        "|                          *****                             |\n"
        "|                               *****                        |\n"
        "|                                    ***                     |\n"
        "|                                       ***                  | 71.429\n"
        "|                                          ***               |\n"
        "|                                             ***            |\n"
        "|                                                **          |\n"
        "|                                                 * *        |\n"
        "|                                                    **      | 142.857\n"
        "|                                                      **    |\n"
        "|                                                        **  |\n"
        "|                                                          * |\n"
        "|                                                           *| 200.0\n"
        "0.0                                                        5.0");
    CHECK_EQ(PlotArc(1, 0, 1),
        "|****                                                        | 0.0\n"
        "|    ***                                                     |\n"
        "|       ****                                                 |\n"
        "|           ***                                              |\n"
        "|              ****                                          |\n"
        "|                  ****                                      | 142.857\n"
        "|                      ***                                   |\n"
        "|                        * ***                               |\n"
        "|                             ****                           |\n"
        "|                                 ***                        |\n"
        "|                                    ****                    | 285.714\n"
        "|                                        *****               |\n"
        "|                                             *****          |\n"
        "|                                                 * ******** |\n"
        "|                                                           *| 400.0\n"
        "0.0                                                        5.0");
}

TEST(ArcSplineGraphStartOfCurve) {
    CHECK_EQ(PlotArc(0, 0, 1.0f / 5),
        "|****************                                            | 0.0\n"
        "|                *******                                     |\n"
        "|                       *****                                |\n"
        "|                            ***                             |\n"
        "|                                ****                        |\n"
        "|                                    ***                     | 2.116\n"
        "|                                       ***                  |\n"
        "|                                          ***               |\n"
        "|                                             ***            |\n"
        "|                                                **          |\n"
        "|                                                  ***       | 4.232\n"
        "|                                                     **     |\n"
        "|                                                       **   |\n"
        "|                                                         ** |\n"
        "|                                                           *| 5.925\n"
        "0.0                                                        1.0");
    CHECK_EQ(PlotArc(1, 0, 1.0f / 5),
        "|*****                                                       | 0.0\n"
        "|     ****                                                   |\n"
        "|         ****                                               |\n"
        "|             ****                                           |\n"
        "|                 *****                                      |\n"
        "|                      ****                                  | 34.515\n"
        "|                          ****                              |\n"
        "|                              * **                          |\n"
        "|                                  ****                      |\n"
        "|                                      *****                 |\n"
        "|                                           ****             | 69.029\n"
        "|                                               ****         |\n"
        "|                                                   ****     |\n"
        "|                                                       **** |\n"
        "|                                                           *| 96.641\n"
        "0.0                                                        1.0");
}

TEST(ArcSplineGraphEndOfCurve) {
    CHECK_EQ(PlotArc(0, 4.0f / 5, 1),
        "|******                                                      | 113.9\n"
        "|      ****                                                  |\n"
        "|          ****                                              |\n"
        "|              **** *                                        |\n"
        "|                    ****                                    |\n"
        "|                        ****                                | 144.65\n"
        "|                            ***                             |\n"
        "|                               *****                        |\n"
        "|                                    * **                    |\n"
        "|                                        ****                |\n"
        "|                                            ****            | 175.4\n"
        "|                                                * *         |\n"
        "|                                                   ****     |\n"
        "|                                                       ** **|\n"
        "|                                                            | 200.0\n"
        "4.0                                                        5.0");
    CHECK_EQ(PlotArc(1, 4.0f / 5, 1),
        "|***                                                         | 361.036\n"
        "|   ***                                                      |\n"
        "|      **                                                    |\n"
        "|        ***                                                 |\n"
        "|          ***                                               |\n"
        "|             ***                                            | 374.952\n"
        "|                ** *                                        |\n"
        "|                    ***                                     |\n"
        "|                       ***                                  |\n"
        "|                          ****                              |\n"
        "|                             ****                           | 388.868\n"
        "|                                 **** *                     |\n"
        "|                                       ******               |\n"
        "|                                             **** ******* * |\n"
        "|                                                           *| 400.0\n"
        "4.0                                                        5.0");
}
