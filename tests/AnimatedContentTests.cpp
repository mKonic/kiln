// compose animation's AnimatedContentTest (androidDeviceTest), ported on ComposeUiTest.
// kiln's AnimatedContent runs over a Transition<std::uint64_t> of state values (1 = true,
// 0 = false where upstream uses Boolean). Its slides run as progress values, so the slide case
// checks where the contents are placed; the size transform runs on the container's own
// animation. For retention tests the payload lives in the keyed content slot.
#include "Check.h"

#include "kiln/test/ComposeUiTest.h"
#include "kiln/animation/Easing.h"
#include "kiln/animation/Spec.h"
#include "kiln/foundation/AnimateBounds.h"
#include "kiln/foundation/AnimatedVisibility.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Gestures.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/foundation/Transition.h"
#include "kiln/material3/Scaffold.h"
#include "kiln/material3/TabRow.h"
#include "kiln/material3/Text.h"
#include "kiln/runtime/Saveable.h"

#include <cmath>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::test;
using ui::Color;
using ui::Dp;
using ui::Modifier;

namespace {
    using Scope = AnimatedContentTransitionScope;
    struct Measured { int width = 0, height = 0; std::optional<IntSize> lookaheadSize; };
    Modifier TestModifier(Modifier m, Measured* out) {
        return LayoutMod(std::move(m), [out](MeasureScope& s, Measurable& measurable, const Constraints& c) {
            Placeable& p = measurable.Measure(c);
            if (s.IsLookingAhead()) out->lookaheadSize = IntSize{ p.Width(), p.Height() };
            else { out->width = p.Width(); out->height = p.Height(); }
            Placeable* pp = &p;
            return s.Layout(p.Width(), p.Height(), [pp](PlacementScope& place) { place.Place(*pp, 0, 0); });
        });
    }
    Modifier PositionedAt(Modifier m, ui::Offset* out) {
        return OnGloballyPositioned(std::move(m), [out](const LayoutCoordinates& co) { *out = co.PositionInRoot(); });
    }
    int PlayTimeMillis(const TransitionBase& t) { return int(t.PlayTimeNanos() / 1'000'000); }
    // `initial isTransitioningTo target`
    bool Is(const Scope& s, std::uint64_t initial, std::uint64_t target) { return s.initialState.value == initial && s.targetState.value == target; }
    void OnDispose(bool* flag) {
        rt::Composition::Current()->DisposableEffect({}, [flag] { return kiln::Function<void()>([flag] { *flag = true; }); });
    }
    Transition<EnterExitState>& ScopeTransition() { return *rt::Composition::Current()->Read(LocalAnimatedVisibilityScope)->transition; }
    IntOffset Rounded(ui::Offset o) { return { int(std::lround(o.x)), int(std::lround(o.y)) }; }
}

TEST(AnimatedContentPredictiveBackDuringForwardTransitionUsesUpdatedEnterAndExitSpecs) {
    SeekableTransitionState<std::uint64_t> state(0);
    rt::State<bool> forward(false), predictive(false);
    ui::Offset a{}, b{};
    Transition<EnterExitState>* transitions[2]{};
    ComposeUiTest rule;
    rule.SetContent([&] {
        auto& t = UpdateTransition(state);
        const bool back = predictive.Get();
        const auto target = std::uint64_t(forward.Get());
        rt::Composition::Current()->LaunchedEffect(rt::Keys(back, target), [&, back, target] {
            return [](auto* state, bool back, std::uint64_t target) -> rt::Task<> {
                if (back) co_await state->SeekTo(.9f, std::uint64_t(0));
                else if (state->CurrentState() != target) co_await state->AnimateTo(target);
            }(&state, back, target);
        });
        AnimatedContent(t, {}, [&](rt::Key k) {
            transitions[k.value] = &ScopeTransition();
            Box(PositionedAt(RequiredSize({}, Dp(200), Dp(200)), k.value ? &b : &a));
        }, [back](Scope& s) {
            const auto dir = back ? Scope::SlideDirection::End : Scope::SlideDirection::Start;
            auto spec = anim::Tween(back ? 500 : 1000, 0, anim::Linear());
            return TogetherWith(s.SlideIntoContainer(dir, spec), s.SlideOutOfContainer(dir, spec));
        });
    });
    CHECK_EQ(a.x, 0);
    rule.MainClock().autoAdvance = false;
    auto advance = [&](int ms) {
        rule.MainClock().AdvanceTimeByFrame();
        rule.MainClock().AdvanceTimeByFrame();
        rule.MainClock().AdvanceTimeBy(ms);
        rule.WaitForIdle();
    };
    forward.Set(true);
    advance(500);
    CHECK(state.CurrentState() == 0 && state.TargetState() == 1);
    CHECK(a.x < 0 && b.x > 0);
    const float mid = b.x;
    predictive.Set(true);
    advance(600);   // let the interrupted initial value animations settle
    CHECK(state.CurrentState() == 1 && state.TargetState() == 0);
    CHECK(b.x > mid && a.x < 0);
    for (int i = 0; i < 2; ++i) {
        CHECK(transitions[i] != nullptr);
        if (!transitions[i]) continue;
        const auto animations = transitions[i]->Animations();
        const auto slide = std::ranges::find_if(animations, [](auto a) { return a.Label().contains("slide"); });
        CHECK(slide != animations.end());
        if (slide != animations.end()) {
            CHECK_EQ(slide->DurationNanos(), 500'000'000);
            CHECK_EQ(slide->child->targetValue[0], i == 0 ? 0.f : 200.f);
        }
    }
}

TEST(AnimatedContentInterruptionAfterExitFinishedRecoversExitState) {
    // When an exit finishes and its content leaves, going back to it animates from where it
    // was instead of snapping.
    rt::State<std::uint64_t> target(1);
    std::optional<ui::Offset> offset1;
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        auto& t = UpdateTransition(target.Get());
        AnimatedContent(t, FillMax(Modifier{}, Axis::Both), [&](rt::Key state) {
            Box(OnGloballyPositioned(SizeMod(Modifier{}, Dp(100), Dp(100)), [&, state](const LayoutCoordinates& co) {
                if (state.value == 1) offset1 = co.PositionInRoot();
            }));
        }, [](Scope& s) {
            if (s.targetState.value == 2)   // 1 exits fast (100 ms) to -100, 2 enters slow (500 ms)
                return ContentTransform{ SlideInHorizontally([](int w) { return w; }, anim::Tween(500)),
                                         SlideOutHorizontally([](int w) { return -w; }, anim::Tween(100)) };
            return ContentTransform{ SlideInHorizontally([](int w) { return -w; }, anim::Tween(500)),
                                     SlideOutHorizontally([](int w) { return w; }, anim::Tween(100)) };
        });
    });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(offset1.has_value());
    CHECK_EQ(offset1->x, 0.0f);
    target.Set(2);
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    // 1's exit ends at 100 ms and its layout leaves; 2's enter runs on (500 ms).
    rule.MainClock().AdvanceTimeBy(150);
    rule.WaitForIdle();
    target.Set(1);
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(50);
    rule.WaitForIdle();
    // From -100 towards 0, not snapped to 0.
    CHECK(offset1->x < -10.0f);
}

TEST(AnimatedContentSizeTransform) {
    Measured measured;
    MutableTransitionState<std::uint64_t> transitionState(1);
    Transition<std::uint64_t>* transition = nullptr;
    ComposeUiTest rule;   // density 1
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        auto& t = UpdateTransition(transitionState);
        transition = &t;
        AnimatedContent(t, TestModifier(Modifier{}, &measured), [](rt::Key k) {
            Box(SizeMod(Modifier{}, Dp(k.value ? 40 : 200), Dp(k.value ? 40 : 200)));
        }, [](Scope& s) {
            if (Is(s, 1, 0))
                return Using(TogetherWith(FadeIn(), FadeOut()), SizeTransform{ true, [](IntSize initial, IntSize target) {
                    return anim::Keyframes(320, { { 160, { float(target.width), float(initial.height), 0, 0 } },
                                                  { 320, { float(target.width), float(target.height), 0, 0 } } });
                } });
            return Using(TogetherWith(FadeIn(), FadeOut()), SizeTransform{ true, [](IntSize, IntSize) { return anim::Tween(80, 0, anim::Linear()); } });
        });
    });
    rule.RunOnIdle([&] {
        CHECK_EQ(measured.height, 40);
        CHECK_EQ(measured.width, 40);
        transitionState.SetTargetState(0);
    });
    // To the full width in the first 160 ms, then the full height in the next 160.
    for (int guard = 0; transitionState.CurrentState() != transitionState.TargetState() && guard < 100; ++guard) {
        rule.RunOnIdle([&] {
            const int playTime = PlayTimeMillis(*transition);
            if (playTime <= 160) {
                CHECK_EQ(measured.width, playTime + 40);
                CHECK_EQ(measured.height, 40);
            } else {
                CHECK_EQ(measured.width, 200);
                CHECK_EQ(measured.height, playTime - 120);
            }
        });
        rule.MainClock().AdvanceTimeByFrame();
    }
    rule.RunOnIdle([&] {
        CHECK_EQ(measured.width, 200);
        CHECK_EQ(measured.height, 200);
        transitionState.SetTargetState(1);
    });
    // Back in 80 ms.
    for (int guard = 0; transitionState.CurrentState() != transitionState.TargetState() && guard < 100; ++guard) {
        rule.RunOnIdle([&] {
            const int playTime = PlayTimeMillis(*transition);
            if (playTime <= 80) {
                CHECK_EQ(measured.width, 200 - playTime * 2);
                CHECK_EQ(measured.height, 200 - playTime * 2);
            }
        });
        rule.MainClock().AdvanceTimeByFrame();
    }
}

TEST(AnimatedContentSizeTransformEmptyComposable) {
    Measured measured;
    MutableTransitionState<std::uint64_t> transitionState(1);
    Transition<std::uint64_t>* transition = nullptr;
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        auto& t = UpdateTransition(transitionState);
        transition = &t;
        AnimatedContent(t, TestModifier(Modifier{}, &measured), [](rt::Key k) {
            if (k.value) Box(SizeMod(Modifier{}, Dp(160), Dp(160)));
            // nothing for 0
        }, [](Scope&) {
            return Using(TogetherWith(EnterTransition::None(), ExitTransition::None()),
                         SizeTransform{ true, [](IntSize, IntSize) { return anim::Tween(160, 0, anim::Linear()); } });
        });
    });
    rule.RunOnIdle([&] {
        CHECK_EQ(measured.height, 160);
        CHECK_EQ(measured.width, 160);
        transitionState.SetTargetState(0);
    });
    for (int guard = 0; transitionState.CurrentState() != transitionState.TargetState() && guard < 100; ++guard) {
        rule.RunOnIdle([&] {
            CHECK_EQ(measured.width, 160 - PlayTimeMillis(*transition));
            CHECK_EQ(measured.height, 160 - PlayTimeMillis(*transition));
        });
        rule.MainClock().AdvanceTimeByFrame();
    }
    // Only the empty content now.
    rule.RunOnIdle([&] {
        CHECK_EQ(measured.width, 0);
        CHECK_EQ(measured.height, 0);
        transitionState.SetTargetState(1);
    });
    for (int guard = 0; transitionState.CurrentState() != transitionState.TargetState() && guard < 100; ++guard) {
        rule.RunOnIdle([&] {
            CHECK_EQ(measured.width, PlayTimeMillis(*transition));
            CHECK_EQ(measured.height, PlayTimeMillis(*transition));
        });
        rule.MainClock().AdvanceTimeByFrame();
    }
}

TEST(AnimatedContentContentAlignment) {
    const IntSize size1{ 80, 80 }, size2{ 160, 240 };
    Measured measured;
    ui::Offset offset1, offset2;
    Transition<std::uint64_t>* transition = nullptr;
    MutableTransitionState<std::uint64_t> transitionState(1);
    const std::vector<Alignment> alignments{ Alignment::TopStart(), Alignment::BottomStart(), Alignment::Center(), Alignment::BottomEnd(), Alignment::TopEnd() };
    rt::State<Alignment> contentAlignment(Alignment::TopStart());
    ComposeUiTest rule;
    rule.SetContent([&] {
        auto& t = UpdateTransition(transitionState);
        transition = &t;
        AnimatedContent(t, TestModifier(Modifier{}, &measured), [&](rt::Key k) {
            if (k.value) Box(SizeMod(PositionedAt(Modifier{}, &offset1), Dp(float(size1.width)), Dp(float(size1.height))));
            else Box(SizeMod(PositionedAt(Modifier{}, &offset2), Dp(float(size2.width)), Dp(float(size2.height))));
        }, [](Scope&) {
            return Using(TogetherWith(FadeIn(anim::Tween(80)), FadeOut(anim::Tween(80))),
                         SizeTransform{ true, [](IntSize, IntSize) { return anim::Tween(80, 0, anim::Linear()); } });
        }, contentAlignment.Get());
    });
    rule.MainClock().autoAdvance = false;
    for (const Alignment& alignment : alignments) {
        rule.RunOnIdle([&] {
            CHECK_EQ(measured.height, 80);
            CHECK_EQ(measured.width, 80);
            CHECK_EQ(transitionState.TargetState(), std::uint64_t(1));
            contentAlignment.Set(alignment);
        });
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        rule.RunOnIdle([&] { transitionState.SetTargetState(0); });
        for (int guard = 0; transitionState.CurrentState() != transitionState.TargetState() && guard < 100; ++guard) {
            rule.RunOnIdle([&] {
                const IntSize space{ measured.width, measured.height };
                const int playTime = PlayTimeMillis(*transition);
                if (playTime < 80) CHECK(alignment.Align(size1, space, ui::LayoutDirection::Ltr) == Rounded(offset1));   // gone at 80 ms
                if (playTime > 0) CHECK(alignment.Align(size2, space, ui::LayoutDirection::Ltr) == Rounded(offset2));
            });
            rule.MainClock().AdvanceTimeByFrame();
        }
        rule.RunOnIdle([&] {
            CHECK_EQ(measured.width, size2.width);
            CHECK_EQ(measured.height, size2.height);
            CHECK(offset2 == (ui::Offset{ 0, 0 }));   // the parent's size: no offset
            transitionState.SetTargetState(1);
        });
        for (int guard = 0; transitionState.CurrentState() != transitionState.TargetState() && guard < 100; ++guard) {
            rule.RunOnIdle([&] {
                const IntSize space{ measured.width, measured.height };
                const int playTime = PlayTimeMillis(*transition);
                if (playTime > 0) CHECK(alignment.Align(size1, space, ui::LayoutDirection::Ltr) == Rounded(offset1));
                if (playTime < 80) CHECK(alignment.Align(size2, space, ui::LayoutDirection::Ltr) == Rounded(offset2));
            });
            rule.MainClock().AdvanceTimeByFrame();
        }
        rule.RunOnIdle([&] {
            CHECK_EQ(measured.width, size1.width);
            CHECK_EQ(measured.height, size1.height);
            CHECK(offset1 == (ui::Offset{ 0, 0 }));
        });
    }
}

// DeferredAnimation: the slide begins where the container was then, however it grows meanwhile.
TEST(AnimatedContentSlidesInFromWhereTheContainerBegan) {
    rt::State<int> target(0);
    ui::Offset a{}, b{};
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        AnimatedContent(rt::Key(target.Get()), {}, [&](rt::Key k) {
            const bool second = k.value == rt::Key(1).value;
            Box(PositionedAt(RequiredSize({}, Dp(second ? 80 : 40), Dp(second ? 40 : 20)), second ? &b : &a));
        }, [](Scope& s) {
            const auto spec = anim::Tween(160, 0, anim::Linear());
            return TogetherWith(s.SlideIntoContainer(Scope::SlideDirection::Up, spec), s.SlideOutOfContainer(Scope::SlideDirection::Up, spec));
        });
    });
    target.Set(1);
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(64);
    rule.WaitForIdle();
    CHECK_EQ(b.y, 12.0f);   // 20 px below, two fifths of the way
}

TEST(AnimatedContentSlideInAndOutOfContainer) {
    MutableTransitionState<std::uint64_t> transitionState(1);
    // Linear, so the end values are not reached before the duration.
    const auto animSpec = anim::Tween(200, 0, anim::Linear());
    Transition<EnterExitState>* trueTransition = nullptr;
    Transition<EnterExitState>* falseTransition = nullptr;
    ui::Offset truePosition, falsePosition;
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        auto& root = UpdateTransition(transitionState);
        AnimatedContent(root, Modifier{}, [&](rt::Key k) {
            if (k.value) trueTransition = &ScopeTransition();
            else falseTransition = &ScopeTransition();
            Box(TestTag(PositionedAt(RequiredSize(Modifier{}, Dp(200), Dp(200)), k.value ? &truePosition : &falsePosition), k.value ? "true" : "false"));
        }, [animSpec](Scope& s) {
            using D = Scope::SlideDirection;
            if (Is(s, 1, 0)) return TogetherWith(s.SlideIntoContainer(D::Start, animSpec), s.SlideOutOfContainer(D::Start, animSpec));
            return TogetherWith(s.SlideIntoContainer(D::End, animSpec), s.SlideOutOfContainer(D::End, animSpec));
        });
    });
    transitionState.SetTargetState(0);
    // The composition makes the transition...
    rule.MainClock().AdvanceTimeByFrame();
    rule.OnNodeWithTag("true").AssertExists();
    rule.OnNodeWithTag("false").AssertExists();
    // ...and it starts a frame later.
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(trueTransition && falseTransition);
    CHECK_EQ(transitionState.CurrentState(), std::uint64_t(1));
    for (int guard = 0; transitionState.CurrentState() == 1 && guard < 100; ++guard) {
        // true leaves from 0 to -200; false enters from 200 to 0.
        CHECK(Rounded(truePosition) == (IntOffset{ -PlayTimeMillis(*trueTransition), 0 }));
        CHECK(Rounded(falsePosition) == (IntOffset{ 200 - PlayTimeMillis(*falseTransition), 0 }));
        rule.MainClock().AdvanceTimeByFrame();
    }
    // The hidden content leaves the composition.
    rule.OnNodeWithTag("true").AssertDoesNotExist();
    transitionState.SetTargetState(1);
    rule.MainClock().AdvanceTimeByFrame();
    rule.OnNodeWithTag("true").AssertExists();
    rule.OnNodeWithTag("false").AssertExists();
    rule.MainClock().AdvanceTimeByFrame();
    CHECK_EQ(transitionState.CurrentState(), std::uint64_t(0));
    for (int guard = 0; transitionState.CurrentState() == 0 && guard < 100; ++guard) {
        // true enters from -200 to 0; false leaves from 0 to 200.
        CHECK(Rounded(truePosition) == (IntOffset{ PlayTimeMillis(*trueTransition) - 200, 0 }));
        CHECK(Rounded(falsePosition) == (IntOffset{ PlayTimeMillis(*falseTransition), 0 }));
        rule.MainClock().AdvanceTimeByFrame();
    }
    rule.OnNodeWithTag("false").AssertDoesNotExist();
}

TEST(AnimatedContentCleanupDropsOldSizesForReusedContentKey) {
    rt::State<std::uint64_t> state(0);
    std::shared_ptr<Scope::Sizes> sizes;
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        auto& t = UpdateTransition(state.Get());
        AnimatedContent(t, {}, [](rt::Key) { Box(RequiredSize({}, Dp(200), Dp(200))); }, [&](Scope& scope) {
            sizes = scope.sizes;
            return TogetherWith(FadeIn(), FadeOut());
        }, Alignment::TopStart(), {}, [](std::uint64_t) { return 0u; });
    });
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(sizes && sizes->targetSizes.size() == 1);
    for (int i = 1; i <= 5; ++i) {
        state.Set(i);
        rule.MainClock().AdvanceTimeByFrame();
        CHECK(sizes && sizes->targetSizes.contains(i));
        CHECK(sizes && sizes->targetSizes.size() <= 2);
    }
}

TEST(AnimatedContentAndCrossfadeReleasePreviousStatePayloads) {
    enum class Host { Plain, Animated, Crossfade };
    for (auto host : { Host::Plain, Host::Animated, Host::Crossfade }) {
        std::weak_ptr<int> payloads[5];
        rt::State<std::uint64_t> state(0);
        ComposeUiTest rule;
        rule.SetContent([&] {
            auto content = [&](rt::Key k) {
                auto& payload = rt::Composition::Current()->Remember<std::shared_ptr<int>>([&] {
                    return std::make_shared<int>(int(k.value));
                }, rt::Keys(k.value));
                payloads[k.value] = payload;
                Box(RequiredSize({}, Dp(100), Dp(100)));
            };
            auto& t = UpdateTransition(state.Get());
            if (host == Host::Animated) AnimatedContent(t, {}, content);
            else if (host == Host::Crossfade) Crossfade(t, {}, content);
            else { rt::Key key; key.value = state.Get(); content(key); }
        });
        for (int i = 1; i < 5; ++i) {
            CHECK(!payloads[i - 1].expired());
            state.Set(i);
            rule.WaitForIdle();
            CHECK(payloads[i - 1].expired());
            CHECK(!payloads[i].expired());
        }
    }
}

TEST(AnimatedContentWithContentKey) {
    rt::State<std::uint64_t> targetState(1);
    std::optional<ui::Offset> actualIncomingPosition, actualOutgoingPosition, targetPosition;
    ComposeUiTest rule;
    rule.SetContent([&] {
        auto& t = UpdateTransition(targetState.Get());
        AnimatedContent(t, OnGloballyPositioned(Modifier{}, [&](const LayoutCoordinates& co) { targetPosition = co.PositionInRoot(); }), [&](rt::Key target) {
            Box(OnGloballyPositioned(RequiredSize(Modifier{}, Dp(200), Dp(200)), [&, target](const LayoutCoordinates& co) {
                if (target.value == targetState.Peek()) actualIncomingPosition = co.PositionInRoot();
                else actualOutgoingPosition = co.PositionInRoot();
            }));
        }, [](Scope&) {
            return TogetherWith(SlideInHorizontally([](int) { return -200; }),
                                SlideOutHorizontally([](int) { return 200; }, anim::Snap()) + FadeOut(anim::Tween(200)));
        }, Alignment::TopStart(), {}, [](std::uint64_t s) -> std::uint64_t { return s > 3; });
    });
    rule.WaitForIdle();
    rule.RunOnIdle([&] {
        for (int i = 0; i < 3; ++i) {
            // No animation until the key changes.
            CHECK(targetPosition == actualIncomingPosition);
            CHECK(actualIncomingPosition.has_value());
            CHECK(!actualOutgoingPosition.has_value());
            targetState.Set(targetState.Peek() + 1);
            rule.WaitForIdle();
        }
    });
    rule.RunOnIdle([&] {
        // 3 -> 4 changed the key: it animated.
        CHECK(targetPosition == actualIncomingPosition);
        CHECK(actualIncomingPosition.has_value());
        CHECK(actualOutgoingPosition.has_value() && targetPosition.has_value());
        if (actualOutgoingPosition && targetPosition) CHECK(*actualOutgoingPosition == (ui::Offset{ targetPosition->x + 200, targetPosition->y }));
    });
}

TEST(AnimatedContentWithSubcomposition) {
    // Tabs whose lookahead measurements are invalidated right before placement.
    rt::State<std::uint64_t> target(1);
    ComposeUiTest rule;
    rule.SetContent([&] {
        auto& t = UpdateTransition(target.Get());
        AnimatedContent(t, Modifier{}, [](rt::Key k) {
            if (k.value) {
                material3::ScaffoldOptions options;
                options.topBar = [] {};
                options.floatingActionButton = [] {};
                material3::Scaffold(TestTag(FillMax(Modifier{}, Axis::Both), ""), options, [](const PaddingValues&) {
                    material3::SecondaryTabRow(0, Modifier{}, {}, [] {
                        for (int i = 0; i < 15; ++i) material3::Text(std::to_string(i), Width(Modifier{}, Dp(100)));
                    });
                });
                Box(Background(FillMax(Modifier{}, Axis::Both), Color::Blue()), Alignment::TopStart(), false, [] { material3::Text("test"); });
            } else {
                Box(SizeMod(Modifier{}, Dp(200), Dp(200)));
            }
        });
    });
    rule.RunOnIdle([&] { target.Set(!target.Peek()); });
    rule.WaitForIdle();
    rule.RunOnIdle([&] { target.Set(!target.Peek()); });
    rule.WaitForIdle();
}

TEST(AnimatedContentWithKeys) {
    rt::State<std::uint64_t> targetState(1);
    std::vector<int> list;
    std::vector<std::string> failures;
    ComposeUiTest rule;
    rule.SetContent([&] {
        auto& c = *rt::Composition::Current();
        auto& transition = UpdateTransition(targetState.Get());
        auto& holder = rt::RememberSaveableStateHolder();
        AnimatedContent(transition, Modifier{}, [&](rt::Key k) {
            if (k.value <= 2) {
                rt::SaveableStateProvider(holder, "11", [&] {
                    auto& count = rt::RememberSaveable<int>([] { return 0; });
                    int* cp = &count;
                    rt::Composition::Current()->LaunchedEffect({}, [&list, cp]() -> rt::Task<> { list.push_back(++*cp); co_return; });
                });
            }
            Box(RequiredSize(Modifier{}, Dp(200), Dp(200)));
        }, {}, Alignment::TopStart(), {}, [](std::uint64_t s) -> std::uint64_t { return s > 2; });
        auto* tp = &transition;
        c.LaunchedEffect({}, [tp, &targetState, &failures]() -> rt::Task<> {
            if (tp->IsRunning()) failures.push_back("running at start");
            targetState.Set(2);
            co_await rt::NextFrame{};
            if (tp->IsRunning()) failures.push_back("running after 2");
            if (tp->CurrentState() != 1 || tp->TargetState() != 1) failures.push_back("not at 1 in the frame");
            // This one animates.
            targetState.Set(3);
            co_await rt::NextFrame{};
            if (!tp->IsRunning()) failures.push_back("not running after 3");
        });
    });
    rule.WaitForIdle();
    for (const auto& f : failures) std::printf("  effect: %s\n", f.c_str());
    CHECK(failures.empty());
    rule.RunOnIdle([&] {
        CHECK_EQ(list.size(), std::size_t(1));
        if (!list.empty()) CHECK_EQ(list[0], 1);
        targetState.Set(1);
    });
    rule.RunOnIdle([&] {
        // The save worked.
        CHECK_EQ(list.size(), std::size_t(2));
        if (list.size() == 2) { CHECK_EQ(list[0], 1); CHECK_EQ(list[1], 2); }
    });
}

TEST(AnimatedContentWithInterruption) {
    rt::State<std::uint64_t> flag(1);
    std::optional<LayoutCoordinates> rootCoords;
    int misplaced = 0;
    bool interrupted = false;
    ComposeUiTest rule;
    rule.SetContent([&] {
        auto& t = UpdateTransition(flag.Get());
        AnimatedContent(t, OnGloballyPositioned(Modifier{}, [&](const LayoutCoordinates& co) { rootCoords = co; }), [&](rt::Key state) {
            const auto check = [&](const LayoutCoordinates& co) {
                // Upstream's test ends right after it sets the flag (runOnIdle), so its checks run
                // up to the interruption; the slide after it moves the leaving content.
                if (interrupted) return;
                if (rootCoords && !(rootCoords->LocalPositionOf(co) == (ui::Offset{ 0, 0 }))) ++misplaced;
            };
            if (state.value) {
                Box(Background(FillMax(OnGloballyPositioned(Modifier{}, check), Axis::Both), Color::Green()));
            } else {
                auto* scope = &ScopeTransition();
                rt::Composition::Current()->LaunchedEffect({}, [&flag, &interrupted, scope]() -> rt::Task<> {
                    co_await rt::Delay(200);
                    CHECK_EQ(flag.Peek(), std::uint64_t(0));
                    CHECK(scope->IsRunning());
                    flag.Set(1);   // interrupt
                    interrupted = true;
                });
                Box(Background(FillMax(OnGloballyPositioned(Modifier{}, check), Axis::Both), Color::Red()));
            }
        }, [](Scope& s) {
            if (s.targetState.value)
                return TogetherWith(FadeIn(anim::Tween(2000)), SlideOut([](IntSize full) { return IntOffset{ 0, full.height / 2 }; }, anim::Tween(2000)) + FadeOut(anim::Tween(2000)));
            return TogetherWith(FadeIn(anim::Tween(2000)), FadeOut(anim::Tween(2000)));
        });
    });
    rule.RunOnIdle([&] { flag.Set(0); });
    rule.WaitForIdle();
    CHECK_EQ(misplaced, 0);
}

TEST(AnimatedContentExitHold) {
    rt::State<std::uint64_t> target(1);
    bool box1Disposed = false, box2EnterFinished = false;
    ComposeUiTest rule;
    rule.SetContent([&] {
        auto& t = UpdateTransition(target.Get());
        AnimatedContent(t, Modifier{}, [&](rt::Key k) {
            if (k.value) {
                Box(SizeMod(Modifier{}, Dp(200), Dp(200)), Alignment::TopStart(), false, [&] { OnDispose(&box1Disposed); });
            } else {
                Box(SizeMod(Modifier{}, Dp(200), Dp(200)), Alignment::TopStart(), false, [&] {
                    auto& tr = ScopeTransition();
                    box2EnterFinished = tr.TargetState() == tr.CurrentState() && tr.TargetState() == EnterExitState::Visible;
                });
            }
        }, [](Scope&) { return TogetherWith(FadeIn(anim::Tween(200)), FadeOut(anim::Tween(5)) + ExitTransition::KeepUntilTransitionsFinished()); });
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { target.Set(!target.Peek()); });
    rule.WaitForIdle();
    for (int i = 0; i < 10; ++i) {
        rule.MainClock().AdvanceTimeByFrame();
        CHECK(!box1Disposed);
        CHECK(!box2EnterFinished);
    }
    for (int i = 0; i < 10; ++i) {
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        CHECK_EQ(box1Disposed, box2EnterFinished);
    }
    CHECK(box1Disposed);
    CHECK(box2EnterFinished);
}

TEST(AnimatedContentRightEnterExitChosenDuringInterruption) {
    rt::State<std::uint64_t> flag(0);
    std::optional<ui::Offset> fixedPosition, slidePosition;
    ComposeUiTest rule;
    rule.SetContent([&] {
        auto& t = UpdateTransition(flag.Get());
        AnimatedContent(t, FillMax(Modifier{}, Axis::Both), [&](rt::Key f) {
            Spacer(OnGloballyPositioned(SizeMod(WrapContent(Modifier{}, Axis::Both, Alignment::Center()), Dp(256), Dp(256)), [&, f](const LayoutCoordinates& co) {
                if (f.value) fixedPosition = co.PositionInRoot();
                else slidePosition = co.PositionInRoot();
            }));
        }, [](Scope& s) {
            using D = Scope::SlideDirection;
            if (Is(s, 0, 1)) return ContentTransform{ EnterTransition::None(), s.SlideOutOfContainer(D::Start, anim::Tween(500)), -1.0f, SizeTransform{ false } };
            return ContentTransform{ s.SlideIntoContainer(D::End), ExitTransition::KeepUntilTransitionsFinished(), 0.0f, SizeTransform{ false } };
        });
    });
    rule.RunOnIdle([&] { flag.Set(1); });
    rule.WaitUntil([&] { return fixedPosition.has_value(); });
    const auto initialFixedPosition = fixedPosition;
    for (int i = 0; i < 10; ++i) {
        const auto lastSlidePos = slidePosition;
        rule.WaitUntil([&] { return slidePosition != lastSlidePos; });
        CHECK(initialFixedPosition == fixedPosition);
    }
    // Interrupted mid-way.
    flag.Set(0);
    for (int i = 0; i < 10; ++i) {
        const auto lastSlidePos = slidePosition;
        rule.WaitUntil([&] { return slidePosition != lastSlidePos; });
        CHECK(initialFixedPosition == fixedPosition);
    }
    rule.WaitForIdle();
}

TEST(AnimatedContentExitHoldDefersUntilAllFinished) {
    rt::State<std::uint64_t> target(1);
    bool box1Disposed = false, box2EnterFinished = false, transitionFinished = false;
    ComposeUiTest rule;
    rule.SetContent([&] {
        auto& outer = UpdateTransition(target.Get());
        transitionFinished = !outer.TargetState() && !outer.CurrentState();
        AnimatedContent(outer, Modifier{}, [&](rt::Key k) {
            if (k.value) {
                Box(SizeMod(Modifier{}, Dp(200), Dp(200)), Alignment::TopStart(), false, [&] { OnDispose(&box1Disposed); });
            } else {
                Box(SizeMod(Modifier{}, Dp(400), Dp(400)), Alignment::TopStart(), false, [&] {
                    auto& tr = ScopeTransition();
                    box2EnterFinished = tr.TargetState() == tr.CurrentState() && tr.TargetState() == EnterExitState::Visible;
                });
            }
        }, [](Scope&) {
            return Using(TogetherWith(FadeIn(anim::Tween(160)), FadeOut(anim::Tween(5)) + ExitTransition::KeepUntilTransitionsFinished()),
                         SizeTransform{ true, [](IntSize, IntSize) { return anim::Tween(300); } });
        });
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { target.Set(!target.Peek()); });
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    for (int i = 0; i < 10; ++i) {
        rule.MainClock().AdvanceTimeByFrame();
        CHECK(!box1Disposed);
        CHECK(!box2EnterFinished);
    }
    for (int i = 0; i < 3; ++i) {
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        CHECK(box2EnterFinished);
        // box1 leaves only when the whole transition (enter, exit and size) is done.
        CHECK(!box1Disposed);
        CHECK(!transitionFinished);
    }
    for (int i = 0; i < 10; ++i) {
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        CHECK(box2EnterFinished);
        CHECK_EQ(box1Disposed, transitionFinished);
    }
    CHECK(box1Disposed);
    CHECK(box2EnterFinished);
}

TEST(AnimatedContentLookahead) {
    // AnimatedContent's lookahead size is its target content's; the content's lookahead
    // placement is right.
    Measured measured;
    MutableTransitionState<std::uint64_t> transitionState(1);
    std::optional<ui::Offset> lookaheadPosition, approachPosition;
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        foundation::LookaheadScope([&](ui::LookaheadScope& scope) {
            Box(TestModifier(Modifier{}, &measured), Alignment::TopStart(), false, [&] {
                auto& t = UpdateTransition(transitionState);
                AnimatedContent(t, Modifier{}, [&](rt::Key k) {
                    if (k.value) {
                        Box(SizeMod(Modifier{}, Dp(400), Dp(400)));
                    } else {
                        Box(SizeMod(LayoutMod(Modifier{}, [&](MeasureScope& s, Measurable& m, const Constraints& c) {
                            Placeable& p = m.Measure(c);
                            const bool lookingAhead = s.IsLookingAhead();
                            Placeable* pp = &p;
                            return s.Layout(p.Width(), p.Height(), [&, pp, lookingAhead](PlacementScope& place) {
                                const LayoutCoordinates scopeCoords = scope.LookaheadScopeCoordinates(place);
                                if (place.Coordinates()) {
                                    if (lookingAhead) lookaheadPosition = scope.LocalLookaheadPositionOf(scopeCoords, *place.Coordinates());
                                    else approachPosition = scopeCoords.LocalPositionOf(*place.Coordinates());
                                }
                                place.Place(*pp, 0, 0);
                            });
                        }), Dp(20), Dp(20)));
                    }
                }, [](Scope&) {
                    return Using(TogetherWith(FadeIn(), FadeOut()), SizeTransform{ true, [](IntSize, IntSize) { return anim::Tween(80, 0, anim::Linear()); } });
                }, Alignment::Center());
            });
        });
    });
    rule.RunOnIdle([&] {
        CHECK_EQ(transitionState.TargetState(), std::uint64_t(1));
        CHECK(measured.lookaheadSize == (IntSize{ 400, 400 }));
        transitionState.SetTargetState(0);
    });
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    for (int guard = 0; transitionState.CurrentState() != transitionState.TargetState() && guard < 100; ++guard) {
        rule.RunOnIdle([&] {
            CHECK(measured.lookaheadSize == (IntSize{ 20, 20 }));
            CHECK(approachPosition.has_value());
            CHECK(lookaheadPosition.has_value());
            if (lookaheadPosition) { CHECK(std::abs(lookaheadPosition->x) < 1e-5f); CHECK(std::abs(lookaheadPosition->y) < 1e-5f); }
        });
        rule.MainClock().AdvanceTimeByFrame();
    }
    rule.WaitForIdle();
}

TEST(AnimatedContentSizeTransformAlwaysContinuous) {
    rt::State<bool> large(false);
    int currentWidth = 0, currentHeight = 0;
    ComposeUiTest rule;
    rule.SetContent([&] {
        foundation::LookaheadScope([&](ui::LookaheadScope& scope) {
            Box(Clickable(Modifier{}, [&] { large.Set(!large.Peek()); }), Alignment::TopStart(), false, [&] {
                const float side = large.Get() ? 300 : 200;
                Modifier m = AnimateBounds(Modifier{}, scope, SizeMod(Modifier{}, Dp(side), Dp(side)));
                m = LayoutMod(std::move(m), [&](MeasureScope& s, Measurable& measurable, const Constraints& c) {
                    Constraints unbounded = c;
                    unbounded.maxWidth = Constraints::Infinity;
                    unbounded.maxHeight = Constraints::Infinity;
                    Placeable& p = measurable.Measure(unbounded);
                    if (!s.IsLookingAhead()) { currentWidth = p.Width(); currentHeight = p.Height(); }
                    Placeable* pp = &p;
                    return s.Layout(p.Width(), p.Height(), [pp](PlacementScope& place) { place.Place(*pp, 0, 0); });
                });
                AnimatedContent(rt::Key(std::int64_t(large.Get())), Background(m, Color::Gray()), [](rt::Key) {
                    Box(SizeMod(Background(Modifier{}, Color::Black()), Dp(200), Dp(100)));
                }, [] { return TogetherWith(FadeIn(), FadeOut()); }, Alignment::TopStart(), {}, [](std::uint64_t) -> std::uint64_t { return 1; });
            });
        });
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    large.Set(true);
    CHECK_EQ(currentWidth, 200);
    CHECK_EQ(currentHeight, 200);
    // The size only grows.
    int lastWidth = 200, lastHeight = 200;
    const auto doFrame = [&] {
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        CHECK(currentWidth >= lastWidth);
        CHECK(currentHeight >= lastHeight);
        lastWidth = currentWidth;
        lastHeight = currentHeight;
    };
    for (int i = 0; i < 5; ++i) doFrame();
    for (int guard = 0; (currentWidth != 300 || currentHeight != 300) && guard < 200; ++guard) doFrame();
    CHECK_EQ(currentWidth, 300);
    CHECK_EQ(currentHeight, 300);
}

TEST(AnimatedContentTargetChangeLookaheadPlacement) {
    std::optional<ui::Offset> lookaheadPosition1, lookaheadPosition2;
    MutableTransitionState<std::uint64_t> transitionState(1);
    ComposeUiTest rule;
    rule.SetContent([&] {
        foundation::LookaheadScope([&](ui::LookaheadScope& scope) {
            auto& t = UpdateTransition(transitionState);
            ui::LookaheadScope* sp = &scope;
            const auto recorder = [sp](std::optional<ui::Offset>* out) {
                return LayoutMod(Modifier{}, [sp, out](MeasureScope& s, Measurable& m, const Constraints& c) {
                    Placeable& p = m.Measure(c);
                    const bool lookingAhead = s.IsLookingAhead();
                    Placeable* pp = &p;
                    return s.Layout(p.Width(), p.Height(), [sp, out, pp, lookingAhead](PlacementScope& place) {
                        if (lookingAhead && place.Coordinates())
                            *out = sp->LocalLookaheadPositionOf(sp->LookaheadScopeCoordinates(place), *place.Coordinates());
                        place.Place(*pp, 0, 0);
                    });
                });
            };
            AnimatedContent(t, Modifier{}, [recorder, &lookaheadPosition1, &lookaheadPosition2](rt::Key k) {
                if (k.value) Box(Background(FillMax(recorder(&lookaheadPosition1), Axis::Both), Color::Blue()));
                else Box(Background(SizeMod(recorder(&lookaheadPosition2), Dp(100), Dp(100)), Color::Red()));
            }, [](Scope&) { return Using(TogetherWith(FadeIn(), FadeOut()), std::nullopt); }, Alignment::Center());
        });
    });
    rule.RunOnIdle([&] {
        CHECK_EQ(transitionState.TargetState(), std::uint64_t(1));
        CHECK_EQ(transitionState.CurrentState(), std::uint64_t(1));
        transitionState.SetTargetState(0);
    });
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] {
        CHECK(lookaheadPosition1.has_value());
        if (lookaheadPosition1) { CHECK(std::abs(lookaheadPosition1->x) < 1e-5f); CHECK(std::abs(lookaheadPosition1->y) < 1e-5f); }
        transitionState.SetTargetState(0);
    });
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    for (int i = 0; i < 3; ++i) {
        CHECK(transitionState.CurrentState() != transitionState.TargetState());
        rule.RunOnIdle([&] {
            CHECK(lookaheadPosition2.has_value());
            if (lookaheadPosition2) { CHECK(std::abs(lookaheadPosition2->x) < 1e-5f); CHECK(std::abs(lookaheadPosition2->y) < 1e-5f); }
        });
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
    }
    // The outgoing content's lookahead position moved.
    CHECK(lookaheadPosition1.has_value());
    if (lookaheadPosition1) { CHECK(lookaheadPosition1->x != 0); CHECK(lookaheadPosition1->y != 0); }
    // Interrupted.
    transitionState.SetTargetState(1);
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    rule.RunOnIdle([&] {
        // The new incoming content's lookahead offset is 0, 0.
        CHECK(lookaheadPosition1.has_value());
        if (lookaheadPosition1) { CHECK(std::abs(lookaheadPosition1->x) < 1e-5f); CHECK(std::abs(lookaheadPosition1->y) < 1e-5f); }
    });
}

TEST(AnimatedContentRecreatingTransition) {
    rt::State<bool> toggle(true);
    rt::State<std::uint64_t> targetState(1);
    IntSize currentSize{ 200, 200 };
    int zeroSizes = 0;
    ComposeUiTest rule;
    rule.SetContent([&] {
        auto& c = *rt::Composition::Current();
        c.Section([&] {
            auto& transition = UpdateTransition(targetState.Get());
            Column(Modifier{}, [&] {
                AnimatedContent(transition, OnSizeChanged(Modifier{}, [&](IntSize s) {
                    currentSize = s;
                    if (s == (IntSize{ 0, 0 })) ++zeroSizes;
                }), [](rt::Key k) {
                    if (k.value) Box(SizeMod(Background(Modifier{}, Color::Red()), Dp(200), Dp(200)));
                    else Box(SizeMod(Background(Modifier{}, Color::Green()), Dp(300), Dp(300)));
                }, [](Scope&) { return TogetherWith(FadeIn(), FadeOut()); });
            });
        }, rt::Key(std::int64_t(toggle.Get())));
    });
    const auto grows = [&](IntSize from, bool up) {
        for (int guard = 0; currentSize == from && guard < 100; ++guard) {
            rule.MainClock().AdvanceTimeByFrame();
            rule.WaitForIdle();
        }
        IntSize lastSize = from;
        for (int frameCount = 0; ((up ? currentSize.width < 290 && currentSize.height < 290 : currentSize.width > 210 && currentSize.height > 210) || frameCount < 10) && frameCount < 200; ++frameCount) {
            // Monotonic, never a jump to 0.
            if (up) { CHECK(lastSize.width < currentSize.width || currentSize.width >= 300); CHECK(lastSize.height < currentSize.height || currentSize.height >= 300); }
            else { CHECK(lastSize.width > currentSize.width || currentSize.width <= 200); CHECK(lastSize.height > currentSize.height || currentSize.height <= 200); }
            lastSize = currentSize;
            rule.MainClock().AdvanceTimeByFrame();
        }
        rule.MainClock().autoAdvance = true;
        rule.WaitForIdle();
    };
    rule.RunOnIdle([&] { toggle.Set(!toggle.Peek()); });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    targetState.Set(!targetState.Peek());
    grows(IntSize{ 200, 200 }, true);
    // Recreated again.
    rule.RunOnIdle([&] { toggle.Set(!toggle.Peek()); });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    targetState.Set(!targetState.Peek());
    grows(IntSize{ 300, 300 }, false);
    CHECK_EQ(zeroSizes, 0);
}

// A slide learns its way in layout, after the seek's composition: one seek still shows its fraction.
TEST(AnimatedContentSlidesFromTheFirstSeek) {
    ui::Offset once{}, twice{};
    for (int seeks = 1; seeks <= 2; ++seeks) {
        SeekableTransitionState<std::uint64_t> state(0);
        rt::State<int> seek(0);
        ui::Offset a{}, b{};
        ComposeUiTest rule;
        rule.SetContent([&] {
            auto& t = UpdateTransition(state);
            const int n = seek.Get();
            rt::Composition::Current()->LaunchedEffect(rt::Keys(n), [&state, n] {
                return [](auto* state, int n) -> rt::Task<> {
                    if (n) co_await state->SeekTo(.5f, std::uint64_t(1));
                }(&state, n);
            });
            AnimatedContent(t, {}, [&](rt::Key k) {
                Box(PositionedAt(RequiredSize({}, Dp(200), Dp(200)), k.value ? &b : &a));
            }, [](Scope& s) {
                auto spec = anim::Tween(1000, 0, anim::Linear());
                return TogetherWith(s.SlideIntoContainer(Scope::SlideDirection::Start, spec), s.SlideOutOfContainer(Scope::SlideDirection::Start, spec));
            });
        });
        for (int i = 1; i <= seeks; ++i) {
            seek.Set(i);
            rule.WaitForIdle();
        }
        CHECK(state.CurrentState() == 0 && state.TargetState() == 1);
        (seeks == 1 ? once : twice) = { a.x, b.x };
    }
    CHECK(once.x < 0 && once.y > 0);
    CHECK_EQ(once.x, twice.x);
    CHECK_EQ(once.y, twice.y);
}

TEST(AnimatedContentAsksForItsTransformOncePerChange) {
    // createSizeAnimationModifier remembers the transform by the segment, which settles in place:
    // the end of the animation asks for no transform "from the target to itself".
    rt::State<std::uint64_t> target(0);
    std::vector<std::pair<std::uint64_t, std::uint64_t>> asked;
    ComposeUiTest rule;
    rule.SetContent([&] {
        AnimatedContent(UpdateTransition(target.Get()), {}, [](rt::Key) { Box(RequiredSize({}, Dp(20), Dp(20))); }, [&](Scope& s) {
            asked.emplace_back(s.initialState.value, s.targetState.value);
            return DefaultContentTransform();
        });
    });
    rule.WaitForIdle();
    asked.clear();
    rule.RunOnIdle([&] { target.Set(1); });
    rule.WaitForIdle();
    CHECK(!asked.empty());
    for (const auto& [from, to] : asked) CHECK(from == 0 && to == 1);
}
