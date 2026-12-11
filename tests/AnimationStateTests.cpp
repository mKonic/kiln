// animation-core's low-level pieces: Animation objects sampled by time, AnimationState with
// animateTo / animateDecay and a cancellable scope, DeferredTargetAnimation.
#include "Check.h"
#include <vector>
#include <kiln/Function.h>

#include "kiln/animation/Animation.h"

#include <cmath>

using namespace kiln;
using namespace kiln::anim;

namespace {
    void Frames(int n, std::int64_t& t) { for (int i = 0; i < n; ++i) rt::Dispatcher::Main().RunFrame(t += 16'000'000); }
}

TEST(TargetBasedAndDecayAnimationsSampleByTime) {
    TargetBasedAnimation tween(Tween(100, 0, Linear()), 0.0f, 10.0f);
    CHECK_EQ(tween.DurationNanos(), std::int64_t(100'000'000));
    CHECK(std::abs(tween.ValueFromNanos(50'000'000)[0] - 5) < 0.01f);
    CHECK(std::abs(tween.VelocityFromNanos(50'000'000)[0] - 100) < 1.0f);   // 10 per 0.1 s
    CHECK_EQ(tween.ValueFromNanos(200'000'000)[0], 10.0f);
    CHECK(tween.IsFinishedFromNanos(100'000'000));
    DecayAnimation decay(std::make_shared<ExponentialDecay>(), 0, 1000);
    CHECK(decay.TargetValue()[0] > 0);
    CHECK_EQ(decay.ValueFromNanos(decay.DurationNanos())[0], decay.TargetValue()[0]);
    CHECK(decay.VelocityFromNanos(0)[0] > 900);
}

TEST(AnimationStateAnimatesAndCancels) {
    std::int64_t t = 0;
    AnimationState state(0.0f);
    int frames = 0;
    auto job = rt::Launch(rt::Dispatcher::Main(), AnimateTo(state, 100.0f, Tween(160, 0, Linear()), false, [&](AnimationScope&) { ++frames; }));
    Frames(5, t);
    CHECK(state.IsRunning());
    CHECK(state.Float() > 0 && state.Float() < 100);
    Frames(20, t);
    CHECK(!state.IsRunning());
    CHECK_EQ(state.Float(), 100.0f);
    CHECK(frames >= 10);
    // The block cancels a decay part way: the value and the velocity of that frame stay
    // (updateState runs before the block; animateScrollToItem continues from that velocity).
    AnimationState fling(0.0f, 2000.0f);
    auto job2 = rt::Launch(rt::Dispatcher::Main(), AnimateDecay(fling, std::make_shared<ExponentialDecay>(), false, [](AnimationScope& s) {
        if (s.value[0] > 50) s.CancelAnimation();
    }));
    Frames(60, t);
    CHECK(!fling.IsRunning());
    CHECK(fling.Float() > 50);
    CHECK(fling.Velocity()[0] > 0.0f && fling.Velocity()[0] < 2000.0f);
}

TEST(DeferredTargetAnimationSnapsThenAnimates) {
    std::int64_t t = 0;
    DeferredTargetAnimation a;
    CHECK(!a.PendingTarget().has_value());
    CHECK_EQ(a.UpdateTarget(10.0f), 10.0f);   // the first target snaps
    CHECK(a.IsIdle());
    CHECK_EQ(a.UpdateTarget(50.0f, Tween(100, 0, Linear())), 10.0f);   // a new one animates
    CHECK(!a.IsIdle());
    Frames(3, t);
    const float mid = a.UpdateTarget(50.0f);
    CHECK(mid > 10 && mid < 50);
    Frames(20, t);
    CHECK_EQ(a.UpdateTarget(50.0f), 50.0f);
    CHECK(a.IsIdle());
}

TEST(InfiniteAnimationFramesGoThroughThePolicy) {
    std::int64_t t = 0;
    std::int64_t got = -1;
    auto frame = [&]() -> rt::Task<> { got = co_await WithInfiniteAnimationFrameMillis(); };
    // No policy: the next frame's time.
    auto job = rt::Launch(rt::Dispatcher::Main(), frame());
    Frames(1, t);
    CHECK_EQ(got, std::int64_t(16));
    // A policy sees each request and may run the frame block (here it counts and passes through).
    struct Counting final : InfiniteAnimationPolicy {
        int calls = 0;
        rt::Task<std::int64_t> OnInfiniteOperation(kiln::Function<rt::Task<std::int64_t>()> block) override {
            ++calls;
            co_return co_await block();
        }
    } policy;
    SetInfiniteAnimationPolicy(&policy);
    auto job2 = rt::Launch(rt::Dispatcher::Main(), frame());
    Frames(1, t);
    SetInfiniteAnimationPolicy(nullptr);
    CHECK_EQ(policy.calls, 1);
    CHECK_EQ(got, std::int64_t(32));

    Animatable repeating(0.0f), finite(0.0f);
    AnimationState state(0.0f);
    auto spec = InfiniteRepeatable(Tween(100, 0, Linear()));
    auto done = [](Animatable& a, SpecPtr animation) -> rt::Task<> { co_await a.AnimateTo(1.0f, std::move(animation)); };
    SetInfiniteAnimationPolicy(&policy);
    auto repeatingJob = rt::Launch(rt::Dispatcher::Main(), done(repeating, spec));
    auto finiteJob = rt::Launch(rt::Dispatcher::Main(), done(finite, Tween(16, 0, Linear())));
    int stateFrames = 0;
    auto stateJob = rt::Launch(rt::Dispatcher::Main(), AnimateTo(state, 1.0f, spec, false, [&](AnimationScope& scope) {
        if (++stateFrames == 2) scope.CancelAnimation();
    }));
    Frames(2, t);
    repeatingJob.Cancel();
    SetInfiniteAnimationPolicy(nullptr);
    CHECK_EQ(policy.calls, 6);   // one helper frame, three repeating requests, two AnimationState requests
    CHECK(finiteJob.Done() && stateJob.Done());
    CHECK_EQ(finite.Float(), 1.0f);
    CHECK(repeating.Float() > 0 && repeating.Float() < 1);
    CHECK(!repeating.IsRunning());
}

// AnimationScope.toAnimationState, VectorizedAnimationSpec.getEndVelocity, atFraction and
// Animatable lowerBound / upperBound.
TEST(AnimationCoreAccessors) {
    std::int64_t t = 0;
    AnimationState state(Vec{ 0, 0 }, {}, 2);
    std::unique_ptr<AnimationState> copy;
    auto job = rt::Launch(rt::Dispatcher::Main(), AnimateTo(state, Vec{ 10, 20 }, Tween(160, 0, Linear()), false, [&](AnimationScope& s) {
        if (!copy) copy = s.ToAnimationState();
    }));
    Frames(20, t);
    CHECK(copy != nullptr);
    CHECK_EQ(copy->Dims(), 2);
    CHECK(copy->IsRunning());
    CHECK(copy->LastFrameTimeNanos() > 0);
    // The velocity at the end of the duration: a linear tween over 100 ms keeps 100 per second.
    auto tw = Tween(100, 0, Linear());
    CHECK_EQ(tw->EndVelocity(Vec{ 0 }, Vec{ 10 }, Vec{}, 1)[0], tw->VelocityAt(100'000'000, Vec{ 0 }, Vec{ 10 }, Vec{}, 1)[0]);
    CHECK(std::abs(Spring()->EndVelocity(Vec{ 0 }, Vec{ 10 }, Vec{}, 1)[0]) < 1);
    CHECK(std::abs(Tween(100, 0, Linear())->VelocityAt(50'000'000, Vec{ 0 }, Vec{ 10 }, Vec{}, 1)[0] - 100) < 1);
    Keyframe k = Keyframe::AtFraction(300, 0.5f, Vec{ 1 });
    CHECK_EQ(k.timeMillis, 150);
    CHECK_EQ(Keyframe::AtFraction(301, 0.5f, Vec{ 1 }).timeMillis, 151);   // 150.5 rounds up
    Animatable a(0.0f);
    CHECK(!a.LowerBound().has_value());
    a.UpdateBounds(Vec{ -1 }, Vec{ 1 });
    CHECK_EQ((*a.UpperBound())[0], 1.0f);
    CHECK_EQ((*a.LowerBound())[0], -1.0f);
}

TEST(SequentialAnimationStartsAtTheLastFrame) {
    // animateTo(sequentialAnimation = true): the first frame runs at once, at the state's last
    // frame time; without it, the first frame waits for the next one (and plays time 0 there).
    std::int64_t t = 0;
    AnimationState state(0.0f);
    std::vector<std::int64_t> frames;
    auto first = rt::Launch(rt::Dispatcher::Main(), AnimateTo(state, 100.0f, Tween(160, 0, Linear()), false, [&](AnimationScope& s) {
        if (s.value[0] >= 50) s.CancelAnimation();
    }));
    Frames(20, t);
    CHECK(!first.Active());
    const std::int64_t last = state.LastFrameTimeNanos();
    const float from = state.Float();
    auto second = rt::Launch(rt::Dispatcher::Main(), AnimateTo(state, 200.0f, Tween(160, 0, Linear()), true, [&](AnimationScope& s) {
        frames.push_back(s.lastFrameTimeNanos);
    }));
    CHECK_EQ(frames.size(), std::size_t(1));   // before any new frame
    if (!frames.empty()) CHECK_EQ(frames[0], last);
    CHECK_EQ(state.Float(), from);
    Frames(1, t);
    CHECK_EQ(frames.size(), std::size_t(2));
    CHECK(state.Float() > from);   // 16 ms in, not time 0 again
    Frames(20, t);
    CHECK_EQ(state.Float(), 200.0f);
}
