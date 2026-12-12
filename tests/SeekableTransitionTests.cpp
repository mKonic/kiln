// animation-core's SeekableTransitionStateTest (androidDeviceTest), with the seekable cases of
// TransitionTest and DurationScaleTransitionTest at the end, ported case by case to a
// harness that keeps the test clock's rules: with autoAdvance off nothing recomposes or animates
// until a frame (16 ms), and waitForIdle only runs what is dispatched (and draws); with it on,
// waitForIdle runs frames until nothing is pending. Values upstream reads in drawBehind are read
// in a draw step after the frame's recomposition and on idle, never in composition, so reading
// them does not recompose the transition's children.
#include "Check.h"
#include <kiln/Function.h>

#include "kiln/animation/Animation.h"
#include "kiln/foundation/AnimatedVisibility.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Subcompose.h"
#include "kiln/foundation/Transition.h"
#include "kiln/runtime/CoroutineScope.h"
#include "kiln/runtime/SnapshotFlow.h"
#include "kiln/ui/LayoutNode.h"

#include <cmath>
#include <deque>
#include <map>
#include <set>

using namespace kiln;
using namespace kiln::foundation;

namespace {
    constexpr std::int64_t Ms = 1'000'000;
    enum class AnimStates { From, To, Other };
    using Seg = Transition<AnimStates>::Segment;
    using St = SeekableTransitionState<AnimStates>;

    // createComposeRule with its MainTestClock.
    struct Rule {
        ui::Owner owner;
        rt::Dispatcher& d = rt::Dispatcher::Main();
        rt::Composition composition{ owner.Root(), d };
        std::int64_t now = 0;
        bool autoAdvance = true;
        Rule() { static std::int64_t next = 9'000'000 * Ms; now = next; next += 100'000 * Ms; }
        void SetContent(kiln::Function<void()> content) { composition.SetContent(std::move(content)); composition.Recompose(); Draw(); d.RunPending(); WaitForIdle(); }
        // drawBehind { out = value.value }: read after the frame's recomposition, outside it.
        std::map<const void*, kiln::Function<void()>> drawn;
        void Draw() { for (auto& [out, read] : drawn) read(); }
        // One frame: the frame callbacks (animations), then the recomposition, then what it
        // dispatched (effects).
        // wallOffset: time the frames' clock has lost to work on the main thread (the wall-clock
        // MonotonicFrameClock wrappers upstream). layout: measure and lay out after recomposing.
        std::int64_t wallOffset = 0;
        bool layout = false;
        void Frame() {
            now += 16 * Ms;
            d.RunFrame(now + wallOffset);
            composition.Recompose();
            if (layout) owner.MeasureAndLayout({ 400, 600 });
            Draw();
            d.RunPending();
        }
        void AdvanceTimeByFrame() { Frame(); }
        // advanceTimeBy(ms): whole frames, rounded up.
        void AdvanceTimeBy(std::int64_t ms) { for (std::int64_t i = 0; i < (ms + 15) / 16; ++i) Frame(); }
        // Draws are not on the test clock (the Choreographer draws an invalidated view), so
        // idle redraws what changed.
        void WaitForIdle() {
            d.RunPending();
            Draw();
            if (!autoAdvance) return;
            for (int i = 0; i < 20000 && (composition.HasInvalidations() || rt::Observation::HasPendingChanges() || d.HasFrameWaiters()); ++i) Frame();
        }
        // runOnUiThread { scope.launch/async { ... } }
        // The rememberCoroutineScope: it holds what it launched (a dropped rt::Job cancels).
        std::deque<rt::Job> jobs;
        rt::Job& Launch(rt::Task<> task) {
            rt::Job& job = jobs.emplace_back(rt::Launch(d, std::move(task)));
            d.RunPending();
            return job;
        }
    };

    anim::SpecPtr Linear(int ms = 300) { return anim::Tween(ms, 0, anim::Linear()); }
    kiln::Function<anim::SpecPtr(const Seg&)> LinearSpec(int ms = 300) { return [ms](const Seg&) { return Linear(ms); }; }
    int FromTo(AnimStates s) { return s == AnimStates::From ? 0 : 1000; }
    int OtherOnly(AnimStates s) { return s == AnimStates::Other ? 1000 : 0; }
    int Three(AnimStates s) { return s == AnimStates::From ? 0 : s == AnimStates::To ? 1000 : 2000; }

    rt::Task<> SeekTask(St* s, float f, std::optional<AnimStates> target = std::nullopt) { co_await s->SeekTo(f, target); }
    rt::Task<> AnimateTask(St* s, std::optional<AnimStates> target = std::nullopt, anim::SpecPtr spec = nullptr) { co_await s->AnimateTo(target, std::move(spec)); }
    rt::Task<> SnapTask(St* s, AnimStates target) { co_await s->SnapTo(target); }
    rt::Task<> AnimateTask2(SeekableTransitionState<int>* s) { co_await s->AnimateTo(); }
    rt::Task<> SeekThenAnimate(St* s, float f, AnimStates seekTarget, AnimStates animateTarget) {
        co_await s->SeekTo(f, seekTarget);
        co_await s->AnimateTo(animateTarget);
    }
    rt::Task<> SnapThenAnimate(St* s, AnimStates snapTarget, AnimStates animateTarget) {
        co_await s->SnapTo(snapTarget);
        co_await s->AnimateTo(animateTarget);
    }
    // LaunchedEffect(seekableTransitionState) { ... }
    void EffectSeekToStart(St& s) {
        St* sp = &s;
        rt::Composition::Current()->LaunchedEffect(rt::Keys(reinterpret_cast<std::uintptr_t>(sp)), [sp] { return SeekTask(sp, 0, AnimStates::To); });
    }

    // The three values of the third-state tests.
    // val v = transition.animateInt(...); Box(Modifier.drawBehind { out = v.value })
    void DrawnInt(Rule& rule, Transition<AnimStates>& t, int (*valueOf)(AnimStates), kiln::Function<anim::SpecPtr(const Seg&)> spec, int& out, rt::Key key = {}) {
        const AnimatedValue<int> value = AnimateValueState<int, AnimStates>(t, converters::Int(), [valueOf](const AnimStates& s) { return valueOf(s); }, std::move(spec), key);
        int* o = &out;
        rule.drawn[o] = [value, o] { *o = value.Value(); };
    }
    struct Three3 { int v1 = -1, v2 = -1, v3 = -1; Transition<AnimStates>* t = nullptr; };
    void ComposeThree(Rule& rule, St& s, Three3& out) {
        auto& t = UpdateTransition(s);
        out.t = &t;
        DrawnInt(rule, t, FromTo, LinearSpec(), out.v1, rt::Key("v1"));
        DrawnInt(rule, t, OtherOnly, LinearSpec(), out.v2, rt::Key("v2"));
        DrawnInt(rule, t, Three, LinearSpec(), out.v3, rt::Key("v3"));
    }
    int ZeroOneTwo(AnimStates st) { return st == AnimStates::From ? 0 : st == AnimStates::Other ? 2000 : 1000; }
    // A drawn value for 0 / 1000 / 2000 targets with a 1000 ms tween.
    void ThreeValues(Rule& rule, St& s, int& out) { DrawnInt(rule, UpdateTransition(s), ZeroOneTwo, LinearSpec(1000), out); }
}

TEST(SeekableTransitionSegmentSettlesOnlyAfterFinishing) {
    St state(AnimStates::From);
    Transition<AnimStates>* t = nullptr;
    int value = -1;
    Rule rule;
    rule.SetContent([&] {
        EffectSeekToStart(state);
        t = &UpdateTransition(state);
        DrawnInt(rule, *t, FromTo, LinearSpec(), value);
    });
    auto run = [&](rt::Task<> task) { rule.Launch(std::move(task)); rule.WaitForIdle(); };
    run(SeekTask(&state, 0.5f));
    const auto& first = t->CurrentSegment();
    CHECK(first.IsTransitioningTo(AnimStates::From, AnimStates::To));
    CHECK_EQ(value, 500);
    run(AnimateTask(&state));
    CHECK(state.CurrentState() == AnimStates::To);
    CHECK(first.IsTransitioningTo(AnimStates::To, AnimStates::To));
    run(SnapTask(&state, AnimStates::Other));
    CHECK(state.CurrentState() == AnimStates::Other);
    CHECK(t->CurrentSegment().IsTransitioningTo(AnimStates::Other, AnimStates::Other));
    run(SeekTask(&state, 0.5f, AnimStates::To));
    const auto& second = t->CurrentSegment();
    CHECK(second.IsTransitioningTo(AnimStates::Other, AnimStates::To));
    run(SnapTask(&state, AnimStates::To));
    CHECK(state.CurrentState() == AnimStates::To);
    CHECK(second.IsTransitioningTo(AnimStates::To, AnimStates::To));
    run(SeekTask(&state, 0.5f, AnimStates::From));
    CHECK(t->CurrentSegment().IsTransitioningTo(AnimStates::To, AnimStates::From));
    run(SnapTask(&state, AnimStates::To));
    CHECK(state.CurrentState() == AnimStates::To);
    CHECK(state.TargetState() == AnimStates::To);
    CHECK(t->CurrentSegment().IsTransitioningTo(AnimStates::To, AnimStates::To));
}

TEST(SeekableSeekFraction) {
    St state(AnimStates::From);
    int value = -1;
    Rule rule;
    rule.SetContent([&] {
        EffectSeekToStart(state);
        auto& t = UpdateTransition(state);
        value = AnimateInt<AnimStates>(t, FromTo, LinearSpec());
    });
    CHECK_EQ(value, 0);
    for (float f : { 0.5f, 1.0f, 0.5f, 0.0f }) {
        rule.Launch(SeekTask(&state, f));
        CHECK_EQ(state.Fraction(), f);
        rule.WaitForIdle();
        CHECK_EQ(value, int(std::lround(1000 * f)));
    }
}

TEST(SeekableAnimateToTarget) {
    St state(AnimStates::From);
    int value = -1;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] {
        EffectSeekToStart(state);
        auto& t = UpdateTransition(state);
        value = AnimateInt<AnimStates>(t, FromTo, LinearSpec());
    });
    rule.AdvanceTimeByFrame();   // wait for composition after seekTo()
    rt::Job& deferred1 = rule.Launch(AnimateTask(&state));
    rule.AdvanceTimeByFrame();   // one frame to set the start time
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(state.Fraction() > 0);
    float progress = state.Fraction();
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(state.Fraction() > progress);
    // Interrupt the progress.
    rule.Launch(SeekTask(&state, 0.5f));
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(deferred1.Cancelled());
    CHECK_EQ(state.Fraction(), 0.5f);   // stopped animating after seeking
    CHECK_EQ(value, 500);
    // Continue from the same place.
    rt::Job& deferred2 = rule.Launch(AnimateTask(&state));
    rule.WaitForIdle();
    rule.AdvanceTimeByFrame();   // one frame to set the start time
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(state.Fraction() > 0.5f);
    CHECK(state.Fraction() < 1);
    rule.AdvanceTimeBy(5000);
    rule.WaitForIdle();
    CHECK(deferred2.Done() && !deferred2.Cancelled());
    CHECK_EQ(state.Fraction(), 0.0f);
    CHECK_EQ(value, 1000);
}

TEST(SeekableUpdatedTransition) {
    // The total duration includes AnimatedContent's 1000 ms fades.
    SeekableTransitionState<std::uint64_t> state(0);
    int value = -1;
    std::int64_t duration = -1;
    auto* sp = &state;
    Rule rule;
    rule.SetContent([&] {
        rt::Composition::Current()->LaunchedEffect(rt::Keys(1), [sp]() -> rt::Task<> { return [](decltype(sp) s) -> rt::Task<> { co_await s->SeekTo(0, 1); }(sp); });
        auto& t = UpdateTransition(state);
        value = AnimateInt<std::uint64_t>(t, [](std::uint64_t s) { return s == 0 ? 0 : 1000; },
                                          [](const Transition<std::uint64_t>::Segment&) { return Linear(200); });
        AnimatedContent(t, Modifier{}, [](rt::Key k) { if (k.value == 1) Box(SizeMod(Modifier{}, ui::Dp(100), ui::Dp(100))); },
                        [](AnimatedContentTransitionScope&) { return TogetherWith(FadeIn(Linear(1000)), FadeOut(Linear(1000))); });
        duration = t.Core().TotalDurationNanos();
    });
    CHECK_EQ(duration, 1000 * Ms);
    CHECK_EQ(state.Fraction(), 0.0f);
    auto seek = [&](float f) {
        rule.Launch([](decltype(sp) s, float fr) -> rt::Task<> { co_await s->SeekTo(fr); }(sp, f));
        rule.WaitForIdle();
    };
    seek(0.5f);   // the middle
    CHECK_EQ(value, 1000);
    CHECK_EQ(state.Fraction(), 0.5f);
    seek(1);      // the end
    CHECK_EQ(value, 1000);
    CHECK_EQ(state.Fraction(), 1.0f);
    seek(0.1f);   // part way through the value
    CHECK_EQ(value, 500);
    CHECK_EQ(state.Fraction(), 0.1f);
}

TEST(SeekableRepeatAnimate) {
    St state(AnimStates::From);
    int value = -1;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] {
        auto& t = UpdateTransition(state);
        value = AnimateInt<AnimStates>(t, FromTo, LinearSpec());
    });
    rt::Job& deferred1 = rule.Launch(AnimateTask(&state, AnimStates::To));
    rule.AdvanceTimeByFrame();   // one frame to set the start time
    rule.AdvanceTimeByFrame();
    // Running the same animation again cancels the running one.
    rt::Job& deferred2 = rule.Launch(AnimateTask(&state));
    rule.WaitForIdle();
    rule.AdvanceTimeByFrame();
    CHECK(deferred1.Cancelled());
    CHECK(!deferred2.Cancelled());
    // Seeking cancels the animation.
    rt::Job& deferred3 = rule.Launch(SeekTask(&state, 0.25f));
    rule.WaitForIdle();
    rule.AdvanceTimeByFrame();
    CHECK(deferred2.Cancelled());
    CHECK(!deferred3.Cancelled());
    CHECK(deferred3.Done());
    // Start the animation again.
    rt::Job& deferred4 = rule.Launch(AnimateTask(&state));
    rule.WaitForIdle();
    rule.AdvanceTimeByFrame();
    CHECK(!deferred4.Cancelled());
    (void)value;
}

TEST(SeekableSegmentInitialized) {
    St state(AnimStates::From);
    std::optional<Seg> segment;
    Rule rule;
    rule.SetContent([&] {
        EffectSeekToStart(state);
        auto& t = UpdateTransition(state);
        AnimateInt<AnimStates>(t, FromTo, [](const Seg& s) { return s.initialState == s.targetState ? anim::Snap() : Linear(); });
        segment = t.CurrentSegment();
    });
    CHECK(segment->initialState == AnimStates::From);
    CHECK(segment->targetState == AnimStates::To);
}

TEST(SeekableSeekThirdState) {
    // In the middle of seeking from From to To, seek to Other.
    St state(AnimStates::From);
    Three3 v;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] { EffectSeekToStart(state); ComposeThree(rule, state, v); });
    rule.AdvanceTimeByFrame();   // let seekTo() run
    rule.WaitForIdle();
    CHECK_EQ(v.v1, 0);
    CHECK_EQ(v.v2, 0);
    CHECK_EQ(v.v3, 0);
    rule.Launch(SeekTask(&state, 0.5f));   // seek half way
    CHECK_EQ(state.Fraction(), 0.5f);
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK_EQ(v.v1, 500);
    CHECK_EQ(v.v2, 0);
    CHECK_EQ(v.v3, 500);
    // A seek to a new state: it won't complete until the initial state animated to To.
    rt::Job& seekTo = rule.Launch(SeekTask(&state, 0, AnimStates::Other));
    rule.AdvanceTimeByFrame();   // must recompose to Other
    rule.WaitForIdle();
    CHECK(state.TargetState() == AnimStates::Other);
    // The first frame only gathers the animation's start.
    CHECK_EQ(v.v1, 500);
    CHECK_EQ(v.v2, 0);
    CHECK_EQ(v.v3, 500);
    // The initial value animation continues, linearly.
    rule.AdvanceTimeBy(80);
    rule.WaitForIdle();
    CHECK_NEAR(float(v.v1), 500 + 500.0f * 80 / 150, 1.0f);
    CHECK_EQ(v.v2, 0);
    CHECK_NEAR(float(v.v3), 500 + 500.0f * 80 / 150, 1.0f);
    auto seekHalf = [](St* s) -> rt::Task<> { co_await s->SeekTo(0.5f); CHECK_EQ(s->Fraction(), 0.5f); };
    rt::Job& seekToFraction = rule.Launch(seekHalf(&state));
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    const float expected1 = 500 + 500.0f * 96 / 150;
    CHECK_NEAR(float(v.v1), expected1, 1.0f);
    CHECK_EQ(v.v2, 500);
    CHECK_NEAR(float(v.v3), expected1 + 0.5f * (2000 - expected1), 1.0f);
    // To the end of the seekTo() animation.
    rule.AdvanceTimeBy(5000);
    CHECK(seekToFraction.Done());
    CHECK(seekTo.Cancelled());
    rule.WaitForIdle();
    // Initial values 1000/0/1000, targets 1000/1000/2000, at 0.5.
    CHECK_EQ(v.v1, 1000);
    CHECK_EQ(v.v2, 500);
    CHECK_EQ(v.v3, 1500);
    rule.Launch(SeekTask(&state, 1));
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK_EQ(v.v1, 1000);
    CHECK_EQ(v.v2, 1000);
    CHECK_EQ(v.v3, 2000);
}

TEST(SeekableInterruptAnimationWithSeekThirdState) {
    // In the middle of animating from From to To, seek to Other.
    St state(AnimStates::From);
    Three3 v;
    St* sp = &state;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] {
        rt::Composition::Current()->LaunchedEffect(rt::Keys(1), [sp] { return AnimateTask(sp, AnimStates::To); });
        ComposeThree(rule, state, v);
    });
    rule.AdvanceTimeByFrame();   // lock in the animation start time
    rule.WaitForIdle();
    CHECK_NEAR(state.Fraction(), 0.0f, 0.01f);
    CHECK_EQ(v.v1, 0);
    CHECK_EQ(v.v2, 0);
    CHECK_EQ(v.v3, 0);
    rule.AdvanceTimeBy(160);   // around half way: 160/300
    rule.WaitForIdle();
    CHECK_NEAR(state.Fraction(), 0.53f, 0.01f);
    CHECK_NEAR(float(v.v1), 533, 1.0f);
    CHECK_EQ(v.v2, 0);
    CHECK_NEAR(float(v.v3), 533, 1.0f);
    // To Other: this won't finish until the animation finishes.
    rt::Job& seekTo = rule.Launch(SeekTask(&state, 0, AnimStates::Other));
    rule.WaitForIdle();
    CHECK_NEAR(float(v.v1), 533, 1.0f);   // nothing changed yet
    CHECK_EQ(v.v2, 0);
    CHECK_NEAR(float(v.v3), 533, 1.0f);
    rule.AdvanceTimeBy(32);   // 192/300
    rule.WaitForIdle();
    CHECK_NEAR(float(v.v1), 640, 1.0f);
    CHECK_EQ(v.v2, 0);
    CHECK_NEAR(float(v.v3), 640, 1.0f);
    auto seekHalf = [](St* s) -> rt::Task<> { co_await s->SeekTo(0.5f); CHECK_EQ(s->Fraction(), 0.5f); };
    rt::Job& seekToHalf = rule.Launch(seekHalf(&state));
    rule.WaitForIdle();
    CHECK_EQ(v.v2, 500);
    rule.AdvanceTimeBy(5000);   // to the end of the seekTo() animation
    CHECK(seekToHalf.Done());
    CHECK(seekTo.Cancelled());
    rule.WaitForIdle();
    CHECK_EQ(v.v1, 1000);
    CHECK_EQ(v.v2, 500);
    CHECK_EQ(v.v3, 1500);
    auto seekEnd = [](St* s) -> rt::Task<> { co_await s->SeekTo(1); CHECK_EQ(s->Fraction(), 1.0f); };
    rule.Launch(seekEnd(&state));
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK_EQ(v.v1, 1000);
    CHECK_EQ(v.v2, 1000);
    CHECK_EQ(v.v3, 2000);
}

TEST(SeekableInterruptAnimationWithAnimateToThirdState) {
    St state(AnimStates::From);
    Three3 v;
    St* sp = &state;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] {
        rt::Composition::Current()->LaunchedEffect(rt::Keys(1), [sp] { return AnimateTask(sp, AnimStates::To); });
        ComposeThree(rule, state, v);
    });
    rule.AdvanceTimeByFrame();   // lock in the animation start time
    rule.WaitForIdle();
    CHECK_NEAR(state.Fraction(), 0.0f, 0.01f);
    CHECK_EQ(v.v1, 0);
    rule.AdvanceTimeBy(160);
    rule.WaitForIdle();
    CHECK_NEAR(state.Fraction(), 0.53f, 0.01f);
    CHECK_NEAR(float(v.v1), 533, 1.0f);
    CHECK_EQ(v.v2, 0);
    CHECK_NEAR(float(v.v3), 533, 1.0f);
    rt::Job& animateToOther = rule.Launch(AnimateTask(&state, AnimStates::Other));
    rule.AdvanceTimeBy(16);   // composition after animateTo()
    rule.WaitForIdle();
    CHECK_NEAR(float(v.v1), 586.7f, 1.0f);   // 176/300
    CHECK_EQ(v.v2, 0);
    CHECK_NEAR(float(v.v3), 586.7f, 1.0f);
    // The animation to Other locks in; the one to To keeps going.
    rule.AdvanceTimeBy(16);
    rule.WaitForIdle();
    CHECK_NEAR(float(v.v1), 640, 1.0f);   // 192/300
    CHECK_NEAR(float(v.v2), 53.3f, 1.0f);   // 16/300
    CHECK_NEAR(float(v.v3), 640 + (2000 - 640) * 0.053f, 1.0f);
    rule.AdvanceTimeBy(32);
    rule.WaitForIdle();
    CHECK_NEAR(float(v.v1), 746.7f, 1.0f);   // 224/300
    CHECK_NEAR(float(v.v2), 160, 1.0f);   // 48/300
    CHECK_NEAR(float(v.v3), 746.7f + (2000 - 746.7f) * 0.160f, 2.0f);
    rule.AdvanceTimeBy(5000);
    CHECK(animateToOther.Done() && !animateToOther.Cancelled());
    rule.WaitForIdle();
    CHECK_EQ(v.v1, 1000);
    CHECK_EQ(v.v2, 1000);
    CHECK_EQ(v.v3, 2000);
}

TEST(SeekableCancelAnimationWithAnimateToThirdState) {
    St state(AnimStates::From);
    Three3 v;
    rt::State<AnimStates> target(AnimStates::To);
    St* sp = &state;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] {
        const AnimStates to = target.Get();
        rt::Composition::Current()->LaunchedEffect(rt::Keys(int(to)), [sp, to] { return AnimateTask(sp, to); });
        ComposeThree(rule, state, v);
    });
    rule.AdvanceTimeByFrame();   // lock in the animation start time
    rule.WaitForIdle();
    CHECK_NEAR(state.Fraction(), 0.0f, 0.01f);
    CHECK_EQ(v.v1, 0);
    rule.AdvanceTimeBy(160);
    rule.WaitForIdle();
    CHECK_NEAR(state.Fraction(), 0.53f, 0.01f);
    CHECK_NEAR(float(v.v1), 533, 1.0f);
    CHECK_EQ(v.v2, 0);
    CHECK_NEAR(float(v.v3), 533, 1.0f);
    target.Set(AnimStates::Other);
    rule.AdvanceTimeBy(16);   // the LaunchedEffect runs
    rule.WaitForIdle();
    CHECK(state.TargetState() == AnimStates::Other);
    // The time advanced first, then the effect cancelled the animation.
    CHECK_EQ(v.v1, 586);
    CHECK_EQ(v.v2, 0);
    CHECK_EQ(v.v3, 586);
    rule.AdvanceTimeBy(16);   // compose the change
    rule.WaitForIdle();
    CHECK_EQ(v.v1, 640);   // the previous animation's start time continues it
    CHECK_EQ(v.v2, 0);
    CHECK_EQ(v.v3, 640);
    rule.AdvanceTimeBy(16);
    rule.WaitForIdle();
    CHECK_EQ(v.v1, 693);
    CHECK_EQ(v.v2, 53);
    CHECK_EQ(v.v3, 693 + (2000 - 693) * 16 / 300);
    rule.AdvanceTimeBy(5000);
    rule.WaitForIdle();
    CHECK_EQ(v.v1, 1000);
    CHECK_EQ(v.v2, 1000);
    CHECK_EQ(v.v3, 2000);
}

TEST(SeekableInterruptInterruption) {
    St state(AnimStates::From);
    Three3 v;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] { ComposeThree(rule, state, v); });
    rule.WaitForIdle();
    rule.Launch(SeekTask(&state, 0, AnimStates::To));
    rule.WaitForIdle();
    rule.Launch(SeekTask(&state, 0.5f));
    rule.WaitForIdle();
    rule.Launch(SeekTask(&state, 0, AnimStates::Other));
    rule.WaitForIdle();
    rule.AdvanceTimeByFrame();   // lock in the initial value animation start time
    rule.Launch(SeekTask(&state, 0.5f));
    rule.WaitForIdle();
    rule.Launch(SeekTask(&state, 0, AnimStates::From));
    rule.WaitForIdle();
    // Two initial value animations: From -> To (values 1 and 2) and To -> Other (value 3). Held
    // here, they move the values to 1000, 1000, 2000.
    rule.AdvanceTimeBy(5000);
    rule.WaitForIdle();
    CHECK_EQ(v.v1, 1000);
    CHECK_EQ(v.v2, 1000);
    CHECK_EQ(v.v3, 2000);
}

TEST(SeekableDelayedTransition) {
    St state(AnimStates::From);
    Transition<AnimStates>* transition = nullptr;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] {
        transition = &UpdateTransition(state);
        AnimatedVisibility<AnimStates>(*transition, [](const AnimStates& s) { return s != AnimStates::To; }, Modifier{},
                                       [] { Box(FillMax(Modifier{}, Axis::Both)); }, FadeIn(Linear()), FadeOut(Linear()));
    });
    rule.WaitForIdle();
    rt::Job& seekTo = rule.Launch(SeekTask(&state, 0.5f, AnimStates::To));
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(seekTo.Done());
    CHECK_EQ(transition->Core().PlayTimeNanos(), 150 * Ms);
}

TEST(SeekableSeekAfterAnimating) {
    St state(AnimStates::From);
    int value = -1;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] { DrawnInt(rule, UpdateTransition(state), FromTo, LinearSpec(), value); });
    rule.WaitForIdle();
    rt::Job& deferred = rule.Launch(AnimateTask(&state, AnimStates::To));
    rule.AdvanceTimeBy(10'000);   // complete the animation
    rule.WaitForIdle();
    CHECK(deferred.Done() && !deferred.Cancelled());
    CHECK_EQ(value, 1000);
    // Seeking after the animation completed changes nothing.
    rule.Launch(SeekTask(&state, 0.5f));
    rule.WaitForIdle();
    rule.AdvanceTimeByFrame();
    CHECK_EQ(value, 1000);
}

TEST(SeekableAnimateToWithSpec) {
    St state(AnimStates::From);
    int value = -1;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] { DrawnInt(rule, UpdateTransition(state), FromTo, LinearSpec(100), value); });
    rule.WaitForIdle();
    rule.Launch(SeekTask(&state, 0.5f, AnimStates::To));
    rule.WaitForIdle();
    rule.AdvanceTimeByFrame();
    rt::Job& deferred = rule.Launch(AnimateTask(&state, std::nullopt, Linear(1000)));
    rule.AdvanceTimeByFrame();   // lock in the start time
    rule.AdvanceTimeBy(64);
    rule.WaitForIdle();
    CHECK_EQ(value, 532);   // 500 + 500 * 64/1000
    rule.AdvanceTimeBy(192);
    rule.WaitForIdle();
    CHECK_EQ(value, 628);   // 500 + 500 * 256/1000
    rule.AdvanceTimeBy(256);
    rule.WaitForIdle();
    CHECK_EQ(value, 756);   // 500 + 500 * 512/1000
    rule.AdvanceTimeBy(512);
    rule.WaitForIdle();
    CHECK(deferred.Done() && !deferred.Cancelled());
    CHECK_EQ(value, 1000);
}

TEST(SeekableSeekToFollowedByAnimation) {
    St state(AnimStates::From);
    int value = -1;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] { DrawnInt(rule, UpdateTransition(state), FromTo, LinearSpec(1000), value); });
    rule.WaitForIdle();
    rule.Launch(SeekThenAnimate(&state, 1, AnimStates::To, AnimStates::From));
    rule.AdvanceTimeByFrame();   // the composition after seekTo
    rule.WaitForIdle();
    CHECK_EQ(value, 1000);
    rule.AdvanceTimeByFrame();   // lock in the animation clock
    rule.WaitForIdle();
    CHECK_EQ(value, 1000);
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK_EQ(value, 984);
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK_EQ(value, 968);
    rule.AdvanceTimeBy(1000);
    rule.WaitForIdle();
    CHECK_EQ(value, 0);
}

namespace {
    // conflictingSeekTo / conflictingSnapTo: the second mutation cancels the first.
    void Conflicting(bool snap, bool sameAsCurrent) {
        St state(AnimStates::From);
        int value = -1;
        Rule rule;
        rule.autoAdvance = false;
        rule.SetContent([&] { ThreeValues(rule, state, value); });
        rule.WaitForIdle();
        const AnimStates first = sameAsCurrent ? AnimStates::From : AnimStates::To;
        const AnimStates firstTo = sameAsCurrent ? AnimStates::To : AnimStates::From;
        rt::Job& defer1 = rule.Launch(snap ? SnapThenAnimate(&state, first, firstTo) : SeekThenAnimate(&state, 1, first, firstTo));
        rt::Job& defer2 = rule.Launch(snap ? SnapThenAnimate(&state, AnimStates::Other, AnimStates::From)
                                          : SeekThenAnimate(&state, 1, AnimStates::Other, AnimStates::From));
        rule.AdvanceTimeByFrame();   // the composition after seekTo
        rule.WaitForIdle();
        if (!sameAsCurrent) {
            CHECK(defer1.Cancelled());
            CHECK(!defer2.Cancelled());
        }
        CHECK_EQ(value, 2000);
        rule.AdvanceTimeByFrame();   // lock in the animation clock
        rule.WaitForIdle();
        CHECK_EQ(value, 2000);
        rule.AdvanceTimeByFrame();
        rule.WaitForIdle();
        CHECK_EQ(value, 1968);
        rule.AdvanceTimeBy(1000);
        rule.WaitForIdle();
        CHECK_EQ(value, 0);
        CHECK(defer2.Done() && !defer2.Cancelled());
    }
}

TEST(SeekableConflictingSeekTo) { Conflicting(false, false); }
TEST(SeekableConflictingSnapTo) { Conflicting(true, false); }
// The first seekTo()/snapTo() targets the current state: it only changes the fraction.
TEST(SeekableConflictingSeekTo2) { Conflicting(false, true); }
TEST(SeekableConflictingSnapTo2) { Conflicting(true, true); }

TEST(SeekableSnapToStopsAllAnimations) {
    St state(AnimStates::From);
    int value = -1;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] { ThreeValues(rule, state, value); });
    rule.WaitForIdle();
    rule.Launch(SeekTask(&state, 1, AnimStates::To));
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    rt::Job& animation = rule.Launch(AnimateTask(&state, AnimStates::Other));
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    rt::Job& snapTo = rule.Launch(SnapTask(&state, AnimStates::From));
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(animation.Cancelled());
    CHECK(snapTo.Done() && !snapTo.Cancelled());
    CHECK_EQ(value, 0);
}

namespace {
    // snapToSameTargetState / snapToSameCurrentState: from the middle of a seek to To.
    void SnapFromHalfway(AnimStates snap, int expected) {
        St state(AnimStates::From);
        int value = -1;
        Rule rule;
        rule.autoAdvance = false;
        rule.SetContent([&] { ThreeValues(rule, state, value); });
        rule.WaitForIdle();
        rt::Job& seekTo = rule.Launch(SeekTask(&state, 0.5f, AnimStates::To));
        rule.AdvanceTimeByFrame();
        rule.WaitForIdle();
        CHECK(seekTo.Done() && !seekTo.Cancelled());
        rt::Job& snapTo = rule.Launch(SnapTask(&state, snap));
        rule.AdvanceTimeByFrame();
        rule.WaitForIdle();
        CHECK(snapTo.Done() && !snapTo.Cancelled());
        CHECK_EQ(value, expected);
    }
}

TEST(SeekableSnapToSameTargetState) { SnapFromHalfway(AnimStates::To, 1000); }
TEST(SeekableSnapToSameCurrentState) { SnapFromHalfway(AnimStates::From, 0); }

TEST(SeekableSnapToExistingState) {
    St state(AnimStates::From);
    int value = -1;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] { ThreeValues(rule, state, value); });
    rule.WaitForIdle();
    rt::Job& snapTo = rule.Launch(SnapTask(&state, AnimStates::From));
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(snapTo.Done() && !snapTo.Cancelled());
    CHECK_EQ(value, 0);
    auto seekAndSnap = [](St* s) -> rt::Task<> {
        co_await s->SeekTo(0.5f, AnimStates::To);
        co_await s->SnapTo(AnimStates::From);
        co_await s->SnapTo(AnimStates::From);
    };
    rt::Job& both = rule.Launch(seekAndSnap(&state));
    rule.AdvanceTimeByFrame();   // seekTo
    rule.AdvanceTimeByFrame();   // snapTo
    rule.WaitForIdle();
    CHECK(both.Done() && !both.Cancelled());
    CHECK_EQ(value, 0);
}

namespace {
    // animateAndContinueAnimation and its variants: a seek to To at 0, animateTo() with the
    // default linear progress for `beforeMs`, then a second animateTo(spec) takes over.
    struct Continued {
        St state{ AnimStates::From };
        int value = -1;
        rt::Job* animateTo = nullptr;
        Rule rule;   // last: its composition goes first
        explicit Continued(int tweenMs, anim::SpecPtr firstSpec = nullptr) {
            rule.autoAdvance = false;
            rule.SetContent([&, tweenMs] { DrawnInt(rule, UpdateTransition(state), ZeroOneTwo, LinearSpec(tweenMs), value); });
            rule.WaitForIdle();
            rt::Job& seekTo = rule.Launch(SeekTask(&state, 0, AnimStates::To));
            rule.AdvanceTimeByFrame();   // wait for composition after seekTo
            rule.WaitForIdle();
            CHECK(seekTo.Done() && !seekTo.Cancelled());
            animateTo = &rule.Launch(AnimateTask(&state, std::nullopt, std::move(firstSpec)));
            rule.AdvanceTimeByFrame();   // lock the animation clock
        }
    };
}

TEST(SeekableAnimateAndContinueAnimation) {
    Continued c(1000);
    c.rule.AdvanceTimeBy(160);
    c.rule.WaitForIdle();
    CHECK_EQ(c.value, 160);
    rt::Job& animateTo2 = c.rule.Launch(AnimateTask(&c.state));
    c.rule.WaitForIdle();
    CHECK(c.animateTo->Cancelled());
    c.rule.AdvanceTimeByFrame();   // continue the animation
    c.rule.WaitForIdle();
    CHECK_EQ(c.value, 176);
    c.rule.AdvanceTimeBy(900);
    c.rule.WaitForIdle();
    CHECK(animateTo2.Done() && !animateTo2.Cancelled());
    CHECK_EQ(c.value, 1000);
}

TEST(SeekableContinueAnimationWithNewSpec) {
    Continued c(1000);
    c.rule.AdvanceTimeBy(160);
    c.rule.WaitForIdle();
    CHECK_EQ(c.value, 160);
    rt::Job& animateTo2 = c.rule.Launch(AnimateTask(&c.state, std::nullopt, Linear(200)));
    c.rule.WaitForIdle();
    CHECK(c.animateTo->Cancelled());
    c.rule.AdvanceTimeByFrame();   // continue the animation
    c.rule.WaitForIdle();
    CHECK_NEAR(float(c.value), 227.2f, 1.0f);   // 160 + 840 * 16/200
    c.rule.AdvanceTimeBy(200);
    c.rule.WaitForIdle();
    CHECK(animateTo2.Done() && !animateTo2.Cancelled());
    CHECK_EQ(c.value, 1000);
}

TEST(SeekableContinueAnimationUsesInitialVelocity) {
    Continued c(1600);
    c.rule.AdvanceTimeBy(800);   // half way
    c.rule.WaitForIdle();
    CHECK_EQ(c.value, 500);
    c.rule.Launch(AnimateTask(&c.state, std::nullopt, anim::Spring(anim::spring::DampingRatioNoBouncy, anim::spring::StiffnessVeryLow, 0.01f)));
    c.rule.WaitForIdle();
    CHECK(c.animateTo->Cancelled());
    c.rule.AdvanceTimeByFrame();   // continue the animation
    c.rule.WaitForIdle();
    // After one frame the velocity is about what it was: 500/800 px per ms * 16 = 10 px.
    CHECK_NEAR(float(c.value), 510, 2.0f);
}

TEST(SeekableContinueAnimationNewSpecUsesInitialVelocity) {
    const anim::SpecPtr spring = anim::Spring(2.0f);
    Continued c(1000, spring);
    const anim::Vec zero{ 0 }, one{ 1 };
    // How long it takes to get about half way.
    std::int64_t halfMs = 16;
    while (spring->ValueAt(halfMs * Ms, zero, one, zero, 1)[0] < 0.5f) halfMs += 16;
    c.rule.AdvanceTimeBy(halfMs);
    const float halfValue = spring->ValueAt(halfMs * Ms, zero, one, zero, 1)[0] * 1000;
    c.rule.WaitForIdle();
    CHECK_NEAR(float(c.value), halfValue, 1.0f);
    const float velocityAtHalf = spring->VelocityAt(halfMs * Ms, zero, one, zero, 1)[0];
    c.rule.Launch(AnimateTask(&c.state, std::nullopt, anim::Spring(anim::spring::DampingRatioHighBouncy, anim::spring::StiffnessVeryLow, 0.01f)));
    c.rule.WaitForIdle();
    CHECK(c.animateTo->Cancelled());
    c.rule.AdvanceTimeByFrame();   // continue the animation
    c.rule.WaitForIdle();
    // After one frame the velocity is about what it was.
    CHECK_NEAR(float(c.value), halfValue + velocityAtHalf * 16, 2.0f);
}

TEST(SeekableAnimationCompletionHasNoInitialValueAnimation) {
    St state(AnimStates::From);
    int value = -1;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] { DrawnInt(rule, UpdateTransition(state), ZeroOneTwo, LinearSpec(1600), value); });
    rule.WaitForIdle();
    rule.Launch(AnimateTask(&state, AnimStates::To));
    rule.AdvanceTimeBy(1700);
    rule.Launch(AnimateTask(&state, AnimStates::From));
    rule.AdvanceTimeByFrame();   // lock in the clock
    rule.WaitForIdle();
    CHECK_EQ(value, 1000);
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK_EQ(value, 990);
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK_EQ(value, 980);
}

TEST(SeekableAnimationDurationWorksOnInitialStateChange) {
    St state(AnimStates::From);
    int v1 = -1, v2 = -1;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] {
        auto& t = UpdateTransition(state);
        DrawnInt(rule, t, ZeroOneTwo, LinearSpec(1600), v1, rt::Key("v1"));
        DrawnInt(rule, t, FromTo, LinearSpec(1600), v2, rt::Key("v2"));
    });
    rule.WaitForIdle();
    rule.Launch(AnimateTask(&state, AnimStates::To, Linear(160)));
    rule.AdvanceTimeByFrame();   // lock in the clock
    rule.Launch(AnimateTask(&state, AnimStates::Other));
    rule.AdvanceTimeByFrame();   // one frame towards To; compose to Other
    rule.WaitForIdle();
    CHECK_EQ(v1, 100);
    CHECK_EQ(v2, 100);
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK_EQ(v1, 218);   // 200 + 1800 * 16/1600
    CHECK_EQ(v2, 200);   // the v2 animation continues
    rule.AdvanceTimeBy(128);
    rule.WaitForIdle();
    CHECK_EQ(v1, 1090);   // 1000 + 1000 * 144/1600
    CHECK_EQ(v2, 1000);
    rule.AdvanceTimeBy(1600);
    rule.WaitForIdle();
    CHECK_EQ(v1, 2000);
    CHECK_EQ(v2, 1000);
}

TEST(SeekableAnimationAlreadyAtTarget) {
    St state(AnimStates::From);
    int value = -1;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] { DrawnInt(rule, UpdateTransition(state), FromTo, LinearSpec(1600), value); });
    rule.WaitForIdle();
    rt::Job& seekTo = rule.Launch(SeekTask(&state, 1, AnimStates::To));
    rule.AdvanceTimeByFrame();   // wait for composition
    rule.WaitForIdle();
    CHECK(seekTo.Done() && !seekTo.Cancelled());
    CHECK_EQ(value, 1000);
    rt::Job& anim = rule.Launch(AnimateTask(&state, AnimStates::To));
    rule.AdvanceTimeByFrame();   // compose to current state = target state
    rule.WaitForIdle();
    CHECK(anim.Done() && !anim.Cancelled());
    CHECK(state.CurrentState() == AnimStates::To);
    CHECK(state.TargetState() == AnimStates::To);
}

TEST(SeekableSeekCurrentEqualsTarget) {
    St state(AnimStates::From);
    int value = -1;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] { DrawnInt(rule, UpdateTransition(state), FromTo, LinearSpec(1600), value); });
    rule.WaitForIdle();
    rt::Job& seekTo = rule.Launch(SeekTask(&state, 0.5f));
    rule.WaitForIdle();
    CHECK(seekTo.Done() && !seekTo.Cancelled());
    CHECK_EQ(value, 0);
}

TEST(SeekableAnimateToAtEndContinuesInitialValueAnimations) {   // animateToAtEndCurrentInitialValueAnimations
    St state(AnimStates::From);
    int v1 = -1, v2 = -1;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] {
        auto& t = UpdateTransition(state);
        DrawnInt(rule, t, Three, LinearSpec(1600), v1, rt::Key("v1"));
        DrawnInt(rule, t, FromTo, LinearSpec(1600), v2, rt::Key("v2"));
    });
    rule.WaitForIdle();
    rt::Job& seekTo = rule.Launch(SeekTask(&state, 0, AnimStates::To));
    rule.AdvanceTimeByFrame();   // compose to To
    CHECK(seekTo.Done() && !seekTo.Cancelled());
    rt::Job& seekOther = rule.Launch(SeekTask(&state, 1, AnimStates::Other));
    rule.AdvanceTimeByFrame();   // compose to Other
    CHECK(!seekOther.Done());   // animating v2
    // Already at the end (1), but it continues v2's animation.
    rt::Job& animateOther = rule.Launch(AnimateTask(&state, AnimStates::Other));
    rule.d.RunPending();   // animateOther cancels seekOther
    CHECK(seekOther.Cancelled());
    CHECK(animateOther.Active());
    rule.AdvanceTimeByFrame();   // advance the animation
    rule.WaitForIdle();
    CHECK(animateOther.Active());
    CHECK_EQ(v1, 2000);
    CHECK_EQ(v2, 1000 * 16 / 1600);
}

namespace {
    // changingDuration / changingAnimationWithAnimateToThirdState: a second value joins once the
    // first passes 500 (a 3200 ms tween; the first is 1600 ms).
    struct Joining {
        St state{ AnimStates::From };
        int v1 = -1;
        float v2 = -1;
        Rule rule;   // last: its composition goes first
        explicit Joining(bool third) {
            rule.autoAdvance = false;
            rule.SetContent([this, third] {
                auto& c = *rt::Composition::Current();
                auto& t = UpdateTransition(state);
                const AnimatedValue<int> val1 = AnimateValueState<int, AnimStates>(t, converters::Int(), [third](const AnimStates& s) { return third ? Three(s) : FromTo(s); },
                                                                                   LinearSpec(1600), rt::Key("v1"));
                std::optional<AnimatedFloat> val2;
                if (val1.Value() < 500) {
                    c.Section([] {}, rt::Key("rest"));
                } else {
                    c.Section([&] {
                        val2 = AnimateFloatState<AnimStates>(t, [third](const AnimStates& s) { return float(third ? Three(s) : FromTo(s)); }, LinearSpec(3200), rt::Key("v2"));
                    }, rt::Key("animated"));
                }
                rule.drawn[&v1] = [this, val1, val2] { v1 = val1.Value(); v2 = val2 ? val2->Value() : 0.0f; };
            });
            rule.WaitForIdle();
        }
    };
}

TEST(SeekableChangingDuration) {
    Joining j(false);
    Rule& rule = j.rule;
    rt::Job& anim = rule.Launch(AnimateTask(&j.state, AnimStates::To));
    rule.AdvanceTimeByFrame();   // wait for composition
    rule.AdvanceTimeBy(800);   // half way through
    rule.WaitForIdle();
    CHECK_EQ(j.v1, 500);
    CHECK_EQ(int(std::lround(j.v2)), 0);
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK_EQ(j.v1, 510);
    CHECK_EQ(int(std::lround(j.v2)), 5);
    rule.AdvanceTimeBy(784);
    rule.WaitForIdle();
    CHECK_EQ(j.v1, 1000);
    CHECK_EQ(int(std::lround(j.v2)), 250);
    CHECK(!anim.Done());
    rule.AdvanceTimeBy(2400);
    rule.WaitForIdle();
    CHECK_EQ(j.v1, 1000);
    CHECK_EQ(int(std::lround(j.v2)), 1000);
    rule.AdvanceTimeByFrame();   // wait for composition
    CHECK(anim.Done() && !anim.Cancelled());
}

TEST(SeekableChangingAnimationWithAnimateToThirdState) {
    Joining j(true);
    Rule& rule = j.rule;
    rt::Job& animateTo = rule.Launch(AnimateTask(&j.state, AnimStates::To));
    rule.AdvanceTimeByFrame();   // wait for composition
    rule.AdvanceTimeBy(800);   // half way through
    rule.WaitForIdle();
    CHECK_EQ(j.v1, 1000 * 800 / 1600);
    CHECK_EQ(int(std::lround(j.v2)), 0);
    rule.AdvanceTimeByFrame();   // one frame past the recomposition: the second value runs
    rule.WaitForIdle();
    CHECK_EQ(j.v1, 1000 * 816 / 1600);
    CHECK_EQ(int(std::lround(j.v2)), 1000 * 16 / 3200);
    // Now to the third state.
    rt::Job& animateOther = rule.Launch(AnimateTask(&j.state, AnimStates::Other));
    rule.d.RunPending();   // animateOther cancels animateTo
    CHECK(animateTo.Cancelled());
    rule.AdvanceTimeByFrame();   // wait for composition
    rule.WaitForIdle();
    // Not yet towards Other; the advance towards To continues.
    CHECK_EQ(j.v1, 1000 * 832 / 1600);
    CHECK_EQ(int(std::lround(j.v2)), 1000 * 32 / 3200);
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    {   // continues towards Other
        const int a1 = 1000 * 848 / 1600, a2 = 1000 * 48 / 3200;
        CHECK_EQ(j.v1, a1 + (2000 - a1) * 16 / 1600);
        CHECK_NEAR(j.v2, a2 + (2000.0f - a2) * 16 / 3200, 0.01f);
    }
    rule.AdvanceTimeBy(752);
    rule.WaitForIdle();
    {
        const int a1 = 1000, a2 = 1000 * 800 / 3200;
        CHECK_EQ(j.v1, a1 + (2000 - a1) * 768 / 1600);
        CHECK_NEAR(j.v2, a2 + (2000.0f - a2) * 768 / 3200, 0.01f);
        CHECK(!animateOther.Done());
    }
    rule.AdvanceTimeBy(832);
    rule.WaitForIdle();
    {
        const int a2 = 1000 * 1632 / 3200;
        CHECK_EQ(j.v1, 2000);
        CHECK_NEAR(j.v2, a2 + (2000.0f - a2) * 1600 / 3200, 0.01f);
        CHECK(!animateOther.Done());
    }
    rule.AdvanceTimeBy(1600);
    rule.WaitForIdle();
    CHECK_EQ(j.v1, 2000);
    CHECK_EQ(j.v2, 2000.0f);
    CHECK(!animateOther.Done());
    rule.AdvanceTimeByFrame();   // the composition after the current value changes
    rule.WaitForIdle();
    CHECK(animateOther.Done() && !animateOther.Cancelled());
}

TEST(SeekableAnimateAfterSeekToZero) {
    // Upstream also compares the AnimatedVisibility's pixels (fully shown, red); here its
    // enter/exit transition is checked to show it fully.
    St state(AnimStates::From);
    int value = -1;
    Transition<EnterExitState>* visibility = nullptr;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] {
        auto& t = UpdateTransition(state);
        DrawnInt(rule, t, FromTo, LinearSpec(1600), value);
        AnimatedVisibility<AnimStates>(t, [](const AnimStates& s) { return s == AnimStates::To; }, Modifier{}, [&] {
            visibility = rt::Composition::Current()->Read(LocalAnimatedVisibilityScope)->transition;
            Box(FillMax(Modifier{}, Axis::Both));
        });
    });
    rule.WaitForIdle();
    auto animateAndSeek = [](St* s) -> rt::Task<> {
        co_await s->AnimateTo(AnimStates::To);
        co_await s->SeekTo(0.5f, AnimStates::From);
        co_await s->SeekTo(0, AnimStates::From);
    };
    rt::Job& first = rule.Launch(animateAndSeek(&state));
    rule.AdvanceTimeBy(5000);
    rule.WaitForIdle();
    CHECK(first.Done() && !first.Cancelled());
    CHECK_EQ(value, 1000);
    // Fully shown: visible, and there or seeked to the start of its way out.
    const auto shown = [&] {
        return visibility && visibility->CurrentState() == EnterExitState::Visible &&
               (visibility->TargetState() == EnterExitState::Visible || visibility->Core().PlayTimeNanos() == 0);
    };
    CHECK(shown());
    rt::Job& second = rule.Launch(AnimateTask(&state, AnimStates::To));
    rule.WaitForIdle();
    // This waits for the initial value animation: the initial state changed when seeking turned
    // into animating.
    rule.AdvanceTimeBy(5000);
    rule.WaitForIdle();
    CHECK(second.Done() && !second.Cancelled());
    CHECK_EQ(value, 1000);
    CHECK(shown());
}

TEST(SeekableIsRunningDuringAnimateTo) {
    St state(AnimStates::From);
    Transition<AnimStates>* transition = nullptr;
    int value = -1;
    St* sp = &state;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] {
        rt::Composition::Current()->LaunchedEffect(rt::Keys(1), [sp] { return AnimateTask(sp, AnimStates::To); });
        transition = &UpdateTransition(state);
        value = AnimateInt<AnimStates>(*transition, FromTo, LinearSpec());
    });
    rule.WaitForIdle();
    CHECK_EQ(value, 0);
    CHECK(!transition->IsRunning());
    rule.AdvanceTimeByFrame();   // wait for composition after animateTo()
    rule.AdvanceTimeByFrame();   // one frame to set the start time
    rule.WaitForIdle();
    CHECK(value > 0);
    CHECK(transition->IsRunning());
    rule.AdvanceTimeBy(5000);
    rule.WaitForIdle();
    CHECK_EQ(value, 1000);
    CHECK(!transition->IsRunning());
}

TEST(SeekableIsRunningFalseAfterSnapTo) {
    St state(AnimStates::From);
    Transition<AnimStates>* transition = nullptr;
    int value = -1;
    St* sp = &state;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] {
        rt::Composition::Current()->LaunchedEffect(rt::Keys(1), [sp] {
            return [](St* s) -> rt::Task<> {
                co_await rt::NextFrame{};   // awaitFrame()
                co_await s->SnapTo(AnimStates::To);
            }(sp);
        });
        transition = &UpdateTransition(state);
        value = AnimateInt<AnimStates>(*transition, FromTo, LinearSpec());
    });
    rule.WaitForIdle();
    CHECK_EQ(value, 0);
    CHECK(!transition->IsRunning());
    rule.AdvanceTimeByFrame();   // wait for composition after animateTo()
    rule.AdvanceTimeByFrame();   // one frame to snap
    rule.AdvanceTimeByFrame();   // one frame for the effect's awaitFrame()
    rule.WaitForIdle();
    CHECK_EQ(value, 1000);
    CHECK(!transition->IsRunning());
}

TEST(SeekableIsRunningFalseAfterChildAnimatedVisibilityTransition) {
    St state(AnimStates::From);
    Transition<AnimStates>* transition = nullptr;
    Transition<EnterExitState>* visibility = nullptr;
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] {
        transition = &UpdateTransition(state);
        AnimatedVisibility<AnimStates>(*transition, [](const AnimStates& s) { return s == AnimStates::To; }, Modifier{}, [&] {
            visibility = rt::Composition::Current()->Read(LocalAnimatedVisibilityScope)->transition;
            Box(SizeMod(Modifier{}, ui::Dp(100), ui::Dp(100)));
        });
    });
    rule.WaitForIdle();
    CHECK(!transition->IsRunning());
    CHECK(visibility == nullptr);
    rule.Launch(AnimateTask(&state, AnimStates::To));
    rule.AdvanceTimeBy(50);
    rule.WaitForIdle();
    CHECK(transition->IsRunning());
    CHECK(visibility && visibility->IsRunning());
    rule.AdvanceTimeBy(5000);
    rule.WaitForIdle();
    CHECK(!transition->IsRunning());
    CHECK(visibility && !visibility->IsRunning());
}

TEST(SeekableIsRunningFalseAfterRemovingAnimationWhileAnimatingToPreviousState) {
    St state(AnimStates::From);
    Transition<AnimStates>* transition = nullptr;
    std::optional<AnimatedFloat> floatAnim, conditionalAnim;
    rt::State<bool> addConditional(true);
    Rule rule;
    rule.SetContent([&] {
        auto& c = *rt::Composition::Current();
        transition = &UpdateTransition(state);
        const auto zeroOrThousand = [](const AnimStates& s) { return s == AnimStates::From ? 0.0f : 1000.0f; };
        floatAnim = AnimateFloatState<AnimStates>(*transition, zeroOrThousand, [](const Seg&) { return anim::Tween(500); }, rt::Key("float"));
        if (addConditional.Get()) {
            // Longer than floatAnim, to see whether it keeps the transition running.
            c.Section([&] { conditionalAnim = AnimateFloatState<AnimStates>(*transition, zeroOrThousand, [](const Seg&) { return anim::Tween(10'000'000); }, rt::Key("cond")); },
                      rt::Key("with"));
        } else {
            c.Section([&] { conditionalAnim.reset(); }, rt::Key("without"));
        }
    });
    rule.WaitForIdle();
    CHECK_EQ(floatAnim->Value(), 0.0f);
    CHECK_EQ(conditionalAnim->Value(), 0.0f);
    rule.autoAdvance = false;
    rule.Launch(AnimateTask(&state, AnimStates::To));
    rule.AdvanceTimeByFrame();
    rule.AdvanceTimeBy(750);   // floatAnim finishes, conditionalAnim does not
    CHECK_EQ(floatAnim->Value(), 1000.0f);
    CHECK(conditionalAnim->Value() < 1000);
    CHECK(transition->IsRunning());
    rule.Launch(AnimateTask(&state, AnimStates::From));   // back
    rule.AdvanceTimeByFrame();
    rule.AdvanceTimeBy(500);
    CHECK_EQ(floatAnim->Value(), 0.0f);
    CHECK(conditionalAnim->Value() > 0);
    CHECK(transition->IsRunning());
    addConditional.Set(false);   // remove conditionalAnim
    rule.AdvanceTimeByFrame();
    rule.AdvanceTimeByFrame();
    CHECK(!conditionalAnim.has_value());
    CHECK(!transition->IsRunning());
}

TEST(SeekableCleanupAfterDispose) {
    // Upstream checks the state stops observing the transition's duration once its transition
    // leaves; here it lets go of the transition, so another one may take it.
    SeekableTransitionState<bool> state(true);
    rt::State<bool> disposed(false);
    rt::State<int> generation(0);
    Rule rule;
    rule.SetContent([&] {
        if (!disposed.Get()) rt::Composition::Current()->Section([&] { UpdateTransition(state, rt::Key(std::int64_t(generation.Get()))); }, rt::Key("live"));
    });
    rule.WaitForIdle();
    disposed.Set(true);
    rule.WaitForIdle();
    generation.Set(1);
    disposed.Set(false);
    bool threw = false;
    try { rule.WaitForIdle(); } catch (const std::logic_error&) { threw = true; }
    CHECK(!threw);
}

namespace {
    struct ScreenState {
        int label;
        rt::State<bool> removing;
        explicit ScreenState(int l, bool r = false) : label(l), removing(r) {}
    };
    using Screens = std::vector<ScreenState*>;
}

TEST(SeekableQuickAddAndRemove) {
    // Upstream asserts the screens' Text nodes are (not) displayed; here which AnimatedVisibility
    // contents are composed.
    int labelIndex = 1;
    std::vector<std::unique_ptr<ScreenState>> owned;
    owned.push_back(std::make_unique<ScreenState>(1));
    rt::StateList<ScreenState*> screens;
    screens.Add(owned.back().get());
    SeekableTransitionState<Screens> seekable(screens.Get());
    std::set<int> shown;
    auto* sp = &seekable;
    auto* list = &screens;
    Rule rule;
    rule.SetContent([&] {
        auto& c = *rt::Composition::Current();
        auto& screenTransition = UpdateTransition(seekable);
        c.LaunchedEffect(rt::Keys(0), [sp, list] {
            return [](SeekableTransitionState<Screens>* s, rt::StateList<ScreenState*>* l) -> rt::Task<> {
                // snapshotFlow { the screens not being removed }.collectLatest { ... }
                auto current = std::make_shared<rt::Job>();
                rt::SnapshotFlow<Screens> flow([l] {
                    Screens visible;
                    for (ScreenState* screen : l->Get()) if (!screen->removing.Get()) visible.push_back(screen);
                    return visible;
                });
                co_await flow.Collect([s, l, current](const Screens& captured) {
                    current->Cancel();
                    *current = rt::Launch(rt::Dispatcher::Main(), [](SeekableTransitionState<Screens>* st, rt::StateList<ScreenState*>* ls, Screens target) -> rt::Task<> {
                        co_await st->AnimateTo(target);
                        // Done animating.
                        for (std::size_t i = ls->Get().size(); i-- > 0;)
                            if (ls->Get()[i]->removing.Peek()) ls->RemoveAt(i);
                    }(s, l, captured));
                });
            }(sp, list);
        });
        for (ScreenState* screen : screens.Get()) {
            c.Section([&, screen] {
                auto& visible = CreateChildTransition<bool, Screens>(screenTransition, [screen](const Screens& v) {
                    return !v.empty() && v.back() == screen && !screen->removing.Get();
                });
                AnimatedVisibility<bool>(visible, [](const bool& v) { return v; }, Modifier{}, [&shown, screen] {
                    const int label = screen->label;
                    rt::Composition::Current()->DisposableEffect({}, [&shown, label] {
                        shown.insert(label);
                        return kiln::Function<void()>([&shown, label] { shown.erase(label); });
                    });
                });
            }, rt::Key(std::int64_t(screen->label)));
        }
    });
    auto removeState = [&] {
        for (std::size_t i = screens.Get().size(); i-- > 0;)
            if (!screens.Get()[i]->removing.Peek()) { screens.Get()[i]->removing.Set(true); break; }
    };
    auto addState = [&] {
        owned.push_back(std::make_unique<ScreenState>(++labelIndex));
        screens.Add(owned.back().get());
    };
    rule.WaitForIdle();
    rule.autoAdvance = false;
    addState();
    rule.AdvanceTimeBy(50);
    removeState();
    rule.AdvanceTimeBy(50);
    addState();
    rule.AdvanceTimeBy(50);
    removeState();
    rule.autoAdvance = true;
    rule.WaitForIdle();
    CHECK(shown.count(1) == 1);
    CHECK(shown.count(2) == 0);
    CHECK(shown.count(3) == 0);
}

TEST(SeekableExitingContentKillsTransition) {
    St state(AnimStates::From);
    Transition<AnimStates>* transition = nullptr;
    std::shared_ptr<rt::CoroutineScope> scope;
    Rule rule;
    rule.SetContent([&] {
        transition = &UpdateTransition(state);
        AnimatedVisibility<AnimStates>(*transition, [](const AnimStates& s) { return s == AnimStates::From; }, Modifier{}, [&] {
            scope = rt::RememberCoroutineScope();
            Box(FillMax(Modifier{}, Axis::Both));
        });
    });
    rule.WaitForIdle();
    scope->Launch(AnimateTask(&state, AnimStates::To));
    rule.WaitForIdle();
    CHECK_EQ(transition->Core().PlayTimeNanos(), std::int64_t(0));
}

namespace {
    // A 100 ms spec whose values are all NaN.
    class NaNSpec final : public anim::AnimationSpec {
    public:
        std::int64_t DurationNanos(const anim::Vec&, const anim::Vec&, const anim::Vec&, int) const override { return 100 * Ms; }
        anim::Vec ValueAt(std::int64_t, const anim::Vec&, const anim::Vec&, const anim::Vec&, int) const override { return { std::nanf("") }; }
        anim::Vec VelocityAt(std::int64_t, const anim::Vec&, const anim::Vec&, const anim::Vec& v0, int) const override { return v0; }
    };
    // A transition whose only value has a 0 ms tween.
    void ZeroDuration(Rule& rule, St& state) {
        rule.SetContent([&] { AnimateFloat<AnimStates>(UpdateTransition(state), [](const AnimStates& s) { return s == AnimStates::From ? 0.0f : 1.0f; },
                                                       [](const Seg&) { return anim::Tween(0); }); });
    }
}

TEST(SeekableAnimateToWithZeroDurationOrNaNDoesNotCrash) {
    St state(AnimStates::From);
    Rule rule;
    ZeroDuration(rule, state);
    rule.autoAdvance = false;
    rule.WaitForIdle();
    rule.Launch(AnimateTask(&state, AnimStates::To, std::make_shared<NaNSpec>()));
    rule.AdvanceTimeByFrame();
    rule.AdvanceTimeByFrame();
    rule.autoAdvance = true;
    rule.WaitForIdle();
    CHECK(state.CurrentState() == AnimStates::To);
    CHECK_EQ(state.Fraction(), 0.0f);
}

namespace {
    // animateToWith{ZeroTotalDurationLinearLerp,UnspecifiedLastFrameTime}DoesNotCrash: upstream
    // gives the animateTo coroutine its own frame clock; here the frames themselves carry the
    // times (kiln has one frame clock).
    void OddFrameTimes(std::int64_t first, std::int64_t second) {
        St state(AnimStates::From);
        Rule rule;
        ZeroDuration(rule, state);
        rule.autoAdvance = false;
        rule.Launch(SeekTask(&state, 0.5f, AnimStates::To));
        rule.AdvanceTimeByFrame();
        rule.Launch(AnimateTask(&state, AnimStates::To));
        for (std::int64_t time : { first, second }) {
            rule.d.RunFrame(time);
            rule.composition.Recompose();
            rule.Draw();
            rule.d.RunPending();
        }
        rule.autoAdvance = true;
        rule.WaitForIdle();
        CHECK(state.CurrentState() == AnimStates::To);
        CHECK_EQ(state.Fraction(), 0.0f);
    }
}

// A frame time going back: with a 0 total duration the linear progress would be -inf * 0.
TEST(SeekableAnimateToWithZeroTotalDurationLinearLerpDoesNotCrash) { OddFrameTimes(100 * Ms, 50 * Ms); }
// The first frame at UnspecifiedTime: the next delta would overflow.
TEST(SeekableAnimateToWithUnspecifiedLastFrameTimeDoesNotCrash) { OddFrameTimes(std::numeric_limits<std::int64_t>::min(), 100 * Ms); }

// TransitionTest.childTransitionStartsUninterrupted_usingSeekableTransition
TEST(SeekableChildTransitionStartsUninterrupted) {
    SeekableTransitionState<int> state(0);
    ui::Color color{};
    int current = -1;
    Rule rule;
    rule.SetContent([&] {
        auto& t = UpdateTransition(state);
        auto& child = CreateChildTransition<bool, int>(t, [](const int& s) { return s > 1; });
        // keyframes { Color.Yellow atFraction 0f }: the default 300 ms, from yellow (easy to
        // tell from the interruption spec).
        color = AnimateColor<bool>(child, [](bool s) { return s ? ui::Color::Red() : ui::Color::Blue(); }, [](const Transition<bool>::Segment&) {
            const auto lab = ui::ToOklab(ui::Color::Yellow());
            return anim::Keyframes(300, { { 0, anim::Vec{ lab[0], lab[1], lab[2], lab[3] } } });
        });
        current = state.CurrentState();
    });
    CHECK(color == ui::Color::Blue());
    CHECK_EQ(current, 0);
    rule.autoAdvance = false;
    // A state change the child does not see starts no animation.
    auto* sp = &state;
    rule.Launch([](SeekableTransitionState<int>* s) -> rt::Task<> { co_await s->AnimateTo(1); }(sp));
    rule.AdvanceTimeByFrame();
    rule.AdvanceTimeByFrame();
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(color == ui::Color::Blue());
    CHECK_EQ(current, 1);
    // The first change the child sees (to true) animates from the keyframe, not interrupted.
    rule.Launch([](SeekableTransitionState<int>* s) -> rt::Task<> {
        co_await s->SeekTo(0, 2);
        co_await s->AnimateTo(2);
    }(sp));
    rule.AdvanceTimeByFrame();
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(color == ui::Color::Yellow());
    CHECK_EQ(current, 1);
    rule.autoAdvance = true;
    rule.WaitForIdle();
    CHECK(color == ui::Color::Red());
    CHECK_EQ(current, 2);
}

namespace {
    // DurationScaleTransitionTest's seekable cases: a 4x duration scale, a child transition (with
    // its own 160 ms value) composed part way.
    struct ScaledWithChild {
        struct Scale { float saved = anim::DurationScale(); Scale() { anim::SetDurationScale(4); } ~Scale() { anim::SetDurationScale(saved); } } scale;
        SeekableTransitionState<int> state{ 0 };
        float value1 = -1, value2 = -1;
        rt::State<bool> withChild{ false };
        Rule rule;   // last: its composition goes first
        ScaledWithChild() {
            rule.autoAdvance = false;
            const auto linear160 = [](const auto&) { return anim::Tween(160, 0, anim::Linear()); };
            rule.SetContent([this, linear160] {
                auto& t = UpdateTransition(state);
                value1 = AnimateFloat<int>(t, [](const int& s) { return s == 0 ? 0.0f : 1000.0f; }, linear160, rt::Key("v1"));
                if (withChild.Get()) {
                    rt::Composition::Current()->Section([&] {
                        auto& child = CreateChildTransition<int, int>(t, [](const int& s) { return s; });
                        value2 = AnimateFloat<int>(child, [](const int& s) { return s == 0 ? 0.0f : 1000.0f; }, linear160);
                    }, rt::Key("child"));
                }
            });
            rule.AdvanceTimeByFrame();   // let everything settle
        }
        rt::Task<> Seek(float f, std::optional<int> target = std::nullopt) { co_await state.SeekTo(f, target); }
    };
}

TEST(SeekableChildTransitionWithDurationScaleAnimating) {   // childTransitionWithDurationScaleSeekableTransition
    ScaledWithChild s;
    Rule& rule = s.rule;
    rt::Job& seekTo = rule.Launch(s.Seek(0, 1));
    rule.AdvanceTimeByFrame();   // recompose
    CHECK(seekTo.Done() && !seekTo.Cancelled());
    CHECK_EQ(s.value1, 0.0f);
    CHECK_EQ(s.value2, -1.0f);   // not set until withChild
    rule.Launch(AnimateTask2(&s.state));
    rule.AdvanceTimeByFrame();   // lock in the animation clock
    rule.AdvanceTimeBy(320);   // half way through the transition
    CHECK_NEAR(s.value1, 500.0f, 0.1f);
    CHECK_EQ(s.value2, -1.0f);
    s.withChild.Set(true);
    rule.AdvanceTimeByFrame();   // recomposed after withChild changed
    CHECK_EQ(s.value2, 0.0f);
    // From here the transition goes on with value2 taking 640 ms more.
    rule.AdvanceTimeBy(320);
    CHECK_EQ(s.value1, 1000.0f);
    CHECK_NEAR(s.value2, 500.0f, 0.1f);
    rule.AdvanceTimeBy(320);
    CHECK_EQ(s.value2, 1000.0f);
}

TEST(SeekableChildTransitionWithDurationScaleSeeking) {   // childTransitionWithDurationScaleSeekTransition
    ScaledWithChild s;
    Rule& rule = s.rule;
    rt::Job& seekTo = rule.Launch(s.Seek(0.5f, 1));
    rule.AdvanceTimeByFrame();   // recompose
    CHECK(seekTo.Done() && !seekTo.Cancelled());
    CHECK_EQ(s.value1, 500.0f);
    CHECK_EQ(s.value2, -1.0f);   // not set until withChild
    s.withChild.Set(true);
    rule.AdvanceTimeByFrame();   // recomposed after withChild changed
    rule.AdvanceTimeByFrame();   // the seek follows the total duration change
    // 50% of the way to 240 ms (the child is delayed by the 80 ms play time it joined at).
    CHECK_NEAR(s.value1, 750.0f, 0.1f);
    CHECK_NEAR(s.value2, 250.0f, 0.1f);
    rule.Launch(s.Seek(0.75f));   // 180 ms
    rule.AdvanceTimeByFrame();
    CHECK_EQ(s.value1, 1000.0f);
    CHECK_NEAR(s.value2, 625.0f, 0.1f);
    rule.Launch(s.Seek(1));
    rule.AdvanceTimeByFrame();
    CHECK_EQ(s.value1, 1000.0f);
    CHECK_EQ(s.value2, 1000.0f);
}

namespace {
    using U = std::uint64_t;
    using USeg = Transition<U>::Segment;
    int ZeroElse(U s, int other) { return s == 0 ? 0 : other; }
    const auto Fade300 = [](AnimatedContentTransitionScope&) { return TogetherWith(FadeIn(Linear(300)), FadeOut(Linear(300))); };
    rt::Task<> AnimateU(SeekableTransitionState<U>* s, U target) { co_await s->AnimateTo(target); }
    Modifier Fill() { return SizeMod(Modifier{}, ui::Dp(400), ui::Dp(600)); }
}

// animateToDoesNotSkipFramesDuringTargetLayout (b/553804644): 400 ms spent in the target's first
// measure is not taken as animation progress.
TEST(SeekableAnimateToDoesNotSkipFramesDuringTargetLayout) {
    SeekableTransitionState<U> state(0);
    int value = -1;
    bool targetMeasured = false;
    Rule rule;
    rule.layout = true;
    Rule* r = &rule;
    rule.SetContent([&] {
        auto& t = UpdateTransition(state);
        value = AnimateInt<U>(t, [](U s) { return ZeroElse(s, 1000); }, [](const USeg&) { return Linear(300); });
        AnimatedContent(t, Fill(), [&, r](rt::Key k) {
            if (k.value == 1) {
                bool& firstMeasure = rt::Composition::Current()->Remember<bool>([] { return true; });
                Box(LayoutMod(Fill(), [&firstMeasure, &targetMeasured, r](MeasureScope& s, Measurable& m, const Constraints& c) {
                    if (firstMeasure) {
                        r->wallOffset += 400 * Ms;   // a 400 ms block, longer than the transition
                        firstMeasure = false;
                        targetMeasured = true;
                    }
                    Placeable* p = &m.Measure(c);
                    return s.Layout(p->Width(), p->Height(), [p](PlacementScope& place) { place.Place(*p, 0, 0); });
                }));
            } else {
                Box(Fill());
            }
        }, Fade300);
    });
    rule.autoAdvance = false;
    rt::Job& animation = rule.Launch(AnimateU(&state, 1));
    rule.AdvanceTimeByFrame();   // composes and measures the target, losing 400 ms
    rule.WaitForIdle();
    CHECK(targetMeasured);
    CHECK_NEAR(state.Fraction(), 0.0f, 0.01f);
    CHECK_EQ(value, 0);
    CHECK(!animation.Done());
    rule.AdvanceTimeByFrame();   // one 60 Hz step, not the 400 ms
    rule.WaitForIdle();
    CHECK_NEAR(state.Fraction(), 16.666667f / 300.0f, 0.01f);
    CHECK_NEAR(float(value), 56.0f, 1.0f);
    CHECK(!animation.Done());
    rule.autoAdvance = true;
    rule.WaitForIdle();
    CHECK(animation.Done());
    CHECK_EQ(value, 1000);
}

// animateToDoesNotSkipFramesDuringSubcomposeTargetLayout: the same with the target's animation
// subcomposed in its first measure.
TEST(SeekableAnimateToDoesNotSkipFramesDuringSubcomposeTargetLayout) {
    SeekableTransitionState<U> state(0);
    int value = -1;
    bool subcomposed = false;
    Rule rule;
    rule.layout = true;
    Rule* r = &rule;
    rule.SetContent([&] {
        auto& t = UpdateTransition(state);
        Transition<U>* tp = &t;
        AnimatedContent(t, Fill(), [&, r, tp](rt::Key k) {
            if (k.value == 1) {
                bool& firstSubcompose = rt::Composition::Current()->Remember<bool>([] { return true; });
                SubcomposeLayout(Fill(), [&, r, tp](SubcomposeMeasureScope& s, const Constraints& c) {
                    std::vector<Placeable*> ps;
                    for (Measurable* m : s.Subcompose(rt::Key(std::int64_t(0)), [&value, tp] {
                             value = AnimateInt<U>(*tp, [](U st) { return ZeroElse(st, 1000); }, [](const USeg&) { return Linear(300); });
                             Box(Fill());
                         }))
                        ps.push_back(&m->Measure(c));
                    if (firstSubcompose) {
                        r->wallOffset += 400 * Ms;
                        firstSubcompose = false;
                        subcomposed = true;
                    }
                    return s.Layout(c.maxWidth, c.maxHeight, [ps](PlacementScope& place) { for (Placeable* p : ps) place.Place(*p, 0, 0); });
                });
            } else {
                Box(Fill());
            }
        }, Fade300);
    });
    rule.autoAdvance = false;
    rt::Job& animation = rule.Launch(AnimateU(&state, 1));
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(subcomposed);
    CHECK_NEAR(state.Fraction(), 0.0f, 0.01f);
    CHECK(!animation.Done());
    rule.AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK_NEAR(state.Fraction(), 16.666667f / 300.0f, 0.01f);
    CHECK_NEAR(float(value), 56.0f, 1.0f);
    CHECK(!animation.Done());
    rule.autoAdvance = true;
    rule.WaitForIdle();
    CHECK(animation.Done());
    CHECK_EQ(value, 1000);
}

// ongoingAnimationDoesNotHitchOnRecomposition: a recomposition of the same target doesn't cap or
// skip frames, and an animation already running keeps its full delta into the next target.
TEST(SeekableOngoingAnimationDoesNotHitchOnRecomposition) {
    St state(AnimStates::From);
    int value = -1;
    rt::State<bool> addExtra(false);
    Rule rule;
    rule.autoAdvance = false;
    rule.SetContent([&] {
        auto& t = UpdateTransition(state);
        value = AnimateInt<AnimStates>(t, Three, LinearSpec());
        if (addExtra.Get()) (void)AnimateInt<AnimStates>(t, [](AnimStates s) { return s == AnimStates::From ? 0 : 500; }, LinearSpec());
    });
    rule.Launch(AnimateTask(&state, AnimStates::To));
    rule.AdvanceTimeByFrame();   // composes To and takes the start time
    rule.AdvanceTimeBy(160);
    rule.WaitForIdle();
    CHECK_NEAR(float(value), 533.0f, 1.0f);
    addExtra.Set(true);
    rule.AdvanceTimeBy(16);   // 176 ms
    rule.WaitForIdle();
    CHECK_NEAR(float(value), 586.7f, 1.0f);
    rule.AdvanceTimeBy(16);   // 192 ms: no frame skipped after the recomposition
    rule.WaitForIdle();
    CHECK_NEAR(float(value), 640.0f, 1.0f);
    rule.AdvanceTimeBy(96);   // 288 ms, a frame before To
    rule.WaitForIdle();
    CHECK_NEAR(float(value), 960.0f, 1.0f);
    rt::Job& other = rule.Launch(AnimateTask(&state, AnimStates::Other));
    rule.AdvanceTimeBy(16);   // 304 ms: the initial value animation reaches 1000 while Other composes
    rule.WaitForIdle();
    CHECK_NEAR(float(value), 1000.0f, 1.0f);
    rule.wallOffset += 144 * Ms;
    rule.AdvanceTimeBy(16);   // the whole 160 ms: an animation was already running
    rule.WaitForIdle();
    CHECK_NEAR(float(value), 1533.3f, 1.0f);
    rule.AdvanceTimeBy(5000);
    rule.WaitForIdle();
    CHECK(other.Done());
    CHECK_EQ(value, 2000);
}
