// compose animation's AnimatedVisibilityTest (androidDeviceTest), ported on ComposeUiTest.
// kiln's AnimatedVisibility runs its slide and size as 0..1 progress values (labelled "...
// progress"), so where upstream reads the slide/shrink animation values these cases check the
// placement and size they produce. Its built-in animations belong to the visible transition
// the EnterExitTransition is a child of; Find() looks through the related transitions.
#include "Check.h"

#include "kiln/test/ComposeUiTest.h"
#include "kiln/animation/Easing.h"
#include "kiln/animation/Spec.h"
#include "kiln/foundation/AnimatedVisibility.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/foundation/Transition.h"

#include <cmath>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::test;
using ui::Color;
using ui::Dp;
using ui::Modifier;

namespace {
    constexpr int FrameDuration = 16;
    struct Measured { int width = 0, height = 0; };
    Modifier TestModifier(Modifier m, Measured* out) {
        return LayoutMod(std::move(m), [out](MeasureScope& s, Measurable& measurable, const Constraints& c) {
            Placeable& p = measurable.Measure(c);
            out->width = p.Width();
            out->height = p.Height();
            Placeable* pp = &p;
            return s.Layout(p.Width(), p.Height(), [pp](PlacementScope& place) { place.Place(*pp, 0, 0); });
        });
    }
    bool Near(float a, float b, float tolerance) { return std::abs(a - b) <= tolerance; }
    float Lerp(float a, float b, float f) { return a + (b - a) * f; }
    ComposeUiTestOptions WithDensity(float d) { ComposeUiTestOptions o; o.density = d; return o; }

    // The first animation labelled with `part` in t's tree of transitions.
    std::optional<TransitionBase::AnimationState> FindIn(const TransitionBase& t, std::string_view part) {
        if (auto a = t.AnimationLabelled(part)) return a;
        for (const TransitionBase* child : t.Transitions()) if (auto a = FindIn(*child, part)) return a;
        return std::nullopt;
    }
    std::optional<TransitionBase::AnimationState> Find(const TransitionBase& t, std::string_view part) {
        const TransitionBase* root = &t;
        while (root->ParentTransition()) root = root->ParentTransition();
        return FindIn(*root, part);
    }
    Transition<EnterExitState>& ScopeTransition() {
        return *rt::Composition::Current()->Read(LocalAnimatedVisibilityScope)->transition;
    }
    float Red(Color c) { return float((c.argb >> 16) & 0xff) / 255.0f; }
    float Green(Color c) { return float((c.argb >> 8) & 0xff) / 255.0f; }
    float Blue(Color c) { return float(c.argb & 0xff) / 255.0f; }
    void OnDispose(bool* flag) {
        rt::Composition::Current()->DisposableEffect({}, [flag] { return kiln::Function<void()>([flag] { *flag = true; }); });
    }
}

TEST(AnimatedVisibilityExpandShrink) {
    Measured measured;
    rt::State<bool> visible(false);
    ui::Offset offset;
    bool disposed = false;
    ComposeUiTest rule;   // density 1
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        AnimatedVisibility(visible.Get(), TestModifier(Modifier{}, &measured), [&] {
            Box(OnGloballyPositioned(RequiredSize(Modifier{}, Dp(100), Dp(100)), [&](const LayoutCoordinates& co) { offset = co.PositionInRoot(); }),
                Alignment::TopStart(), false, [&] { OnDispose(&disposed); });
        },
        ExpandIn(anim::Tween(160, 0, anim::LinearOutSlowIn()), Alignment::BottomEnd(), true, [](IntSize s) { return IntSize{ s.width / 4, s.height / 2 }; }),
        ShrinkOut(anim::Tween(160, 0, anim::FastOutSlowIn()), Alignment::CenterStart(), true, [](IntSize s) { return IntSize{ s.width / 10, s.height / 5 }; }));
    });
    const auto enterCheck = [&] {
        const float startWidth = 100 / 4.0f, startHeight = 100 / 2.0f, fullSize = 100;
        for (int i = 0; i <= 160; i += FrameDuration) {
            const float fraction = anim::LinearOutSlowIn().Transform(float(i) / 160);
            const float w = Lerp(startWidth, fullSize, fraction), h = Lerp(startHeight, fullSize, fraction);
            CHECK(Near(w, float(measured.width), 2));
            CHECK(Near(h, float(measured.height), 2));
            CHECK(Near(w - fullSize, offset.x, 2));
            CHECK(Near(h - fullSize, offset.y, 2));
            rule.MainClock().AdvanceTimeBy(FrameDuration);
            rule.WaitForIdle();
        }
    };
    rule.RunOnIdle([&] { visible.Set(true); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(!disposed);
    enterCheck();
    rule.RunOnIdle([&] { visible.Set(false); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    const float endWidth = 100 / 10.0f, endHeight = 100 / 5.0f, fullSize = 100;
    for (int i = 0; i <= 160; i += FrameDuration) {
        const float fraction = anim::FastOutSlowIn().Transform(float(i) / 160);
        const float w = Lerp(fullSize, endWidth, fraction), h = Lerp(fullSize, endHeight, fraction);
        CHECK(Near(w, float(measured.width), 2));
        CHECK(Near(h, float(measured.height), 2));
        CHECK(Near(0, offset.x, 2));
        CHECK(Near((h - fullSize) / 2, offset.y, 2));
        rule.MainClock().AdvanceTimeBy(FrameDuration);
        rule.WaitForIdle();
    }
    // The content leaves the composition after the exit.
    rule.MainClock().autoAdvance = true;
    rule.WaitUntil([&] { return disposed; });
    rule.MainClock().autoAdvance = false;
    // Visible again: the same as before.
    rule.RunOnIdle([&] { visible.Set(true); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    enterCheck();
}

// InterruptionHandlingOffset: an exit towards another side takes over where the enter was.
TEST(AnimatedVisibilityShrinksToAnotherSideWithoutAJump) {
    rt::State<bool> visible(false);
    ui::Offset at;
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        AnimatedVisibility(visible.Get(), Modifier{}, [&] {
            Box(OnGloballyPositioned(RequiredSize(Modifier{}, Dp(100), Dp(100)), [&](const LayoutCoordinates& co) { at = co.PositionInRoot(); }));
        }, ExpandIn(anim::Tween(160, 0, anim::Linear()), Alignment::CenterEnd(), true, [](IntSize s) { return IntSize{ 0, s.height }; }),
           ShrinkOut(anim::Tween(1600, 0, anim::Linear()), Alignment::CenterStart(), true, [](IntSize s) { return IntSize{ 0, s.height }; }));
    });
    visible.Set(true);
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(80);
    rule.WaitForIdle();
    CHECK(Near(-50, at.x, 1));
    visible.Set(false);
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(Near(-50, at.x, 12));   // at the start side it would be 0
    rule.MainClock().AdvanceTimeBy(1500);
    rule.WaitForIdle();
    CHECK(Near(0, at.x, 8));      // there in the end
}

TEST(AnimatedVisibilitySlide) {
    const float density = 2;
    Measured measured;
    rt::State<bool> visible(false);
    ui::Offset offset;
    bool disposed = false;
    ComposeUiTest rule(WithDensity(density));
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        AnimatedVisibility(visible.Get(), TestModifier(Modifier{}, &measured), [&] {
            Box(OnGloballyPositioned(RequiredSize(Modifier{}, Dp(100), Dp(100)), [&](const LayoutCoordinates& co) { offset = co.PositionInRoot(); }),
                Alignment::TopStart(), false, [&] { OnDispose(&disposed); });
        },
        SlideIn([](IntSize s) { return IntOffset{ s.width / 4, -s.height / 2 }; }, anim::Tween(160, 0, anim::LinearOutSlowIn())),
        SlideOut([](IntSize s) { return IntOffset{ -s.width / 10, s.height / 5 }; }, anim::Tween(160, 0, anim::FastOutSlowIn())));
    });
    const float startX = density * 100 / 4, startY = -density * 100 / 2, fullSize = density * 100;
    const auto enterCheck = [&] {
        for (int i = 0; i <= 160; i += FrameDuration) {
            const float fraction = anim::LinearOutSlowIn().Transform(float(i) / 160);
            CHECK(Near(fullSize, float(measured.width), 2));
            CHECK(Near(fullSize, float(measured.height), 2));
            CHECK(Near(Lerp(startX, 0, fraction), offset.x, 2));
            CHECK(Near(Lerp(startY, 0, fraction), offset.y, 2));
            rule.MainClock().AdvanceTimeBy(FrameDuration);
            rule.WaitForIdle();
        }
    };
    rule.RunOnIdle([&] { visible.Set(true); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(!disposed);
    enterCheck();
    rule.RunOnIdle([&] { visible.Set(false); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    const float endX = -density * 100 / 10, endY = density * 100 / 5;
    for (int i = 0; i <= 160; i += FrameDuration) {
        const float fraction = anim::FastOutSlowIn().Transform(float(i) / 160);
        CHECK(Near(fullSize, float(measured.width), 2));
        CHECK(Near(fullSize, float(measured.height), 2));
        CHECK(Near(Lerp(0, endX, fraction), offset.x, 2));
        CHECK(Near(Lerp(0, endY, fraction), offset.y, 2));
        rule.MainClock().AdvanceTimeBy(FrameDuration);
        rule.WaitForIdle();
    }
    rule.MainClock().autoAdvance = true;
    rule.WaitUntil([&] { return disposed; });
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { visible.Set(true); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    enterCheck();
}

// The animations leave with the content: shown again it starts at the enter's values, not at the
// exit's.
TEST(AnimatedVisibilityEntersAgainFromTheEntersOwnValues) {
    rt::State<bool> visible(false);
    Transition<EnterExitState>* scope = nullptr;
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    const auto spec = anim::Tween(160, 0, anim::Linear());
    rule.SetContent([&] {
        AnimatedVisibility(visible.Get(), Modifier{}, [&] {
            scope = rt::Composition::Current()->Read(LocalAnimatedVisibilityScope)->transition;
            Box(RequiredSize(Modifier{}, Dp(100), Dp(100)));
        }, FadeIn(spec, 0.2f) + ScaleIn(spec, 0.2f), FadeOut(spec, 0.6f) + ScaleOut(spec, 0.6f));
    });
    for (int round = 0; round < 2; ++round) {
        visible.Set(true);
        rule.MainClock().AdvanceTimeByFrame();
        rule.MainClock().AdvanceTimeByFrame();
        rule.MainClock().AdvanceTimeBy(80);
        rule.WaitForIdle();
        for (const char* label : { "Built-in alpha", "Built-in scale" })
            CHECK(Near(0.6f, Find(*scope, label)->ValueAs<float>(), 0.01f));
        rule.MainClock().AdvanceTimeBy(400);
        visible.Set(false);
        rule.MainClock().AdvanceTimeBy(400);
        rule.WaitForIdle();
    }
}

TEST(AnimatedVisibilityContentSizeChange) {
    rt::State<float> size(40);
    Measured measured;
    rt::State<bool> visible(true);
    ComposeUiTest rule;
    rule.SetContent([&] {
        AnimatedVisibility(visible.Get(), TestModifier(Modifier{}, &measured), [&] { Box(SizeMod(Modifier{}, Dp(size.Get()), Dp(size.Get()))); });
    });
    rule.RunOnIdle([&] {
        CHECK_EQ(measured.height, 40);
        CHECK_EQ(measured.width, 40);
        size.Set(60);
    });
    rule.RunOnIdle([&] {
        CHECK_EQ(measured.height, 60);
        CHECK_EQ(measured.width, 60);
    });
    rule.RunOnIdle([&] { visible.Set(false); });
    rule.RunOnIdle([&] { visible.Set(true); });
    rule.RunOnIdle([&] {
        CHECK_EQ(measured.height, 60);
        CHECK_EQ(measured.width, 60);
        size.Set(30);
    });
    rule.RunOnIdle([&] {
        CHECK_EQ(measured.height, 30);
        CHECK_EQ(measured.width, 30);
    });
}

namespace {
    // animateVisibilityFadeTest / ScaleTest: each frame of the enter and the exit follows its
    // tween's easing over the play time.
    rt::Task<> FollowEnterExit(Transition<EnterExitState>* enterExit, std::string label, float* value, anim::Easing easing, anim::Easing easingOut) {
        for (;;) {
            co_await rt::NextFrame{};
            bool exit;
            if (!Find(*enterExit, label)) { CHECK(!"the animation is composed through the frame it ends in"); break; }
            if (enterExit->TargetState() == EnterExitState::Visible) {
                *value = Find(*enterExit, label)->ValueAs<float>();
                const float fraction = float(enterExit->PlayTimeNanos() / 1'000'000) / 500.0f;
                if (enterExit->CurrentState() != EnterExitState::Visible) {
                    CHECK(Near(easing.Transform(fraction), *value, 0.01f));
                    exit = false;
                } else {
                    // currentState == targetState resets the play time: the visible value.
                    CHECK_EQ(*value, 1.0f);
                    exit = true;
                }
            } else if (enterExit->TargetState() == EnterExitState::PostExit) {
                *value = Find(*enterExit, label)->ValueAs<float>();
                const float fraction = float(enterExit->PlayTimeNanos() / 1'000'000) / 300.0f;
                if (enterExit->CurrentState() != EnterExitState::PostExit) {
                    CHECK(Near(1 - easingOut.Transform(fraction), *value, 0.01f));
                    exit = false;
                } else {
                    CHECK_EQ(*value, 0.0f);
                    exit = true;
                }
            } else {
                exit = enterExit->CurrentState() == enterExit->TargetState();
            }
            if (exit) break;
        }
    }
    void EnterExitFollowsEasing(bool scale) {
        rt::State<bool> visible(false);
        const anim::Easing easing = anim::FastOutLinearIn(), easingOut = anim::FastOutSlowIn();
        float value = 0;
        ComposeUiTest rule;
        rule.SetContent([&] {
            AnimatedVisibility(visible.Get(), Modifier{}, [&] {
                Box(Background(SizeMod(Modifier{}, Dp(20), Dp(20)), Color::White()));
                auto* enterExit = &ScopeTransition();
                rt::Composition::Current()->LaunchedEffect(rt::Keys(visible.Get()), [&, enterExit] {
                    return FollowEnterExit(enterExit, scale ? "scale" : "alpha", &value, easing, easingOut);
                });
            },
            scale ? ScaleIn(anim::Tween(500, 0, easing)) : FadeIn(anim::Tween(500, 0, easing)),
            scale ? ScaleOut(anim::Tween(300, 0, easingOut)) : FadeOut(anim::Tween(300, 0, easingOut)));
        });
        rule.RunOnIdle([&] { visible.Set(true); });
        rule.RunOnIdle([&] {
            CHECK_EQ(value, 1.0f);   // the enter finished
            visible.Set(false);
        });
        rule.RunOnIdle([&] { CHECK_EQ(value, 0.0f); });   // the exit finished
    }
}

TEST(AnimatedVisibilityFade) { EnterExitFollowsEasing(false); }
TEST(AnimatedVisibilityScale) { EnterExitFollowsEasing(true); }

TEST(AnimatedVisibilityScaleInAndOutDefaultVisibilityThreshold) {
    CHECK(anim::SpringVisibilityThreshold(ScaleIn().config.scale->spec) == std::optional<float>(0.002f));
    CHECK(anim::SpringVisibilityThreshold(ScaleOut().config.scale->spec) == std::optional<float>(0.002f));
}

TEST(AnimatedVisibilityEnterNoneExitNone) {
    Measured measured;
    MutableTransitionState<bool> visible(false);
    bool disposed = false;
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        AnimatedVisibility(visible, TestModifier(Modifier{}, &measured), [&] {
            Box(RequiredSize(Modifier{}, Dp(100), Dp(100)), Alignment::TopStart(), false, [&] { OnDispose(&disposed); });
        }, EnterTransition::None(), ExitTransition::None());
    });
    rule.RunOnIdle([&] {
        CHECK_EQ(measured.width, 0);
        CHECK_EQ(measured.height, 0);
        visible.SetTargetState(true);
    });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    rule.RunOnIdle([&] {
        CHECK_EQ(measured.width, 100);
        CHECK_EQ(measured.height, 100);
        CHECK(!disposed);
        visible.SetTargetState(false);
    });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    rule.RunOnIdle([&] { CHECK(disposed); });
}

namespace { enum class TestState { State1, State2, State3 }; }

TEST(AnimatedVisibilityTransitionExtension) {
    Measured measured;
    rt::State<TestState> testState(TestState::State1);
    TestState currentState = TestState::State1;
    bool disposed = false;
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        auto& transition = UpdateTransition(testState.Get());
        currentState = transition.CurrentState();
        // Only visible in State2. LinearEasing: the target size is not reached before the end.
        AnimatedVisibility<TestState>(transition, [](const TestState& s) { return s == TestState::State2; }, TestTag(TestModifier(Modifier{}, &measured), "content"), [&] {
            Box(RequiredSize(Modifier{}, Dp(100), Dp(100)), Alignment::TopStart(), false, [&] { OnDispose(&disposed); });
        }, ExpandIn(anim::Tween(100, 0, anim::Linear())), ShrinkOut(anim::Tween(100, 0, anim::Linear())));
    });
    rule.RunOnIdle([&] {
        CHECK_EQ(measured.width, 0);
        CHECK_EQ(measured.height, 0);
        testState.Set(TestState::State2);
    });
    for (int guard = 0; currentState != TestState::State2 && guard < 100; ++guard) {
        CHECK(measured.width < 100);
        rule.MainClock().AdvanceTimeByFrame();
    }
    rule.RunOnIdle([&] {
        CHECK_EQ(measured.width, 100);
        CHECK_EQ(measured.height, 100);
        testState.Set(TestState::State3);
    });
    for (int guard = 0; currentState != TestState::State3 && guard < 100; ++guard) {
        CHECK(measured.width > 0);
        rule.OnNodeWithTag("content").AssertExists();
        CHECK(!disposed);
        rule.MainClock().AdvanceTimeByFrame();
    }
    // The hide animation removes the content instead of measuring it at size 0.
    rule.OnNodeWithTag("content").AssertDoesNotExist();
    rule.RunOnIdle([&] { CHECK(disposed); });
}

TEST(AnimatedVisibilitySeeking) {
    const auto spec = [] { return anim::Tween(200, 0, anim::Linear()); };
    Transition<bool>* rootTransition = nullptr;
    Measured measured;
    ui::Offset offset;
    ComposeUiTest rule;   // density 1
    rule.SetContent([&] {
        auto& t = UpdateTransition(false, rt::Key("root"), "test");
        rootTransition = &t;
        AnimatedVisibility<bool>(t, [](const bool& b) { return b; }, TestModifier(Modifier{}, &measured), [&] {
            Box(OnGloballyPositioned(SizeMod(Modifier{}, Dp(200), Dp(200)), [&](const LayoutCoordinates& co) { offset = co.PositionInRoot(); }));
        }, FadeIn(spec()) + SlideInVertically([](int) { return 200; }, spec()), ScaleOut(spec()) + ShrinkHorizontally(spec()));
    });
    rule.WaitForIdle();
    auto& transition = *rootTransition;
    for (int playTimeMs = 0;; playTimeMs += 20) {
        // Seeking the enter: alpha and the slide.
        transition.SetPlaytimeAfterInitialAndTargetStateEstablished(false, true, playTimeMs * 1'000'000LL);
        rule.WaitForIdle();
        CHECK_EQ(transition.TotalDurationNanos(), 200'000'000LL);
        const float alpha = Find(transition, "alpha")->ValueAs<float>();
        if (playTimeMs * 1'000'000LL > transition.TotalDurationNanos()) {
            CHECK_EQ(alpha, 1.0f);
            CHECK_EQ(offset.y, 0.0f);
            break;
        }
        CHECK(Near(float(playTimeMs) / 200, alpha, 0.01f));
        CHECK(Near(float(200 - playTimeMs), offset.y, 0.5f));
    }
    for (int playTimeMs = 0;; playTimeMs += 20) {
        // Seeking the exit: the scale and the shrink.
        transition.SetPlaytimeAfterInitialAndTargetStateEstablished(true, false, playTimeMs * 1'000'000LL);
        rule.WaitForIdle();
        CHECK_EQ(transition.TotalDurationNanos(), 200'000'000LL);
        const float scale = Find(transition, "scale")->ValueAs<float>();
        if (playTimeMs * 1'000'000LL > transition.TotalDurationNanos()) {
            CHECK_EQ(scale, 0.0f);
            CHECK_EQ(measured.width, 0);
            CHECK_EQ(measured.height, 200);
            break;
        }
        CHECK(Near(1 - float(playTimeMs) / 200, scale, 0.01f));
        CHECK_EQ(measured.width, 200 - playTimeMs);
        CHECK_EQ(measured.height, 200);
    }
}

TEST(AnimatedVisibilityInLookaheadScope) {
    std::vector<IntSize> lookaheadSizes;
    rt::State<bool> visible(true);
    ComposeUiTest rule;
    rule.SetContent([&] {
        foundation::LookaheadScope([&](ui::LookaheadScope&) {
            Box(LayoutMod(Modifier{}, [&](MeasureScope& s, Measurable& measurable, const Constraints& c) {
                Placeable& p = measurable.Measure(c);
                if (s.IsLookingAhead()) lookaheadSizes.push_back(IntSize{ p.Width(), p.Height() });
                Placeable* pp = &p;
                return s.Layout(p.Width(), p.Height(), [pp](PlacementScope& place) { place.Place(*pp, 0, 0); });
            }), Alignment::TopStart(), false, [&] {
                AnimatedVisibility(visible.Get(), Modifier{}, [] { Box(SizeMod(Modifier{}, Dp(200), Dp(100))); });
            });
        });
    });
    rule.RunOnIdle([&] {
        CHECK(visible.Peek());
        CHECK(!lookaheadSizes.empty());
        for (const IntSize& s : lookaheadSizes) CHECK(s == (IntSize{ 200, 100 }));
        lookaheadSizes.clear();
        visible.Set(!visible.Peek());
    });
    rule.RunOnIdle([&] {
        CHECK(!visible.Peek());
        CHECK(!lookaheadSizes.empty());
        for (const IntSize& s : lookaheadSizes) CHECK(s == (IntSize{ 0, 0 }));
        lookaheadSizes.clear();
    });
}

TEST(AnimatedVisibilityInterruptedExitUsesInterruptionSpecOfEnterTransition) {
    rt::State<bool> visible(true);
    float offset = NAN;
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        const auto full = [](int width) { return -width; };
        const auto slow = anim::Tween(1000, 0, anim::Linear());
        const auto fast = anim::Tween(100, 0, anim::Linear());
        AnimatedVisibility(visible.Get(), {}, [&] {
            Box(OnGloballyPositioned(SizeMod({}, Dp(200), Dp(200)), [&](const LayoutCoordinates& c) { offset = c.PositionInRoot().x; }));
        }, SlideInHorizontally(full, anim::InterruptionAware(slow, fast)), SlideOutHorizontally(full, slow));
    });
    rule.MainClock().AdvanceTimeByFrame();
    CHECK_NEAR(offset, 0, .5f);
    auto advance = [&](int ms) {
        rule.MainClock().AdvanceTimeByFrame();
        rule.MainClock().AdvanceTimeByFrame();
        rule.MainClock().AdvanceTimeBy(ms);
        rule.WaitForIdle();
    };
    visible.Set(false);
    advance(500);
    CHECK(offset < -50);
    visible.Set(true);
    advance(150);
    CHECK_NEAR(offset, 0, .5f);
}

TEST(AnimatedVisibilityInterruptedExitUsesCorrectTransition) {
    rt::State<bool> visible(false);
    const int duration = 16 * 20;   // 20 frames
    const auto animation = [&] { return anim::Tween(duration, 0, anim::Linear()); };
    const int enterDistance = 180, undesiredExitDistance = -200, expectedExitDistance = 200;
    IntOffset boxPosition;
    ComposeUiTest rule;
    rule.SetContent([&] {
        const bool v = visible.Get();
        AnimatedVisibility(v, Modifier{}, [&] {
            Box(OnGloballyPositioned(Background(RequiredSize(Modifier{}, Dp(100), Dp(100)), Color::Red()), [&](const LayoutCoordinates& co) {
                const ui::Offset p = co.PositionInRoot();
                boxPosition = IntOffset{ int(std::lround(p.x)), int(std::lround(p.y)) };
            }));
        }, SlideInHorizontally([=](int) { return enterDistance; }, animation()),
           // Only the second one should apply.
           v ? SlideOutHorizontally([=](int) { return undesiredExitDistance; }, animation())
             : SlideOutHorizontally([=](int) { return expectedExitDistance; }, animation()));
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { visible.Set(true); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    // Half way, then interrupted.
    rule.MainClock().AdvanceTimeBy(duration / 2);
    rule.RunOnIdle([&] {
        CHECK(boxPosition == (IntOffset{ enterDistance / 2, 0 }));
        visible.Set(false);
    });
    const IntOffset positionAtInterruption = boxPosition;
    // A few frames (the spring keeps its leftward momentum at first).
    for (int i = 0; i < 3; ++i) {
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
    }
    CHECK_EQ(boxPosition.y, 0);
    CHECK(boxPosition.x > positionAtInterruption.x);
}

namespace {
    // The content reads the veil's colour as it composes (it is a State).
    void ReadVeil(Color* veilColor, bool* hasVeil = nullptr) {
        auto veil = Find(ScopeTransition(), "veil");
        if (hasVeil) *hasVeil = veil.has_value();
        if (veil) *veilColor = veil->ValueAs<Color>();
    }
    void CheckColor(Color expected, Color actual, float tolerance = 0.02f) {
        CHECK(Near(Red(expected), Red(actual), tolerance));
        CHECK(Near(Green(expected), Green(actual), tolerance));
        CHECK(Near(Blue(expected), Blue(actual), tolerance));
        CHECK(Near(expected.Alpha(), actual.Alpha(), tolerance));
    }
    Color LerpColor(Color a, Color b, float f) {
        // androidx.compose.ui.graphics.lerp: in Oklab.
        const auto la = ui::ToOklab(a), lb = ui::ToOklab(b);
        return ui::FromOklab({ Lerp(la[0], lb[0], f), Lerp(la[1], lb[1], f), Lerp(la[2], lb[2], f), Lerp(la[3], lb[3], f) });
    }
}

TEST(AnimatedVisibilitySlideAndVeil) {
    Measured measured;
    rt::State<bool> visible(true);
    Color veilColor = Color::Transparent();
    const Color targetColor = Color::Red();
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        AnimatedVisibility(visible.Get(), TestModifier(Modifier{}, &measured), [&] {
            Box(RequiredSize(Modifier{}, Dp(100), Dp(100)), Alignment::TopStart(), false, [&] { ReadVeil(&veilColor); });
        }, EnterTransition::None(), VeilOut(anim::Tween(160, 0, anim::FastOutSlowIn()), targetColor));
    });
    rule.RunOnIdle([&] { visible.Set(false); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    for (int i = 0; i <= 160; i += FrameDuration) {
        const float fraction = anim::FastOutSlowIn().Transform(float(i) / 160);
        CheckColor(LerpColor(targetColor.WithAlpha(0), targetColor, fraction), veilColor);
        rule.MainClock().AdvanceTimeBy(FrameDuration);
        rule.WaitForIdle();
    }
}

TEST(AnimatedVisibilityVeilInterruptionEnterToExit) {
    rt::State<bool> visible(false);
    Color veilColor = Color::Transparent();
    const Color enterColor = Color::Red(), exitColor = Color::Blue();
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        AnimatedVisibility(visible.Get(), Modifier{}, [&] {
            Box(RequiredSize(Modifier{}, Dp(100), Dp(100)), Alignment::TopStart(), false, [&] { ReadVeil(&veilColor); });
        }, UnveilIn(anim::Tween(160, 0, anim::Linear()), enterColor), VeilOut(anim::Tween(160, 0, anim::Linear()), exitColor));
    });
    rule.RunOnIdle([&] { visible.Set(true); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    // Interrupt the enter midway.
    rule.MainClock().AdvanceTimeBy(80);
    rule.WaitForIdle();
    const Color expectedInterruptedColor = enterColor.WithAlpha(0.5f);
    const Color interruptedColor = veilColor;
    CheckColor(expectedInterruptedColor, interruptedColor);
    rule.RunOnIdle([&] { visible.Set(false); });
    for (int i = 0; i < 3; ++i) {
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
    }
    // From red towards blue, alpha rising again.
    CHECK(Red(veilColor) < Red(interruptedColor));
    CHECK(Near(Green(expectedInterruptedColor), 0, 0.02f));
    CHECK(Blue(veilColor) > Blue(interruptedColor));
    CHECK(veilColor.Alpha() > interruptedColor.Alpha());
}

TEST(AnimatedVisibilityVeilInterruptionRemoveVeil) {
    rt::State<bool> visible(false);
    Color veilColor = Color::Transparent();
    const Color enterColor = Color::Red(), exitColor = Color::Blue();
    rt::State<EnterTransition, rt::NeverEqual> enterTransition(UnveilIn(anim::Tween(160, 0, anim::Linear()), enterColor));
    rt::State<ExitTransition, rt::NeverEqual> exitTransition(VeilOut(anim::Tween(160, 0, anim::Linear()), exitColor));
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        AnimatedVisibility(visible.Get(), Modifier{}, [&] {
            Box(RequiredSize(Modifier{}, Dp(100), Dp(100)), Alignment::TopStart(), false, [&] { ReadVeil(&veilColor); });
        }, enterTransition.Get(), exitTransition.Get());
    });
    rule.RunOnIdle([&] { visible.Set(true); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(80);
    rule.WaitForIdle();
    const Color interruptedColor = veilColor;
    const Color expectedInterruptedColor = enterColor.WithAlpha(0.5f);
    CheckColor(expectedInterruptedColor, interruptedColor);
    // Remove the veil.
    exitTransition.Set(ExitTransition::None());
    enterTransition.Set(EnterTransition::None());
    for (int i = 0; i < 3; ++i) {
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
    }
    // The animation carries on (alpha falling) without the veil in the transition.
    CHECK(Near(Red(expectedInterruptedColor), Red(veilColor), 0.02f));
    CHECK(Near(Green(expectedInterruptedColor), Green(veilColor), 0.02f));
    CHECK(Near(Blue(expectedInterruptedColor), Blue(veilColor), 0.02f));
    CHECK(veilColor.Alpha() < interruptedColor.Alpha());
}

TEST(AnimatedVisibilityVeilNoInterruption) {
    rt::State<bool> visible(false);
    Color veilColor = Color::Transparent();
    bool disposed = false;
    const Color enterColor = Color::Red(), exitColor = Color::Blue();
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        AnimatedVisibility(visible.Get(), Modifier{}, [&] {
            Box(RequiredSize(Modifier{}, Dp(100), Dp(100)), Alignment::TopStart(), false, [&] {
                ReadVeil(&veilColor);
                OnDispose(&disposed);
            });
        }, UnveilIn(anim::Tween(160, 0, anim::Linear()), enterColor), VeilOut(anim::Tween(160, 0, anim::Linear()), exitColor));
    });
    rule.RunOnIdle([&] { visible.Set(true); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(160);
    rule.WaitForIdle();
    // No veil left after the enter.
    CHECK(Near(0, veilColor.Alpha(), 0.02f));
    CHECK(Near(Red(enterColor), Red(veilColor), 0.02f));
    CHECK(Near(Green(enterColor), Green(veilColor), 0.02f));
    CHECK(Near(Blue(enterColor), Blue(veilColor), 0.02f));
    rule.RunOnIdle([&] { visible.Set(false); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(160);
    rule.WaitForIdle();
    CHECK(Near(Red(exitColor), Red(veilColor), 0.02f));
    CHECK(Near(Green(exitColor), Green(veilColor), 0.02f));
    CHECK(Near(Blue(exitColor), Blue(veilColor), 0.02f));
    // Removed and disposed, so the final alpha is not seen.
    CHECK(exitColor.Alpha() > 0);
    CHECK(disposed);
}

TEST(AnimatedVisibilityDirectionChangeResetsAccumulatedTransitions) {
    rt::State<bool> visible(true);
    Color veilColor = Color::Transparent();
    bool hasVeilAnimation = false;
    const Color exitColor = Color::Blue();
    rt::State<EnterTransition, rt::NeverEqual> enterTransition(EnterTransition::None());
    rt::State<ExitTransition, rt::NeverEqual> exitTransition(VeilOut(anim::Tween(160, 0, anim::Linear()), exitColor));
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        AnimatedVisibility(visible.Get(), Modifier{}, [&] {
            Box(RequiredSize(Modifier{}, Dp(100), Dp(100)), Alignment::TopStart(), false, [&] { ReadVeil(&veilColor, &hasVeilAnimation); });
        }, enterTransition.Get(), exitTransition.Get());
    });
    // Exiting.
    rule.RunOnIdle([&] { visible.Set(false); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(80);
    rule.WaitForIdle();
    // Back to entering.
    rule.RunOnIdle([&] { visible.Set(true); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(40);
    rule.WaitForIdle();
    // An exit without a veil, then exiting again.
    rule.RunOnIdle([&] { exitTransition.Set(FadeOut()); });
    rule.RunOnIdle([&] { visible.Set(false); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(80);
    rule.WaitForIdle();
    // The veil animation stays to animate out smoothly.
    CHECK(hasVeilAnimation);
    const Color colorBeforeNewExit = veilColor;
    rule.MainClock().AdvanceTimeBy(80);
    rule.WaitForIdle();
    CHECK(veilColor.Alpha() < colorBeforeNewExit.Alpha());
}

TEST(AnimatedVisibilityAnimationSettleExactTime) {
    rt::State<bool> startAnimation(false);
    bool isContentPresent = false;
    ComposeUiTest rule;
    rule.SetContent([&] {
        auto& transitionState = rt::Composition::Current()->RememberNew<MutableTransitionState<bool>>({}, {}, true);
        transitionState.SetTargetState(!startAnimation.Get());
        AnimatedVisibility(transitionState, Modifier{}, [&] {
            rt::Composition::Current()->DisposableEffect({}, [&] {
                isContentPresent = true;
                return kiln::Function<void()>([&] { isContentPresent = false; });
            });
        }, EnterTransition::None(), ExitTransition::None());
    });
    CHECK(isContentPresent);
    startAnimation.Set(true);
    // The animation ends exactly after one frame (exclusive): a frame and a millisecond more
    // remove the content.
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(1);
    CHECK(!isContentPresent);
}

// Two from one line, without keys: while one is gone, the other keeps its content when it comes back.
TEST(AnimatedVisibilityInALoopKeepsItsOwnContent) {
    rt::State<int> shown(0);
    int made[2]{}, held[2]{};
    ComposeUiTest rule;
    rule.SetContent([&] {
        for (int i = 0; i < 2; ++i)
            AnimatedVisibility(shown.Get() == i, Modifier{}, [&, i] {
                held[i] = rt::Composition::Current()->Remember<int>([&] { return 10 * i + ++made[i]; });
                Box(SizeMod(Modifier{}, Dp(10), Dp(10)));
            });
    });
    for (int round = 1; round < 4; ++round) {
        shown.Set(1);
        rule.WaitForIdle();
        CHECK_EQ(held[1], 10 + round);
        shown.Set(0);
        rule.MainClock().autoAdvance = false;
        rule.MainClock().AdvanceTimeByFrame();
        rule.MainClock().AdvanceTimeByFrame();
        CHECK_EQ(held[0], round + 1);   // made anew
        CHECK_EQ(held[1], 10 + round);  // on its way out, and still its own
        CHECK_EQ(made[1], round);
        rule.MainClock().autoAdvance = true;
        rule.WaitForIdle();
    }
}
