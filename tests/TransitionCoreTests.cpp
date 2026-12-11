// animation-core's TransitionTest (androidDeviceTest), ported to the host clock case by case.
// Not ported: snapshotTotalDurationNanos (snapshotFlow), the recomposition-count tests (kiln has
// no recomposition counters to observe them by), testLazyChildTransitionLabel (kiln transitions
// carry no labels), recreatingMutableStatesAmidTransition (a transition follows one state
// object in kiln; recreating it recreates the transition) and the SeekableTransitionState
// variant of childTransitionStartsUninterrupted (seeking keeps its own tests).
#include "Check.h"
#include <kiln/Function.h>

#include "kiln/animation/Animation.h"
#include "kiln/foundation/Transition.h"
#include "kiln/ui/LayoutNode.h"

#include <cmath>

using namespace kiln;
using namespace kiln::foundation;

namespace {
    constexpr std::int64_t Ms = 1'000'000;
    struct Harness {
        ui::Owner owner;
        rt::Dispatcher& d = rt::Dispatcher::Main();
        rt::Composition composition{ owner.Root(), d };
        std::int64_t now = 0;
        Harness() { static std::int64_t next = 5'000'000 * Ms; now = next; next += 100'000 * Ms; }
        void Run(kiln::Function<void()> content) { composition.SetContent(std::move(content)); Pump(); }
        void Pump() { d.RunPending(); composition.Recompose(); d.RunPending(); composition.Recompose(); }
        void Frame(std::int64_t ms = 16) { now += ms * Ms; d.RunFrame(now); Pump(); }
        void Frames(int n, std::int64_t ms = 16) { for (int i = 0; i < n; ++i) Frame(ms); }
        void Idle(int maxFrames = 2000) { for (int i = 0; i < maxFrames; ++i) Frame(); }
    };
    enum class AnimStates { From, To };
    anim::Vec Lab(ui::Color c) { const auto v = ui::ToOklab(c); return { v[0], v[1], v[2], v[3] }; }
    // The animated Oklab vector as the colour AnimateColor returns.
    bool SameColor(ui::Color a, const anim::Vec& lab) { return a == ui::FromOklab({ lab[0], lab[1], lab[2], lab[3] }); }
    using Seg = Transition<AnimStates>::Segment;
}

TEST(TransitionChildrenFollowTheirAnimationsOnThePlayTime) {   // transitionTest
    Harness h;
    rt::State<AnimStates> target(AnimStates::From);
    const anim::SpecPtr spring1 = anim::Spring(anim::spring::DampingRatioHighBouncy);
    const anim::SpecPtr spring2 = anim::Spring(anim::spring::DampingRatioLowBouncy, anim::spring::StiffnessLow);
    const anim::SpecPtr keyframes1 = anim::Keyframes(1000, { { 0, { 0 } }, { 400, { 200 } }, { 1000, { 1000 } } });
    const anim::SpecPtr keyframes2 = anim::Keyframes(800, { { 0, { 0 } }, { 400, { -500 } }, { 800, { -1000 } } });
    anim::TargetBasedAnimation floatAnim1(spring1, 0.0f, 1.0f), floatAnim2(spring2, 1.0f, 0.0f);
    anim::TargetBasedAnimation colorAnim1(anim::Tween(1000), Lab(ui::Color::Red()), Lab(ui::Color::Green()), {}, 4);
    anim::TargetBasedAnimation colorAnim2(anim::Tween(1000), Lab(ui::Color::Green()), Lab(ui::Color::Red()), {}, 4);
    anim::TargetBasedAnimation keyframesAnim1(keyframes1, 0.0f, 0.0f), keyframesAnim2(keyframes2, 0.0f, 0.0f);
    float animFloat = -1, animKeyframes = -1;
    ui::Color animColor{};
    int checked = 0;
    h.Run([&] {
        auto& t = UpdateTransition(target.Get());
        animFloat = AnimateFloat<AnimStates>(t, [](AnimStates s) { return s == AnimStates::From ? 0.0f : 1.0f; }, [&](const Seg& seg) {
            return seg.IsTransitioningTo(AnimStates::From, AnimStates::To) ? spring1 : spring2;
        });
        animColor = AnimateColor<AnimStates>(t, [](AnimStates s) { return s == AnimStates::From ? ui::Color::Red() : ui::Color::Green(); },
                                             [](const Seg&) { return anim::Tween(1000); });
        animKeyframes = AnimateFloat<AnimStates>(t, [](AnimStates) { return 0.0f; }, [&](const Seg& seg) {
            return seg.IsTransitioningTo(AnimStates::From, AnimStates::To) ? keyframes1 : keyframes2;
        });
        if (t.IsRunning()) {
            const std::int64_t play = t.Core().PlayTimeNanos();
            const bool to = t.TargetState() == AnimStates::To;
            CHECK_NEAR((to ? floatAnim1 : floatAnim2).ValueFromNanos(play)[0], animFloat, 0.00001f);
            CHECK(SameColor(animColor, (to ? colorAnim1 : colorAnim2).ValueFromNanos(play)));
            CHECK_NEAR((to ? keyframesAnim1 : keyframesAnim2).ValueFromNanos(play)[0], animKeyframes, 0.00001f);
            CHECK(t.CurrentSegment().targetState == (to ? AnimStates::To : AnimStates::From));
            CHECK(t.CurrentSegment().initialState == (to ? AnimStates::From : AnimStates::To));
            ++checked;
        }
    });
    CHECK_EQ(animFloat, 0.0f);
    CHECK(animColor == ui::Color::Red());
    target.Set(AnimStates::To);
    h.Idle(200);
    CHECK_EQ(animFloat, 1.0f);
    CHECK(animColor == ui::Color::Green());
    target.Set(AnimStates::From);
    h.Idle(200);
    CHECK_EQ(animFloat, 0.0f);
    CHECK(animColor == ui::Color::Red());
    CHECK(checked > 20);
}

TEST(TransitionStartsPulsingOnTheNextFrame) {   // startPulsingNextFrameTest
    Harness h;
    rt::State<AnimStates> target(AnimStates::From);
    const anim::TargetBasedAnimation anim(anim::Tween(200), 0.0f, 1000.0f);
    float actual = -1;
    std::int64_t start = -1, playTime = 0;
    h.Run([&] {
        auto& t = UpdateTransition(target.Get());
        actual = AnimateFloat<AnimStates>(t, [](AnimStates s) { return s == AnimStates::From ? 0.0f : 1000.0f; },
                                          [](const Seg&) { return anim::Tween(200); });
    });
    target.Set(AnimStates::To);
    h.Pump();
    CHECK_EQ(actual, 0.0f);
    while (playTime <= 200 * Ms) {
        h.Frame();
        if (start < 0) start = h.now;
        playTime = h.now - start;
        CHECK_EQ(anim.ValueFromNanos(playTime)[0], actual);
    }
}

TEST(AnimationAddedInFlightStartsWhereItJoinsAndLeavesTheOthersAlone) {   // addNewAnimationInFlightTest
    Harness h;
    rt::State<AnimStates> target(AnimStates::From);
    const anim::TargetBasedAnimation first(anim::Tween(1000), -100.0f, 0.0f), later(anim::Tween(800), 0.0f, 1000.0f);
    float firstValue = 0, laterValue = 0;
    std::int64_t joined = -1, playTime = 0;
    rt::State<bool> add(false);
    h.Run([&] {
        auto& t = UpdateTransition(target.Get());
        firstValue = AnimateFloat<AnimStates>(t, [](AnimStates s) { return s == AnimStates::From ? -100.0f : 0.0f; },
                                              [](const Seg&) { return anim::Tween(1000); });
        if (t.IsRunning()) CHECK_EQ(first.ValueFromNanos(t.Core().PlayTimeNanos())[0], firstValue);
        if (add.Get()) {
            if (joined < 0) joined = t.Core().PlayTimeNanos();
            laterValue = AnimateFloat<AnimStates>(t, [](AnimStates s) { return s == AnimStates::From ? 0.0f : 1000.0f; },
                                                  [](const Seg&) { return anim::Tween(800); });
            if (t.IsRunning()) {
                playTime = t.Core().PlayTimeNanos() - joined;
                CHECK_EQ(later.ValueFromNanos(playTime)[0], laterValue);
            }
        }
    });
    target.Set(AnimStates::To);
    h.Pump();
    h.Frames(10);
    add.Set(true);
    h.Idle(100);
    CHECK(joined > 0);
    CHECK(playTime > 800 * Ms);
    CHECK_EQ(firstValue, 0.0f);
    CHECK_EQ(laterValue, 1000.0f);
}

TEST(MutableTransitionStateStartsAnimatingRightAway) {   // initialStateTest
    Harness h;
    MutableTransitionState<AnimStates> state(AnimStates::From);
    state.SetTargetState(AnimStates::To);
    const anim::TargetBasedAnimation anim(anim::Tween(800), 0.0f, 1000.0f);
    float value = -1;
    h.Run([&] {
        auto& t = UpdateTransition(state);
        value = AnimateFloat<AnimStates>(t, [](AnimStates s) { return s == AnimStates::From ? 0.0f : 1000.0f; },
                                         [](const Seg&) { return anim::Tween(800); });
    });
    std::int64_t start = -1, playTime = 0;
    while (!anim.IsFinishedFromNanos(playTime)) {
        h.Frame();
        if (start < 0) start = h.now;
        playTime = h.now - start;
        CHECK_EQ(anim.ValueFromNanos(playTime)[0], value);
    }
    CHECK(playTime >= 800 * Ms);
    CHECK_EQ(value, 1000.0f);
}

TEST(MutableTransitionStateIsIdleOnlyOnceSettled) {   // testMutableTransitionStateIsIdle
    Harness h;
    MutableTransitionState<bool> state(false);
    Transition<bool>* transition = nullptr;
    h.Run([&] {
        transition = &UpdateTransition(state);
        AnimateFloat<bool>(*transition, [](bool s) { return s ? 1.0f : 0.0f; });
    });
    CHECK(state.IsIdle());
    state.SetTargetState(true);
    CHECK(!state.IsIdle());
    int frames = 0;
    while (transition->CurrentState() != true && frames++ < 500) {
        CHECK(!state.IsIdle());
        h.Frame();
    }
    CHECK(state.IsIdle());
    state.SetTargetState(false);
    CHECK(!state.IsIdle());
    frames = 0;
    while (transition->CurrentState() == true && frames++ < 500) {
        CHECK(!state.IsIdle());
        h.Frame();
    }
    CHECK(state.IsIdle());
}

TEST(ChildTransitionRunsOnlyWhileItsStateChanges) {   // testCreateChildTransition
    Harness h;
    rt::State<int> intState(1);
    float parentFloat = 1, childFloat = 1;
    Transition<int>* parent = nullptr;
    Transition<bool>* child = nullptr;
    h.Run([&] {
        auto& t = UpdateTransition(intState.Get());
        parent = &t;
        parentFloat = AnimateFloat<int>(t, [](int s) { return s == 0 ? 0.0f : s == 1 ? 1.0f : 2.0f; },
                                        [](const Transition<int>::Segment&) { return anim::Tween(100); });
        auto& c = CreateChildTransition<bool, int>(t, [](const int& s) { return s == 1; });
        child = &c;
        childFloat = AnimateFloat<bool>(c, [](bool s) { return s ? 1.0f : 0.0f; }, [](const Transition<bool>::Segment&) { return anim::Tween(500); });
    });
    CHECK_EQ(parentFloat, 1.0f);
    CHECK_EQ(childFloat, 1.0f);
    intState.Set(0);
    h.Pump();
    for (int i = 0; i < 100 && parent->TargetState() != parent->CurrentState(); ++i) {
        h.Frame();
        const std::int64_t play = parent->Core().PlayTimeNanos();
        if (play > 0 && play <= 500 * Ms) {
            CHECK(parent->IsRunning());
            CHECK(child->IsRunning());
        }
    }
    CHECK_EQ(parentFloat, 0.0f);
    CHECK_EQ(childFloat, 0.0f);
    intState.Set(2);
    h.Pump();
    for (int i = 0; i < 100 && parent->TargetState() != parent->CurrentState(); ++i) {
        h.Frame();
        CHECK(child->CurrentState() == child->TargetState());   // false -> false: nothing to run
        const std::int64_t play = parent->Core().PlayTimeNanos();
        if (play > 120 * Ms) CHECK(!parent->IsRunning());
        else if (play > 0) CHECK(parent->IsRunning());
    }
    CHECK_EQ(parentFloat, 2.0f);
    CHECK_EQ(childFloat, 0.0f);
}

TEST(AnimationAddedToACompletedChildTransitionStartsWithTheNewTarget) {   // addAnimationToCompletedChildTransition
    Harness h;
    MutableTransitionState<bool> state(false);
    float value1 = 0, value2 = 0, value3 = 0;
    auto linear = [](int ms) { return [ms](const Transition<bool>::Segment&) { return anim::Tween(ms, 0, anim::Linear()); }; };
    h.Run([&] {
        auto& parent = UpdateTransition(state);
        value1 = AnimateFloat<bool>(parent, [](bool s) { return s ? 1000.0f : 0.0f; }, linear(1600));
        auto& child = CreateChildTransition<bool, bool>(parent, [](const bool& s) { return s; });
        value2 = AnimateFloat<bool>(child, [](bool s) { return s ? 1000.0f : 0.0f; }, linear(160));
        value3 = !parent.TargetState() ? AnimateFloat<bool>(child, [](bool s) { return s ? 0.0f : 1000.0f; }, linear(160)) : 0.0f;
    });
    state.SetTargetState(true);
    h.Frame();   // composes the change
    CHECK_EQ(value1, 0.0f);
    CHECK_EQ(value2, 0.0f);
    CHECK_EQ(value3, 0.0f);
    h.Frame();   // latches the start
    CHECK_EQ(value1, 0.0f);
    CHECK_EQ(value2, 0.0f);
    h.Frame();   // first frame of the animation
    CHECK_NEAR(value1, 10.0f, 0.1f);
    CHECK_NEAR(value2, 100.0f, 0.1f);
    CHECK_EQ(value3, 0.0f);
    h.Frames(10);
    CHECK_NEAR(value1, 110.0f, 0.1f);
    CHECK_EQ(value2, 1000.0f);
    CHECK_EQ(value3, 0.0f);
    state.SetTargetState(false);
    h.Frame();   // composes the change; the clock keeps running
    CHECK_NEAR(value1, 120.0f, 0.1f);
    CHECK_EQ(value2, 1000.0f);
    CHECK_EQ(value3, 0.0f);
    float prev1 = value1, prev2 = value2;
    h.Frame();
    CHECK(value1 < prev1);
    CHECK(value2 < prev2);
    CHECK_NEAR(value3, 100.0f, 0.1f);
    prev1 = value1;
    prev2 = value2;
    h.Frame();
    CHECK(value1 < prev1);
    CHECK(value2 < prev2);
    CHECK_NEAR(value3, 200.0f, 0.1f);
}

TEST(ChildTransitionStartsUninterruptedFromATransitionState) {   // childTransitionStartsUninterrupted_usingTransitionState
    Harness h;
    MutableTransitionState<int> state(0);
    ui::Color color{};
    h.Run([&] {
        auto& t = UpdateTransition(state);
        auto& c = CreateChildTransition<bool, int>(t, [](const int& s) { return s > 1; });
        // keyframes { Color.Yellow atFraction 0f }: the default 300 ms, from yellow.
        color = AnimateColor<bool>(c, [](bool s) { return s ? ui::Color::Red() : ui::Color::Blue(); }, [](const Transition<bool>::Segment&) {
            return anim::Keyframes(300, { { 0, Lab(ui::Color::Yellow()) } });
        });
    });
    CHECK(color == ui::Color::Blue());
    state.SetTargetState(1);
    h.Frames(2);
    CHECK(color == ui::Color::Blue());
    CHECK_EQ(state.CurrentState(), 1);
    state.SetTargetState(2);
    h.Frames(2);
    CHECK(SameColor(color, Lab(ui::Color::Yellow())));
    CHECK_EQ(state.CurrentState(), 1);
    h.Idle(60);
    CHECK(color == ui::Color::Red());
    CHECK_EQ(state.CurrentState(), 2);
    state.SetTargetState(3);
    h.Frames(2);
    CHECK(color == ui::Color::Red());
    CHECK_EQ(state.CurrentState(), 3);
    state.SetTargetState(1);
    h.Frames(2);
    CHECK(SameColor(color, Lab(ui::Color::Yellow())));
    CHECK_EQ(state.CurrentState(), 3);
}

TEST(RecreatedTransitionStateAnimatesAsExpected) {   // recreatedTransition_animatesAsExpected
    Harness h;
    constexpr int animDuration = 10 * 16;
    int baseValue = 0;
    rt::State<std::shared_ptr<MutableTransitionState<AnimStates>>, rt::NeverEqual> transitionState(std::make_shared<MutableTransitionState<AnimStates>>(AnimStates::From));
    auto valueFor = [&](AnimStates s) { return baseValue * 2.0f + (s == AnimStates::To ? 1.0f : 0.0f); };
    float value = -1;
    h.Run([&] {
        auto state = transitionState.Get();
        auto& t = UpdateTransition(*state, rt::Key(std::int64_t(reinterpret_cast<std::uintptr_t>(state.get()))));
        value = AnimateFloat<AnimStates>(t, valueFor, [](const Seg& s) {
            return s.IsTransitioningTo(AnimStates::From, AnimStates::To) ? anim::Tween(animDuration, 0, anim::Linear())
                                                                       : anim::Tween(animDuration * 2, 0, anim::Linear());
        }, rt::Key(std::int64_t(reinterpret_cast<std::uintptr_t>(state.get()))));
    });
    CHECK_EQ(value, 0.0f);
    transitionState.Set(std::make_shared<MutableTransitionState<AnimStates>>(AnimStates::From));
    h.Pump();
    transitionState.Peek()->SetTargetState(AnimStates::To);
    h.Pump();
    h.Frames(1);
    CHECK_EQ(value, 0.0f);
    h.Frames(5);
    CHECK_NEAR(value, 0.5f, 0.0001f);
    h.Idle(30);
    CHECK(!transitionState.Peek()->m_Running);
    CHECK(transitionState.Peek()->CurrentState() == AnimStates::To);
    baseValue = 1;
    transitionState.Set(std::make_shared<MutableTransitionState<AnimStates>>(AnimStates::From));
    h.Pump();
    h.Frames(2);
    CHECK(transitionState.Peek()->CurrentState() == AnimStates::From);
    CHECK_EQ(value, 2.0f);
    transitionState.Peek()->SetTargetState(AnimStates::To);
    h.Pump();
    h.Frames(1);
    h.Frames(5);
    CHECK(transitionState.Peek()->CurrentState() == AnimStates::From);
    CHECK_NEAR(value, 2.5f, 0.0001f);
}

TEST(TransitionInterruptionAwareSpecIsKeptOnInterruption) {   // interruptionAwareAnimationSpec_preservedOnInterruption
    struct Recording final : anim::AnimationSpec {
        anim::SpecPtr delegate = anim::Spring();
        bool* interrupted;
        int* calls;
        float* initial;
        float* velocity;
        Recording(bool* i, int* c, float* v0, float* vel) : interrupted(i), calls(c), initial(v0), velocity(vel) {}
        anim::Vec ValueAt(std::int64_t n, const anim::Vec& f, const anim::Vec& t, const anim::Vec& v0, int d) const override {
            if (*interrupted) { ++*calls; *initial = f[0]; *velocity = v0[0]; }
            return delegate->ValueAt(n, f, t, v0, d);
        }
        anim::Vec VelocityAt(std::int64_t n, const anim::Vec& f, const anim::Vec& t, const anim::Vec& v0, int d) const override {
            return delegate->VelocityAt(n, f, t, v0, d);
        }
        std::int64_t DurationNanos(const anim::Vec& f, const anim::Vec& t, const anim::Vec& v0, int d) const override {
            return delegate->DurationNanos(f, t, v0, d);
        }
    };
    bool interruptedPhase = false;
    int calls = 0;
    float recordedInitial = NAN, recordedVelocity = NAN;
    const anim::SpecPtr spec = anim::InterruptionAware(std::make_shared<Recording>(&interruptedPhase, &calls, &recordedInitial, &recordedVelocity));
    Harness h;
    rt::State<bool> target(false);
    float value = 0;
    h.Run([&] {
        auto& t = UpdateTransition(target.Get());
        value = AnimateFloat<bool>(t, [](bool s) { return s ? 100.0f : 0.0f; }, [&](const Transition<bool>::Segment&) { return spec; });
    });
    target.Set(true);
    h.Frames(2);   // composes, then latches the start
    h.Frames(4);
    target.Set(false);
    h.Frame();
    const float atInterruption = value;
    CHECK(atInterruption > 0.0f);
    CHECK(atInterruption < 100.0f);
    interruptedPhase = true;
    h.Frame();
    h.Frames(2);
    CHECK(calls > 0);
    CHECK_EQ(recordedInitial, atInterruption);
    CHECK(recordedVelocity > 0.0f);
}

TEST(TransitionInterruptionAwareSpecUsesItsInterruptionSpec) {   // interruptionAwareAnimationSpec_usesInterruptionSpecOnInterruption
    Harness h;
    rt::State<bool> target(false);
    float value = 0;
    h.Run([&] {
        auto& t = UpdateTransition(target.Get());
        value = AnimateFloat<bool>(t, [](bool s) { return s ? 100.0f : 0.0f; }, [](const Transition<bool>::Segment&) {
            return anim::InterruptionAware(anim::Tween(200, 0, anim::Linear()), anim::Tween(100, 0, anim::Linear()));
        });
    });
    target.Set(true);
    h.Frames(2);   // composes, then latches the start
    h.Frames(4);   // 64 ms into the 200 ms tween (a 100 ms one would be at 64)
    CHECK_NEAR(value, 32.0f, 0.1f);
    target.Set(false);   // interrupted: the 100 ms interruption spec, from the frame it is composed in
    h.Frame();
    const float atInterruption = value;
    CHECK_NEAR(atInterruption, 40.0f, 0.1f);
    h.Frames(4);   // 64 ms into the 100 ms tween
    CHECK_NEAR(value, atInterruption * 0.36f, 0.1f);
    h.Frames(3);   // past 100 ms: done (the 200 ms tween would still run)
    CHECK_EQ(value, 0.0f);
    target.Set(true);   // from rest: the 200 ms spec again
    h.Frames(2);
    h.Frames(4);
    CHECK_NEAR(value, 32.0f, 0.1f);
}
