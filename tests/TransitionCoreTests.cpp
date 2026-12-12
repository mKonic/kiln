// animation-core's TransitionTest, DeferredTransitionTest, InfiniteTransitionTest and
// DurationScaleTransitionTest (androidDeviceTest), ported to the host clock case by case.
// The SeekableTransitionState variants
// (childTransitionStartsUninterrupted, DurationScale's two) are in SeekableTransitionTests.
#include "Check.h"
#include <kiln/Function.h>

#include "kiln/animation/Animation.h"
#include "kiln/foundation/Transition.h"
#include "kiln/runtime/SnapshotFlow.h"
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

TEST(TransitionSegmentSettlesInPlaceWithoutRecomposingReaders) {
    rt::State<AnimStates> target(AnimStates::From);
    Transition<AnimStates> *parent = nullptr, *child = nullptr;
    int compositions = 0;
    Seg seen{};
    Harness h;
    h.Run([&] {
        parent = &UpdateTransition(target.Get());
        child = &CreateChildTransition<AnimStates, AnimStates>(*parent, [](AnimStates s) { return s; });
        for (auto* t : { parent, child }) {
            AnimateFloatState<AnimStates>(*t, [](AnimStates s) { return s == AnimStates::From ? 0.f : 1000.f; },
                                          [](const Seg&) { return anim::Tween(100, 0, anim::Linear()); });
        }
        const rt::Keys stable(1);
        h.composition.Child([&] { seen = parent->CurrentSegment(); ++compositions; }, {}, &stable);
    });
    target.Set(AnimStates::To);
    h.Frames(2);
    CHECK(parent->IsRunning());
    CHECK(seen.IsTransitioningTo(AnimStates::From, AnimStates::To));
    const int during = compositions;
    const auto& segment = parent->CurrentSegment();
    CHECK(segment.IsTransitioningTo(AnimStates::From, AnimStates::To));
    CHECK(child->CurrentSegment().IsTransitioningTo(AnimStates::From, AnimStates::To));
    h.Frame(200);
    CHECK(!parent->IsRunning());
    CHECK(parent->CurrentState() == AnimStates::To);
    CHECK(segment.IsTransitioningTo(AnimStates::To, AnimStates::To));
    CHECK(child->CurrentSegment().IsTransitioningTo(AnimStates::To, AnimStates::To));
    CHECK_EQ(compositions, during);
}

TEST(TransitionSegmentReleasesPastParentChildAndAnimationStates) {
    using Target = std::shared_ptr<bool>;
    for (bool animate : { false, true }) {
        rt::State<Target> target(std::make_shared<bool>(false));
        Harness h;
        h.Run([&] {
            auto& parent = UpdateTransition(target.Get());
            if (animate) {
                AnimateFloatState<Target>(parent, [](const Target& s) { return *s ? 1.f : 0.f; },
                                         [](const auto&) { return anim::Tween(50, 0, anim::Linear()); });
            } else {
                CreateChildTransition<Target, Target>(parent, [](const Target& s) { return s; });
            }
        });
        for (int i = 0; i < 3; ++i) {
            const std::weak_ptr<bool> old = target.Peek();
            target.Set(std::make_shared<bool>(i % 2 == 0));
            h.Frames(8);
            CHECK(old.expired());
        }
    }
}

TEST(TransitionSegmentTargetValueChangeAfterFinishUsesSettledSpec) {
    rt::State<bool> target(false);
    rt::State<float> offset(0);
    AnimatedFloat value;
    Harness h;
    h.Run([&] {
        auto& t = UpdateTransition(target.Get());
        value = AnimateFloatState<bool>(t, [&](bool s) { return s ? 100.f + offset.Get() : 0.f; }, [](const auto& segment) {
            return segment.IsTransitioningTo(false, true) ? anim::Tween(1000, 0, anim::Linear()) : anim::Snap();
        });
    });
    target.Set(true);
    h.Frames(2);
    h.Frame(500);
    CHECK_EQ(value.Value(), 50.f);
    h.Frame(1500);
    CHECK_EQ(value.Value(), 100.f);
    offset.Set(100.f);
    h.Frames(6);
    CHECK_EQ(value.Value(), 200.f);
}

TEST(DeferredTransitionSegmentSettlesAfterCancel) {
    DeferredTransitionState<AnimStates> state(AnimStates::From);
    Transition<AnimStates> *parent = nullptr, *child = nullptr;
    Harness h;
    h.Run([&] {
        parent = &RememberDeferredTransition(state);
        child = &CreateChildTransition<AnimStates, AnimStates>(*parent, [](AnimStates s) { return s; });
        for (auto* t : { parent, child }) {
            AnimateInt<AnimStates>(*t, [](AnimStates s) { return s == AnimStates::From ? 0 : 1000; },
                                   [](const Seg&) { return anim::Tween(100, 0, anim::Linear()); });
        }
    });
    state.Defer(AnimStates::To);
    h.Frame();
    for (auto* t : { parent, child }) CHECK(t->PendingTargetState() == AnimStates::To);
    state.AnimateTo(AnimStates::From);
    h.Frame();
    for (auto* t : { parent, child }) CHECK(t->CurrentSegment().IsTransitioningTo(AnimStates::To, AnimStates::From));
    h.Frames(5, 100);
    for (auto* t : { parent, child }) {
        CHECK(!t->PendingTargetState());
        CHECK(!t->IsRunning());
        CHECK(t->CurrentState() == AnimStates::From);
        CHECK(t->CurrentSegment().IsTransitioningTo(AnimStates::From, AnimStates::From));
    }
}

TEST(TransitionSegmentChildLabelsIncludeParentPath) {
    Harness h;
    h.Run([&] {
        auto& plain = UpdateTransition(1);
        auto& labeled = UpdateTransition(1, {}, "Parent");
        auto matches = [](int s) { return s == 1; };
        CHECK(plain.label.empty());
        CHECK((CreateChildTransition<bool, int>(plain, matches).label == "ChildTransition"));
        CHECK((CreateChildTransition<bool, int>(plain, matches, {}, "CustomChild").label == "CustomChild"));
        CHECK(labeled.label == "Parent");
        CHECK((CreateChildTransition<bool, int>(labeled, matches).label == "Parent > ChildTransition"));
        auto& custom = CreateChildTransition<bool, int>(labeled, matches, {}, "CustomChild");
        CHECK(custom.label == "Parent > CustomChild");
        auto& nested = CreateChildTransition<bool, bool>(custom, [](bool s) { return s; }, {}, "Grandchild");
        CHECK(nested.label == "Parent > CustomChild > Grandchild");
    });
}

TEST(TransitionSegmentCallersComposeOncePerTarget) {
    for (bool conditional : { false, true }) {
        MutableTransitionState<bool> state(false);
        rt::State<bool> show(false);
        int hidden = 0, visible = 0;
        AnimatedFloat alpha;
        Harness h;
        h.Run([&] {
            if (conditional && !state.TargetState()) return;
            auto& t = UpdateTransition(state);
            if (conditional || show.Get() || state.CurrentState()) {
                ++visible;
                alpha = AnimateFloatState<bool>(t, [](bool s) { return s ? 1.f : 0.f; }, [](const auto&) { return anim::Tween(100); });
            } else ++hidden;
        });
        show.Set(true);
        state.SetTargetState(true);
        h.Frames(12);
        CHECK_EQ(hidden, conditional ? 0 : 1);
        CHECK_EQ(visible, 1);
        CHECK(state.CurrentState());
        CHECK_EQ(alpha.Value(), 1.f);
    }
}

TEST(TransitionSegmentSnapshotTotalDurationTracksChildChanges) {
    rt::State<bool> target(false), extra(false);
    std::vector<std::int64_t> durations;
    Harness h;
    h.Run([&] {
        auto& t = UpdateTransition(target.Get());
        AnimateFloatState<bool>(t, [](bool s) { return s ? 1.f : 0.f; }, [](const auto&) { return anim::Tween(100); });
        if (extra.Get()) {
            auto& child = CreateChildTransition<bool, bool>(t, [](bool s) { return s; });
            AnimateFloatState<bool>(child, [](bool s) { return s ? 1.f : 0.f; }, [](const auto&) { return anim::Tween(200); });
        }
        h.composition.LaunchedEffect({}, [&] {
            return rt::SnapshotFlow<std::int64_t>([&t] { return t.TotalDurationNanos(); }).Collect([&](auto d) { durations.push_back(d); });
        });
    });
    CHECK(durations == std::vector<std::int64_t>{ 0 });
    target.Set(true);
    extra.Set(true);
    h.Frames(2);
    CHECK_EQ(durations.back(), 200 * Ms);
    extra.Set(false);
    h.Frame();
    h.Pump();   // apply the child's removal and dispatch the snapshotFlow collector
    CHECK_EQ(durations.back(), 100 * Ms);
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

TEST(TransitionSegmentRecreatingMutableStateRestartsInFlight) {
    MutableTransitionState<AnimStates> first(AnimStates::From), second(AnimStates::From);
    first.SetTargetState(AnimStates::To);
    second.SetTargetState(AnimStates::To);
    rt::State<bool> recreate(false);
    AnimatedFloat value;
    Harness h;
    h.Run([&] {
        auto& t = UpdateTransition(recreate.Get() ? second : first);
        value = AnimateFloatState<AnimStates>(t, [](AnimStates s) { return s == AnimStates::From ? 0.f : 1000.f; },
                                              [](const Seg&) { return anim::Tween(800); });
    });
    h.Frames(7);
    CHECK(value.Value() > 0.f);
    recreate.Set(true);
    h.Pump();
    CHECK_EQ(value.Value(), 0.f);
    const anim::TargetBasedAnimation tween(anim::Tween(800), 0.f, 1000.f);
    for (int i = 0; i <= 50; ++i) {
        h.Frame();
        CHECK_EQ(value.Value(), tween.ValueFromNanos(i * 16 * Ms)[0]);
    }
    CHECK(second.IsIdle());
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

// DurationScaleTransitionTest.childTransitionWithDurationScale (the SeekableTransitionState
// variants are with the seeking tests).
TEST(ChildTransitionAddedMidFlightFollowsTheDurationScale) {
    struct Scale { float saved = anim::DurationScale(); Scale() { anim::SetDurationScale(4); } ~Scale() { anim::SetDurationScale(saved); } } scale;
    Harness h;
    MutableTransitionState<int> state(0);
    float value1 = -1, value2 = -1;
    rt::State<bool> withChild(false);
    auto linear160 = [](const auto&) { return anim::Tween(160, 0, anim::Linear()); };
    h.Run([&] {
        auto& t = UpdateTransition(state);
        value1 = AnimateFloat<int>(t, [](int s) { return s == 0 ? 0.0f : 1000.0f; }, linear160);
        if (withChild.Get()) {
            auto& child = CreateChildTransition<int, int>(t, [](const int& s) { return s; });
            value2 = AnimateFloat<int>(child, [](int s) { return s == 0 ? 0.0f : 1000.0f; }, linear160);
        }
    });
    h.Frame();   // settle
    state.SetTargetState(1);
    h.Frame();   // recompose
    h.Frame();   // lock in the clock
    CHECK_EQ(value1, 0.0f);
    CHECK_EQ(value2, -1.0f);
    h.Frames(20);   // 320 ms: half way at scale 4
    CHECK_NEAR(value1, 500.0f, 0.1f);
    CHECK_EQ(value2, -1.0f);
    withChild.Set(true);
    h.Frame();
    CHECK_EQ(value2, 0.0f);
    h.Frames(20);
    CHECK_EQ(value1, 1000.0f);
    CHECK_NEAR(value2, 500.0f, 0.1f);
    h.Frames(20);
    CHECK_EQ(value2, 1000.0f);
}

// InfiniteTransitionTest.transitionTest. Upstream's loop bound compares nanoseconds with 2100
// and so checks a single frame; this runs the intended 2.1 s.
TEST(InfiniteTransitionRepeatsReversedKeyframesAndRestartedTweens) {
    Harness h;
    const anim::TargetBasedAnimation colorAnim(anim::Tween(1000), Lab(ui::Color::Red()), Lab(ui::Color::Green()), {}, 4);
    const anim::SpecPtr keyframes = anim::Keyframes(1000, { { 0, { 0 } }, { 400, { 200 } }, { 1000, { 1000 } } });
    const anim::TargetBasedAnimation keyframesAnim(keyframes, 0.0f, 0.0f);
    float animFloat = 0;
    ui::Color animColor{};
    h.Run([&] {
        auto& t = RememberInfiniteTransition();
        animFloat = AnimateFloat(t, 0, 0, anim::InfiniteRepeatable(keyframes, anim::RepeatMode::Reverse));
        animColor = AnimateColor(t, ui::Color::Red(), ui::Color::Green(), anim::InfiniteRepeatable(anim::Tween(1000)));
    });
    std::int64_t start = -1, playTime = 0;
    int frames = 0;
    while (playTime < 2100 * Ms) {
        h.Frame();
        if (start < 0) start = h.now;
        playTime = h.now - start;
        std::int64_t iteration = playTime % (2000 * Ms);
        if (iteration > 1000 * Ms) iteration = 2000 * Ms - iteration;
        CHECK_NEAR(keyframesAnim.ValueFromNanos(iteration)[0], animFloat, 0.01f);
        CHECK(SameColor(animColor, colorAnim.ValueFromNanos(playTime % (1000 * Ms))));
        ++frames;
    }
    CHECK(frames > 100);
}

// DeferredTransitionTest, ported case by case.
namespace { enum class TS { A, B, C }; }

TEST(DeferredTransitionHoldsAPendingTargetUntilAnimateTo) {   // initialStateSetImmediately_updatesOnlyWhenReady
    Harness h;
    DeferredTransitionState<TS> state(TS::A);
    Transition<TS>* t = nullptr;
    h.Run([&] { t = &RememberDeferredTransition(state); });
    CHECK(t->TargetState() == TS::A);
    CHECK(!t->PendingTargetState());
    state.Defer(TS::B);
    h.Pump();
    CHECK(t->CurrentState() == TS::A);
    CHECK(t->TargetState() == TS::A);
    CHECK(t->PendingTargetState() == TS::B);
    state.AnimateTo(TS::B);
    h.Pump();
    CHECK(t->TargetState() == TS::B);
    CHECK(!t->PendingTargetState());
}

TEST(DeferredTransitionPendingTargetIsOverriddenByANewOne) {   // pendingState_isOverriddenByNewUpdates
    Harness h;
    DeferredTransitionState<TS> state(TS::A);
    Transition<TS>* t = nullptr;
    h.Run([&] { t = &RememberDeferredTransition(state); });
    state.Defer(TS::B);
    h.Pump();
    CHECK(t->PendingTargetState() == TS::B);
    state.Defer(TS::C);
    h.Pump();
    CHECK(t->CurrentState() == TS::A);
    CHECK(t->TargetState() == TS::A);
    CHECK(t->PendingTargetState() == TS::C);
}

TEST(DeferredInterruptionContinuesTheCurrentAnimationUntilReleased) {   // interruption_continuesCurrentAnimationUntilReady
    Harness h;
    DeferredTransitionState<TS> state(TS::A);
    Transition<TS>* t = nullptr;
    int value = -1;
    h.Run([&] {
        t = &RememberDeferredTransition(state);
        value = AnimateInt<TS>(*t, [](const TS& s) { return s == TS::A ? 0 : 1000; }, [](const Transition<TS>::Segment&) { return anim::Tween(1000, 0, anim::Linear()); });
    });
    state.AnimateTo(TS::B);
    h.Pump();
    h.Frame();
    h.Frames(31, 16); h.Frame(4);   // 500 ms
    CHECK_NEAR(float(value), 500.0f, 20.0f);
    state.Defer(TS::A);
    h.Frame();
    CHECK(t->PendingTargetState() == TS::A);
    CHECK(t->TargetState() == TS::B);
    h.Frames(12); h.Frame(8);   // 200 ms
    CHECK_NEAR(float(value), 700.0f, 20.0f);   // still towards 1000
    state.AnimateTo(TS::A);
    h.Frame();
    CHECK(t->TargetState() == TS::A);
    h.Frames(125);
    CHECK_EQ(value, 0);
}

TEST(DeferredChildTransitionDefersWithItsParent) {   // childTransition_defersSimultaneouslyWithParent
    Harness h;
    DeferredTransitionState<TS> state(TS::A);
    Transition<TS>* t = nullptr;
    Transition<bool>* child = nullptr;
    h.Run([&] {
        t = &RememberDeferredTransition(state);
        child = &CreateChildTransition<bool, TS>(*t, [](const TS& s) { return s == TS::B; });
    });
    state.Defer(TS::B);
    h.Pump();
    CHECK(t->PendingTargetState() == TS::B);
    CHECK(t->TargetState() == TS::A);
    CHECK(!child->TargetState());
    state.AnimateTo(TS::B);
    h.Pump();
    CHECK(t->TargetState() == TS::B);
    CHECK(child->TargetState());
}

TEST(DeferredAnimateFloatUsesTheSegmentSpecOnceReleased) {   // animateFloat_respectsTransitionSpecAfterRelease
    Harness h;
    DeferredTransitionState<TS> state(TS::A);
    float value = 0;
    h.Run([&] {
        auto& t = RememberDeferredTransition(state);
        value = AnimateFloat<TS>(t, [](const TS& s) { return s == TS::B ? 1.0f : 0.0f; }, [](const Transition<TS>::Segment& seg) {
            return seg.IsTransitioningTo(TS::A, TS::B) ? anim::Tween(100, 0, anim::Linear()) : anim::Snap();
        });
    });
    state.Defer(TS::B);
    h.Frame();
    CHECK_EQ(value, 0.0f);
    state.AnimateTo(TS::B);
    h.Frame();
    h.Frames(3);   // 48 ms
    CHECK(value > 0.0f && value < 1.0f);
    h.Frames(7);
    CHECK_EQ(value, 1.0f);
}

TEST(DeferredChildTransitionInheritsThePendingState) {   // childTransition_inheritsPendingState
    Harness h;
    DeferredTransitionState<TS> state(TS::A);
    Transition<TS>* t = nullptr;
    Transition<bool>* child = nullptr;
    h.Run([&] {
        t = &RememberDeferredTransition(state);
        child = &CreateChildTransition<bool, TS>(*t, [](const TS& s) { return s == TS::B; });
    });
    CHECK(!t->PendingTargetState());
    CHECK(!child->PendingTargetState());
    state.Defer(TS::B);
    h.Pump();
    CHECK(t->PendingTargetState() == TS::B);
    CHECK(child->PendingTargetState() == true);
    CHECK(child->TargetState() == false);
    state.AnimateTo(TS::B);
    h.Pump();
    CHECK(!t->PendingTargetState());
    CHECK(!child->PendingTargetState());
    CHECK(child->TargetState());
}

TEST(DeferredAnimateToAThirdStateDropsThePendingOne) {   // animateToThirdState_overridesPendingState
    Harness h;
    DeferredTransitionState<TS> state(TS::A);
    Transition<TS>* t = nullptr;
    h.Run([&] { t = &RememberDeferredTransition(state); });
    state.Defer(TS::B);
    h.Pump();
    CHECK(t->PendingTargetState() == TS::B);
    state.AnimateTo(TS::C);
    h.Pump();
    CHECK(t->TargetState() == TS::C);
    CHECK(!t->PendingTargetState());
}

TEST(DeferringANewStateWhileAnimatingKeepsTheAnimation) {   // deferNewStateWhileAnimating
    Harness h;
    DeferredTransitionState<TS> state(TS::A);
    Transition<TS>* t = nullptr;
    int value = -1;
    h.Run([&] {
        t = &RememberDeferredTransition(state);
        value = AnimateInt<TS>(*t, [](const TS& s) { return s == TS::A ? 0 : 1000; }, [](const Transition<TS>::Segment&) { return anim::Tween(1000, 0, anim::Linear()); });
    });
    state.AnimateTo(TS::B);
    h.Pump();
    h.Frame();
    h.Frames(31); h.Frame(4);   // 500 ms
    CHECK_NEAR(float(value), 500.0f, 20.0f);
    state.Defer(TS::C);
    h.Frame();
    CHECK(t->TargetState() == TS::B);
    CHECK(t->PendingTargetState() == TS::C);
    h.Frames(6); h.Frame(4);   // 100 ms
    CHECK_NEAR(float(value), 600.0f, 20.0f);   // still towards B
}
