// compose animation's DeferredAnimatedContentTest, ported on ComposeUiTest (density 1; upstream's
// device density is 3 where a threshold is in pixels of a dp size, so those are divided by 3).
// States are content keys: "A" = 1, "B" = 2, "C" = 3. Render checks inspect display-list replay.
#include "Check.h"
#include "DrawInspection.h"
#include "kiln/foundation/Draw.h"

#include "kiln/animation/Easing.h"
#include "kiln/animation/Spec.h"
#include "kiln/foundation/AnimatedVisibility.h"
#include "kiln/foundation/CallbackTransition.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/foundation/Transition.h"
#include "kiln/foundation/detail/SharedMutableTransformState.h"
#include "kiln/test/ComposeUiTest.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::test;
using ui::Dp;
using ui::Modifier;

namespace {
    constexpr std::uint64_t A = 1, B = 2, C = 3;
    struct DeferredRule : ComposeUiTest {
        DeferredRule() { kiln::foundation::detail::TestTimeSource() = [this] { return MainClock().CurrentTime(); }; }
        ~DeferredRule() { kiln::foundation::detail::TestTimeSource() = {}; }
    };
    anim::SpecPtr LinearTween(int ms) { return anim::Tween(ms, 0, anim::Linear()); }
    bool Near(float a, float b, float delta) { return std::abs(a - b) <= delta; }
    std::string Letter(std::uint64_t s) { return std::string(1, char('A' + int(s) - 1)); }
    std::string Tag(std::uint64_t s) { return "content_" + Letter(s); }
    std::string NumberTag(std::uint64_t s) { return "content_" + std::to_string(s); }
    // Box(Modifier.size(dp).testTag(tag)[.onGloballyPositioned(observe)])
    void Sized(float dp, const std::string& tag, kiln::Function<void(const LayoutCoordinates&)> observe = {}) {
        Modifier m = SizeMod(Modifier{}, Dp(dp), Dp(dp));
        if (!tag.empty()) m = TestTag(std::move(m), tag);
        if (observe) m = OnGloballyPositioned(std::move(m), std::move(observe));
        Box(m);
    }
    ContentTransform LinearFade(int ms) { return TogetherWith(FadeIn(LinearTween(ms)), FadeOut(LinearTween(ms))); }
    using Scope = AnimatedContentTransitionScope;
    using MutableSpec = kiln::Function<std::shared_ptr<MutableContentTransform>(Scope&)>;
    std::shared_ptr<MutableContentTransform> Both(kiln::Function<void(TransformScope&, IntSize)> target, kiln::Function<void(TransformScope&, IntSize)> initial) {
        auto m = std::make_shared<MutableContentTransform>();
        if (target) m->TargetContentTransform(std::move(target));
        if (initial) m->InitialContentTransform(std::move(initial));
        return m;
    }
}

TEST(DeferredAnimatedContentWaitToEnter) {
    DeferredTransitionState<std::uint64_t> state(A);
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [](rt::Key k) { Sized(100, Tag(k.value)); }, [](Scope&) { return LinearFade(100); });
    });
    rule.OnNodeWithTag("content_A").AssertExists();
    rule.WaitForIdle();
    rule.OnNodeWithTag("content_A").AssertIsDisplayed();
    rule.OnNodeWithTag("content_B").AssertDoesNotExist();
    rule.RunOnIdle([&] { state.Defer(B); });
    rule.WaitForIdle();
    rule.OnNodeWithTag("content_A").AssertExists();   // the exit held
    rule.OnNodeWithTag("content_B").AssertExists();   // composed, held at PreEnter
    rule.RunOnIdle([&] { state.AnimateTo(B); });
    rule.WaitForIdle();
    rule.WaitForIdle();
    rule.OnNodeWithTag("content_A").AssertDoesNotExist();
    rule.OnNodeWithTag("content_B").AssertIsDisplayed();
}

TEST(DeferredAnimatedContentImmediateEnter) {
    DeferredTransitionState<std::uint64_t> state(A);
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [](rt::Key k) { Sized(100, Tag(k.value)); }, [](Scope&) { return LinearFade(100); });
    });
    rule.OnNodeWithTag("content_A").AssertIsDisplayed();
    rule.RunOnIdle([&] { state.AnimateTo(B); });
    rule.WaitForIdle();
    rule.OnNodeWithTag("content_B").AssertExists();
    rule.WaitForIdle();
    rule.OnNodeWithTag("content_A").AssertDoesNotExist();
    rule.OnNodeWithTag("content_B").AssertIsDisplayed();
}

TEST(DeferredAnimatedContentImmediateExit) {
    DeferredTransitionState<std::uint64_t> state(A);
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [](rt::Key k) { Sized(100, Tag(k.value)); }, [](Scope&) { return LinearFade(1000); });
    });
    rule.WaitForIdle();
    rule.OnNodeWithTag("content_A").AssertIsDisplayed();
    rule.RunOnIdle([&] { state.Defer(B); });
    rule.MainClock().autoAdvance = false;
    rule.MainClock().AdvanceTimeByFrame();
    rule.OnNodeWithTag("content_A").AssertIsDisplayed();   // its exit held
    rule.OnNodeWithTag("content_B").AssertExists();
    rule.RunOnIdle([&] { state.AnimateTo(B); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.OnNodeWithTag("content_A").AssertIsDisplayed();   // fading out
    rule.MainClock().AdvanceTimeBy(1000);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    rule.OnNodeWithTag("content_A").AssertDoesNotExist();
    rule.OnNodeWithTag("content_B").AssertIsDisplayed();
}

TEST(DeferredAnimatedContentSizeChangeDelayedUntilReady) {
    DeferredTransitionState<std::uint64_t> state(A);
    IntSize containerSize;
    DeferredRule rule;
    rule.SetContent([&] {
        Box(OnGloballyPositioned(Modifier{}, [&](const LayoutCoordinates& c) { containerSize = c.Size(); }), Alignment::TopStart(), false, [&] {
            auto& t = RememberDeferredTransition(state);
            DeferredAnimatedContent(t, Modifier{}, [](rt::Key k) { Sized(k.value == A ? 100 : 200, Tag(k.value)); },
                                    [](Scope&) { return LinearFade(100); });
        });
    });
    rule.OnNodeWithTag("content_A").AssertIsDisplayed();
    rule.RunOnIdle([&] { CHECK(containerSize == (IntSize{ 100, 100 })); });
    rule.RunOnIdle([&] { state.Defer(B); });
    rule.WaitForIdle();
    rule.RunOnIdle([&] { CHECK(containerSize == (IntSize{ 100, 100 })); });   // still A while waiting
    rule.RunOnIdle([&] { state.AnimateTo(B); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.RunOnIdle([&] { CHECK(containerSize == (IntSize{ 200, 200 })); });
}

TEST(DeferredAnimatedContentExitAnimationAfterGateOpens) {
    DeferredTransitionState<std::uint64_t> state(A);
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [](rt::Key k) { Sized(100, Tag(k.value)); }, [](Scope&) { return LinearFade(1000); });
    });
    rule.OnNodeWithTag("content_A").AssertIsDisplayed();
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { state.Defer(B); });
    rule.WaitForIdle();
    rule.OnNodeWithTag("content_A").AssertIsDisplayed();
    rule.RunOnIdle([&] { state.AnimateTo(B); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeBy(500);
    rule.WaitForIdle();
    rule.OnNodeWithTag("content_A").AssertIsDisplayed();
    rule.MainClock().AdvanceTimeBy(500);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    rule.OnNodeWithTag("content_A").AssertDoesNotExist();
    rule.OnNodeWithTag("content_B").AssertIsDisplayed();
}

TEST(DeferredAnimatedContentFlapping) {
    DeferredTransitionState<std::uint64_t> state(A);
    IntSize containerSize;
    DeferredRule rule;
    rule.SetContent([&] {
        Box(OnGloballyPositioned(Modifier{}, [&](const LayoutCoordinates& c) { containerSize = c.Size(); }), Alignment::TopStart(), false, [&] {
            auto& t = RememberDeferredTransition(state);
            DeferredAnimatedContent(t, Modifier{}, [](rt::Key k) { Sized(k.value == A ? 100 : 200, Tag(k.value)); }, [](Scope&) {
                return Using(LinearFade(100), SizeTransform{ true, [](IntSize, IntSize) { return LinearTween(100); } });
            });
        });
    });
    rule.WaitForIdle();
    rule.RunOnIdle([&] { CHECK_EQ(containerSize.width, 100); });
    rule.RunOnIdle([&] { state.AnimateTo(B); });
    rule.MainClock().autoAdvance = false;
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(50);
    rule.RunOnIdle([&] { CHECK(containerSize.width > 100 && containerSize.width < 200); });
    const IntSize sizeAtFlap = containerSize;
    rule.RunOnIdle([&] { state.Defer(B); });   // not ready: it already started, so it continues
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeBy(25);
    rule.RunOnIdle([&] { CHECK(containerSize.width > sizeAtFlap.width); });
    rule.MainClock().AdvanceTimeBy(100);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    rule.RunOnIdle([&] { CHECK_EQ(containerSize.width, 200); });
}

TEST(DeferredAnimatedContentCurrentStateRemainsDuringPreparation) {
    DeferredTransitionState<std::uint64_t> state(A);
    Transition<std::uint64_t>* transition = nullptr;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        transition = &t;
        DeferredAnimatedContent(t, Modifier{}, [](rt::Key) { Sized(100, ""); });
    });
    rule.WaitForIdle();
    CHECK(transition->CurrentState() == A);
    CHECK(transition->TargetState() == A);
    rule.RunOnIdle([&] { state.Defer(B); });
    rule.WaitForIdle();
    CHECK(transition->TargetState() == A);
    CHECK(transition->CurrentState() == A);
    CHECK(state.PendingTargetState() == B);
    rule.RunOnIdle([&] { state.AnimateTo(B); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(transition->CurrentState() == B);
}

TEST(DeferredAnimatedContentDoubleChangeTargetWhileNotReady) {
    DeferredTransitionState<std::uint64_t> state(0);
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [](rt::Key k) { Sized(100, NumberTag(k.value)); }, [](Scope&) { return LinearFade(100); });
    });
    rule.OnNodeWithTag("content_0").AssertIsDisplayed();
    rule.RunOnIdle([&] { state.Defer(1); });
    rule.WaitForIdle();
    rule.OnNodeWithTag("content_0").AssertIsDisplayed();
    rule.OnNodeWithTag("content_1").AssertExists();
    rule.RunOnIdle([&] { state.Defer(2); });
    rule.WaitForIdle();
    rule.OnNodeWithTag("content_0").AssertIsDisplayed();
    rule.OnNodeWithTag("content_2").AssertExists();
    rule.OnNodeWithTag("content_1").AssertExists();   // may carry hand-set values until it settles
    rule.RunOnIdle([&] { state.AnimateTo(2); });
    rule.WaitForIdle();
    rule.OnNodeWithTag("content_1").AssertDoesNotExist();
}

namespace {
    ContentTransform LinearFadeAndSize(int ms) {
        return TogetherWith(FadeIn(LinearTween(ms)) + ExpandIn(LinearTween(ms)),
                            FadeOut(LinearTween(ms)) + ShrinkOut(LinearTween(ms)));
    }
}

TEST(DeferredAnimatedContentInterruptionRespectedOnlyWhenReady) {
    DeferredTransitionState<std::uint64_t> state(A);
    IntSize size;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, OnGloballyPositioned(Modifier{}, [&](const LayoutCoordinates& c) { size = c.Size(); }),
                                [](rt::Key k) { Sized(k.value == B ? 200 : 100, Tag(k.value)); }, [](Scope&) { return LinearFadeAndSize(100); });
    });
    rule.WaitForIdle();
    rule.RunOnIdle([&] { state.AnimateTo(B); });
    rule.MainClock().autoAdvance = false;
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(50);
    CHECK(size.width > 100);
    rule.RunOnIdle([&] { state.Defer(C); });   // C not ready: continues towards B
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    const int sizeAfterInterruption = size.width;
    rule.MainClock().AdvanceTimeBy(20);
    CHECK(size.width > sizeAfterInterruption);
    rule.RunOnIdle([&] { state.AnimateTo(C); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    const int sizeBeforeC = size.width;
    rule.MainClock().AdvanceTimeBy(20);
    CHECK(size.width < sizeBeforeC);   // towards C
    rule.MainClock().AdvanceTimeBy(1000);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    rule.OnNodeWithTag("content_C").AssertIsDisplayed();
}

TEST(DeferredAnimatedContentInterruptionRespectedOnlyWhenReadyComposition) {
    DeferredTransitionState<std::uint64_t> state(A);
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [](rt::Key k) { Sized(k.value == B ? 200 : 100, Tag(k.value)); }, [](Scope&) { return LinearFadeAndSize(100); });
    });
    rule.WaitForIdle();
    rule.OnNodeWithTag("content_A").AssertIsDisplayed();
    rule.RunOnIdle([&] { state.AnimateTo(B); });
    rule.MainClock().autoAdvance = false;
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(50);
    rule.OnNodeWithTag("content_A").AssertExists();
    rule.OnNodeWithTag("content_B").AssertExists();
    rule.OnNodeWithTag("content_C").AssertDoesNotExist();
    rule.RunOnIdle([&] { state.Defer(C); });
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    rule.OnNodeWithTag("content_C").AssertExists();   // composes at once to prepare
    rule.OnNodeWithTag("content_A").AssertExists();
    rule.OnNodeWithTag("content_B").AssertExists();
    rule.RunOnIdle([&] { state.AnimateTo(C); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    rule.OnNodeWithTag("content_C").AssertIsDisplayed();
    rule.OnNodeWithTag("content_A").AssertDoesNotExist();
    rule.OnNodeWithTag("content_B").AssertDoesNotExist();
}

TEST(DeferredAnimatedContentPredictiveBackMutableTransformData) {
    DeferredTransitionState<std::uint64_t> state(A);
    IntSize enterFullSize, exitFullSize;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        auto& transform = rt::Composition::Current()->Remember<std::shared_ptr<MutableContentTransform>>([&] {
            return Both([&](TransformScope& s, IntSize full) {
                if (state.PendingTargetState() && *state.PendingTargetState() != A) { enterFullSize = full; s.SetOffset({}); }
            }, [&](TransformScope& s, IntSize full) {
                if (state.PendingTargetState() && *state.PendingTargetState() != A) { exitFullSize = full; s.SetOffset({}); }
            });
        });
        auto m = transform;
        DeferredAnimatedContent(t, Modifier{}, [](rt::Key k) { Sized(k.value == A ? 100 : 200, Tag(k.value)); }, {}, Alignment::TopStart(),
                                [m](Scope&) { return m; });
    });
    rule.OnNodeWithTag("content_A").AssertIsDisplayed();
    rule.RunOnIdle([&] { state.Defer(B); });
    rule.WaitForIdle();
    CHECK(enterFullSize.width > 0);
    CHECK(exitFullSize.width > 0);
}

TEST(DeferredAnimatedContentPreviewTransformsHandoffCorrectly) {
    DeferredTransitionState<std::uint64_t> state(A);
    rt::State<bool> previewing(false);
    rt::State<int> previewOffset(0);
    int enterX = 0, enterY = 0, exitX = 0, exitY = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [&](rt::Key k) {
            const std::uint64_t target = k.value;
            Sized(100, Tag(target), [&, target](const LayoutCoordinates& c) {
                const ui::Offset p = c.PositionInRoot();
                if (target == A) { exitX = int(p.x); exitY = int(p.y); }
                else if (target == B) { enterX = int(p.x); enterY = int(p.y); }
            });
        }, [](Scope&) {
            return TogetherWith(SlideInHorizontally([](int) { return 200; }, anim::Tween(160)), SlideOutHorizontally([](int) { return -200; }, anim::Tween(160)));
        }, Alignment::TopStart(), [&](Scope& s) -> std::shared_ptr<MutableContentTransform> {
            if (!previewing.Get() || s.targetState.value == A) return nullptr;
            return Both([&](TransformScope& ts, IntSize) { ts.SetOffset({ previewOffset.Get(), 100 }); },
                        [&](TransformScope& ts, IntSize) { ts.SetOffset({ -previewOffset.Get(), 100 }); });
        });
    });
    rule.WaitForIdle();
    CHECK_EQ(exitX, 0);
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] {
        previewing.Set(true);
        state.Defer(B);
    });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    rule.RunOnIdle([&] { previewOffset.Set(50); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    CHECK_EQ(enterX, 50);    // the preview overrides the slide-in's 200
    CHECK_EQ(exitX, -50);
    CHECK_EQ(enterY, 100);
    CHECK_EQ(exitY, 100);
    rule.RunOnIdle([&] {
        previewing.Set(false);
        state.AnimateTo(B);
    });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(80);
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(enterX >= 1 && enterX < 50);     // 50 -> 0
    CHECK(exitX < -50 && exitX > -200);    // -50 -> -200
    CHECK(enterY >= 1 && enterY < 100);
    CHECK(exitY >= 1 && exitY < 100);
    rule.MainClock().AdvanceTimeBy(1000);
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK_EQ(enterX, 0);
    rule.OnNodeWithTag("content_A").AssertDoesNotExist();
    rule.OnNodeWithTag("content_B").AssertIsDisplayed();
}

TEST(DeferredAnimatedContentPreviewScopeProvidesInitialAndTargetState) {
    DeferredTransitionState<std::uint64_t> state(A);
    std::optional<std::uint64_t> capturedInitial, capturedTarget;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        auto transform = rt::Composition::Current()->Remember<std::shared_ptr<MutableContentTransform>>([] { return std::make_shared<MutableContentTransform>(); });
        if (state.PendingTargetState()) {
            capturedInitial = t.TargetState();
            capturedTarget = t.PendingTargetState() ? t.PendingTargetState() : state.PendingTargetState();
        }
        DeferredAnimatedContent(t, Modifier{}, [](rt::Key k) { Sized(100, Tag(k.value)); }, {}, Alignment::TopStart(), [transform](Scope&) { return transform; });
    });
    rule.WaitForIdle();
    rule.RunOnIdle([&] { state.Defer(B); });
    rule.WaitForIdle();
    CHECK(capturedInitial == A);
    CHECK(capturedTarget == B);
}

TEST(DeferredAnimatedContentPreviewScopeProvidesCorrectStatesOnInterruption) {
    DeferredTransitionState<std::uint64_t> state(A);
    std::optional<std::uint64_t> capturedInitial, capturedTarget;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [](rt::Key k) { Sized(100, Tag(k.value)); }, [](Scope&) { return LinearFade(100); }, Alignment::TopStart(),
                                [&](Scope& s) -> std::shared_ptr<MutableContentTransform> {
                                    capturedInitial = s.initialState.value;
                                    capturedTarget = s.targetState.value;
                                    return nullptr;
                                });
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { state.AnimateTo(B); });
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(!capturedInitial);
    CHECK(!capturedTarget);
    rule.RunOnIdle([&] { state.Defer(A); });   // back to A mid-transition
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(capturedInitial == B);
    CHECK(capturedTarget == A);
}

TEST(DeferredAnimatedContentPreviewScopeProvidesCorrectStatesOnInterruptionDuringPreviewPhase) {
    DeferredTransitionState<std::uint64_t> state(A);
    std::optional<std::uint64_t> capturedInitial, capturedTarget;
    int previewInvocations = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [](rt::Key k) { Sized(100, Tag(k.value)); }, [](Scope&) { return LinearFade(100); }, Alignment::TopStart(),
                                [&](Scope& s) -> std::shared_ptr<MutableContentTransform> {
                                    capturedInitial = s.initialState.value;
                                    capturedTarget = s.targetState.value;
                                    ++previewInvocations;
                                    return nullptr;
                                });
    });
    rule.WaitForIdle();
    rule.RunOnIdle([&] { state.Defer(B); });
    rule.WaitForIdle();
    CHECK(capturedInitial == A);
    CHECK(capturedTarget == B);
    const int afterFirst = previewInvocations;
    rule.RunOnIdle([&] { state.Defer(A); });   // back during the preview phase: not called again
    rule.WaitForIdle();
    CHECK(capturedInitial == A);
    CHECK(capturedTarget == B);
    CHECK_EQ(previewInvocations, afterFirst);
}

TEST(DeferredAnimatedContentPreviewTransformsHandoffVelocity) {
    DeferredTransitionState<std::uint64_t> state(A);
    rt::State<float> previewScale(1);
    float enterWidth = 0, exitWidth = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [&](rt::Key k) {
            const std::uint64_t target = k.value;
            Sized(100, Tag(target), [&, target](const LayoutCoordinates& c) {
                if (target == A) exitWidth = c.BoundsInRoot().Width();
                else if (target == B) enterWidth = c.BoundsInRoot().Width();
            });
        }, [](Scope&) {
            const auto spring = anim::Spring(1.0f, anim::spring::StiffnessVeryLow);
            return TogetherWith(ScaleIn(spring, 0.2f), ScaleOut(spring, 0.2f));
        }, Alignment::TopStart(), [&](Scope& s) -> std::shared_ptr<MutableContentTransform> {
            if (s.targetState.value == A) return nullptr;
            return Both([&](TransformScope& ts, IntSize) { ts.SetScale(previewScale.Get()); }, [&](TransformScope& ts, IntSize) { ts.SetScale(previewScale.Get()); });
        });
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    const auto simulateGesture = [&](bool fast) {
        rule.RunOnIdle([&] { state.Defer(B); });
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        const std::vector<float> steps = fast ? std::vector<float>{ 0.9f, 0.7f, 0.5f } : std::vector<float>{ 0.9f, 0.8f, 0.7f, 0.6f, 0.5f };
        for (float s : steps) {
            rule.MainClock().AdvanceTimeByFrame();
            rule.RunOnIdle([&] { previewScale.Set(s); });
            rule.WaitForIdle();
        }
        const float lastEnter = enterWidth, lastExit = exitWidth;
        rule.RunOnIdle([&] { state.AnimateTo(B); });
        for (int i = 0; i < 3; ++i) rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        return std::pair{ lastEnter - enterWidth, lastExit - exitWidth };
    };
    const auto [enterDropSlow, exitDropSlow] = simulateGesture(false);
    rule.MainClock().autoAdvance = true;
    rule.RunOnIdle([&] {
        previewScale.Set(1);
        state.AnimateTo(A);
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    const auto [enterDropFast, exitDropFast] = simulateGesture(true);
    CHECK(enterDropFast > enterDropSlow);
    CHECK(exitDropFast > exitDropSlow);
}

namespace {
    ContentTransform LinearScale(int ms) { return TogetherWith(ScaleIn(LinearTween(ms), 0.0f), ScaleOut(LinearTween(ms), 0.0f)); }
}

TEST(DeferredAnimatedContentPreviewScaleInterruptDeferredByOriginalStateIsSeamless) {
    DeferredTransitionState<std::uint64_t> state(A);
    rt::State<float> previewScale(1);
    float measuredWidth = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [&](rt::Key k) {
            const std::uint64_t target = k.value;
            Sized(100, Tag(target), [&, target](const LayoutCoordinates& c) { if (target == A) measuredWidth = c.BoundsInRoot().Width(); });
        }, [](Scope&) { return LinearScale(1000); }, Alignment::TopStart(), [&](Scope& s) -> std::shared_ptr<MutableContentTransform> {
            if (s.targetState.value == A) return nullptr;
            return Both([&](TransformScope& ts, IntSize) { ts.SetScale(previewScale.Get()); }, [&](TransformScope& ts, IntSize) { ts.SetScale(previewScale.Get()); });
        });
    });
    rule.WaitForIdle();
    const float fullWidth = measuredWidth;
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] {
        state.Defer(B);
        previewScale.Set(0.8f);
    });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(Near(measuredWidth, fullWidth * 0.8f, 1));
    rule.RunOnIdle([&] { state.AnimateTo(A); });   // back to the original state
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    const float after = measuredWidth;
    CHECK(Near(after, fullWidth * 0.8f, 1));
    rule.MainClock().AdvanceTimeBy(100);
    rule.WaitForIdle();
    CHECK(measuredWidth > after);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(Near(measuredWidth, fullWidth, 1));
}

TEST(DeferredAnimatedContentPreviewScaleTransformsHandoffUsesTweenSpec) {
    DeferredTransitionState<std::uint64_t> state(A);
    rt::State<bool> previewing(false);
    rt::State<float> previewScale(1);
    float measuredWidth = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [&](rt::Key k) {
            const std::uint64_t target = k.value;
            Sized(100, Tag(target), [&, target](const LayoutCoordinates& c) { if (target == B) measuredWidth = c.BoundsInRoot().Width(); });
        }, [](Scope&) { return LinearScale(1000); }, Alignment::TopStart(), [&](Scope& s) -> std::shared_ptr<MutableContentTransform> {
            if (!previewing.Get() || s.targetState.value == A) return nullptr;
            return Both([&](TransformScope& ts, IntSize) { ts.SetScale(previewScale.Get()); }, [&](TransformScope& ts, IntSize) { ts.SetScale(previewScale.Get()); });
        });
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] {
        previewing.Set(true);
        state.Defer(B);
        previewScale.Set(0.5f);
    });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    rule.RunOnIdle([&] {
        previewing.Set(false);
        state.AnimateTo(B);
    });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeBy(500);   // half the linear tween: 0.5 -> 1 at 0.75
    rule.WaitForIdle();
    CHECK(Near(measuredWidth, 75, 1));
}

namespace {
    // Named exit specs, compared by identity (kiln's transitions have no equality).
    struct ExitSpecs {
        anim::SpecPtr t100 = anim::Tween(100), t500 = anim::Tween(500), t800 = anim::Tween(800);
    };
    anim::SpecPtr FadeSpec(const std::optional<ExitTransition>& e) { return e && e->config.fade ? e->config.fade->spec : nullptr; }
}

TEST(DeferredAnimatedContentInterruptionDuringDeferredPhaseUsesCorrectSpec) {
    DeferredTransitionState<std::uint64_t> state(A);
    ExitSpecs specs;
    std::optional<ExitTransition> exitForA, exitForB;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [](rt::Key k) { Sized(100, Tag(k.value)); }, [&](Scope& s) {
            const std::uint64_t i = s.initialState.value, g = s.targetState.value;
            ContentTransform spec = i == A && g == B ? TogetherWith(FadeIn(), FadeOut(specs.t100))
                                  : i == A && g == C ? TogetherWith(FadeIn(), FadeOut(specs.t500))
                                  : i == B && g == A ? TogetherWith(FadeIn(), FadeOut(specs.t800))
                                                     : TogetherWith(FadeIn(), FadeOut());
            if (i == A) exitForA = spec.exit;
            if (i == B) exitForB = spec.exit;
            return spec;
        });
    });
    rule.WaitForIdle();
    rule.RunOnIdle([&] { state.Defer(B); });
    rule.WaitForIdle();
    CHECK(FadeSpec(exitForA) == specs.t100);
    rule.RunOnIdle([&] { state.AnimateTo(C); });   // A's exit re-evaluated for A -> C
    rule.WaitForIdle();
    CHECK(FadeSpec(exitForA) == specs.t500);
    CHECK(FadeSpec(exitForB) == specs.t800);
    rule.OnNodeWithTag("content_C").AssertIsDisplayed();
    rule.OnNodeWithTag("content_A").AssertDoesNotExist();
    rule.OnNodeWithTag("content_B").AssertDoesNotExist();
}

TEST(DeferredAnimatedContentInterruptionDuringRegularPhaseUsesCorrectSpec) {
    DeferredTransitionState<std::uint64_t> state(A);
    ExitSpecs specs;
    std::optional<ExitTransition> exitForA, exitForB;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [](rt::Key k) { Sized(100, Tag(k.value)); }, [&](Scope& s) {
            const std::uint64_t i = s.initialState.value, g = s.targetState.value;
            ContentTransform spec = i == A && g == B ? TogetherWith(FadeIn(), FadeOut(specs.t100))
                                  : i == A && g == C ? TogetherWith(FadeIn(), FadeOut(specs.t500))
                                  : i == B && g == C ? TogetherWith(FadeIn(), FadeOut(specs.t800))
                                                     : TogetherWith(FadeIn(), FadeOut());
            if (i == A) exitForA = spec.exit;
            if (i == B) exitForB = spec.exit;
            return spec;
        });
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { state.AnimateTo(B); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(FadeSpec(exitForA) == specs.t100);
    // A already exits towards B: its exit is not re-evaluated.
    rule.RunOnIdle([&] { state.AnimateTo(C); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    rule.OnNodeWithTag("content_C").AssertIsDisplayed();
    rule.OnNodeWithTag("content_A").AssertIsDisplayed();
    rule.OnNodeWithTag("content_B").AssertIsDisplayed();
    CHECK(FadeSpec(exitForA) == specs.t100);
    CHECK(FadeSpec(exitForB) == specs.t800);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    rule.OnNodeWithTag("content_C").AssertIsDisplayed();
    rule.OnNodeWithTag("content_A").AssertDoesNotExist();
    rule.OnNodeWithTag("content_B").AssertDoesNotExist();
}

TEST(DeferredAnimatedContentNonMutatingNodeDoesNotReceiveStaleMutations) {
    DeferredTransitionState<std::uint64_t> state(A);
    IntOffset positionA;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [&](rt::Key k) {
            const std::uint64_t target = k.value;
            Sized(100, Tag(target), [&, target](const LayoutCoordinates& c) {
                if (target == A) positionA = IntOffset{ int(c.PositionInRoot().x), int(c.PositionInRoot().y) };
            });
        }, [](Scope&) {
            return TogetherWith(FadeIn(LinearTween(1000)) + SlideIn([](IntSize) { return IntOffset{}; }, LinearTween(1000)),
                                FadeOut(LinearTween(1000)) + SlideOut([](IntSize) { return IntOffset{}; }, LinearTween(1000)));
        }, Alignment::TopStart(), [](Scope& s) -> std::shared_ptr<MutableContentTransform> {
            if (s.initialState.value != A || s.targetState.value != B) return nullptr;
            return Both({}, [](TransformScope& ts, IntSize) { ts.SetOffset({ 100, 100 }); });
        });
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { state.Defer(B); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.RunOnIdle([&] { CHECK(positionA == (IntOffset{ 100, 100 })); });
    rule.RunOnIdle([&] { state.AnimateTo(B); });
    rule.MainClock().AdvanceTimeBy(100);
    rule.WaitForIdle();
    const IntOffset before = positionA;
    CHECK(before.x >= 80 && before.x <= 95);   // ~90 at 10% of the linear 1000 ms
    rule.RunOnIdle([&] { state.Defer(C); });   // A takes no part in B -> C
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(positionA.x < 100);
}

TEST(DeferredAnimatedContentDeferAfterExitFinishedRecoversExitState) {
    DeferredTransitionState<std::uint64_t> state(A);
    IntOffset positionA;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [&](rt::Key k) {
            const std::uint64_t target = k.value;
            Sized(100, Tag(target), [&, target](const LayoutCoordinates& c) {
                if (target == A) positionA = IntOffset{ int(c.PositionInRoot().x), int(c.PositionInRoot().y) };
            });
        }, [](Scope&) {
            return TogetherWith(SlideInHorizontally([](int) { return 100; }, LinearTween(100000)), SlideOutHorizontally([](int) { return -100; }, LinearTween(100)));
        }, Alignment::TopStart(), [](Scope&) {
            return Both([](TransformScope&, IntSize) {}, [](TransformScope&, IntSize) {});
        });
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { state.AnimateTo(B); });
    rule.MainClock().AdvanceTimeBy(5000);   // A's 100 ms exit is over
    rule.WaitForIdle();
    CHECK(positionA.x < -90);
    rule.RunOnIdle([&] { state.Defer(A); });   // predictive back
    rule.MainClock().AdvanceTimeBy(1);
    rule.WaitForIdle();
    CHECK(positionA.x < -90);   // stays where its exit left it
}

TEST(DeferredAnimatedContentManualGestureSnapsWhenIdleSpringsWhenAnimating) {
    DeferredTransitionState<std::uint64_t> state(A);
    rt::State<float> previewScale(1);
    float measuredWidthA = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [&](rt::Key k) {
            const std::uint64_t target = k.value;
            Sized(100, Tag(target), [&, target](const LayoutCoordinates& c) { if (target == A) measuredWidthA = c.BoundsInRoot().Width(); });
        }, [](Scope&) { return LinearScale(1000); }, Alignment::TopStart(), [&](Scope&) {
            return Both([&](TransformScope& ts, IntSize) { ts.SetScale(previewScale.Get()); }, [&](TransformScope& ts, IntSize) { ts.SetScale(previewScale.Get()); });
        });
    });
    rule.WaitForIdle();
    const float fullWidth = measuredWidthA;
    rule.MainClock().autoAdvance = false;
    // Idle: a hand-set value applies at once.
    rule.RunOnIdle([&] {
        state.Defer(B);
        previewScale.Set(0.5f);
    });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(Near(measuredWidthA, fullWidth * 0.5f, 1));
    rule.MainClock().autoAdvance = true;
    rule.RunOnIdle([&] {
        previewScale.Set(1);
        state.AnimateTo(A);
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    // Animating: it catches up instead.
    rule.RunOnIdle([&] { state.AnimateTo(B); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(100);
    rule.RunOnIdle([&] {
        state.Defer(A);
        previewScale.Set(0.5f);
    });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(std::abs(measuredWidthA - fullWidth * 0.5f) > 5.0f / 3);
    rule.MainClock().AdvanceTimeBy(5000);
    rule.WaitForIdle();
    CHECK(Near(measuredWidthA, fullWidth * 0.5f, 1));
}

TEST(DeferredAnimatedContentUnmutatedPropertiesDoNotJump) {
    DeferredTransitionState<std::uint64_t> state(A);
    float measuredWidth = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [&](rt::Key k) {
            if (k.value == B) Sized(100, "", [&](const LayoutCoordinates& c) { measuredWidth = c.BoundsInRoot().Width(); });
        }, [](Scope&) { return LinearScale(1000); }, Alignment::TopStart(), [](Scope&) {
            return Both([](TransformScope& ts, IntSize) { ts.SetOffset({ 100, 100 }); }, {});   // the offset only
        });
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { state.AnimateTo(B); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(500);
    rule.WaitForIdle();
    const float halfway = measuredWidth;
    CHECK(halfway > 10.0f / 3);
    rule.RunOnIdle([&] { state.Defer(A); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(measuredWidth < 200.0f / 3);   // the scale catches up, it does not snap to 1
}

TEST(DeferredAnimatedContentConsecutiveGesturesResetTransformScope) {
    DeferredTransitionState<std::uint64_t> state(C);
    rt::State<IntOffset> gestureSlide(IntOffset{});
    float measuredOffsetX = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [&](rt::Key k) {
            const std::uint64_t target = k.value;
            Sized(100, Tag(target), [&, target](const LayoutCoordinates& c) { if (target == B) measuredOffsetX = c.PositionInRoot().x; });
        }, [](Scope&) {
            return TogetherWith(SlideInHorizontally([](int w) { return -w; }, LinearTween(1000)), SlideOutHorizontally([](int w) { return -w; }, LinearTween(1000)));
        }, Alignment::TopStart(), [&](Scope& s) {
            if (s.targetState.value == B) return Both([&](TransformScope& ts, IntSize) { ts.SetOffset(gestureSlide.Get()); }, {});
            return std::make_shared<MutableContentTransform>();
        });
    });
    rule.WaitForIdle();
    rule.RunOnIdle([&] {
        gestureSlide.Set({ -80, 0 });
        state.Defer(B);
    });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { state.AnimateTo(B); });   // the hand-off runs
    rule.MainClock().AdvanceTimeByFrame();
    rule.RunOnIdle([&] { state.Defer(A); });       // a second gesture mid hand-off, no offset
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(measuredOffsetX > -20);
}

TEST(DeferredAnimatedContentEvaluatesTransitionSpecWithPendingScope) {
    DeferredTransitionState<std::uint64_t> state(A);
    std::vector<std::pair<std::uint64_t, std::uint64_t>> evaluated;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [](rt::Key) { Sized(100, ""); }, [&](Scope& s) {
            evaluated.emplace_back(s.initialState.value, s.targetState.value);
            return LinearFade(100);
        });
    });
    rule.WaitForIdle();
    rule.RunOnIdle([&] { state.AnimateTo(B); });
    rule.WaitForIdle();
    evaluated.clear();
    rule.RunOnIdle([&] { state.Defer(A); });
    rule.WaitForIdle();
    CHECK(std::find(evaluated.begin(), evaluated.end(), std::pair{ B, A }) != evaluated.end());
    CHECK(std::find(evaluated.begin(), evaluated.end(), std::pair{ A, B }) == evaluated.end());
}

TEST(DeferredAnimatedContentIdenticalContentKeyGestureAndTransitionIsStaticWithoutOffset) {
    // Page(id, instance) as id * 10 + instance; the content key is the id.
    const std::uint64_t initialPage = 31, targetPage = 32;
    DeferredTransitionState<std::uint64_t> state(initialPage);
    float measuredX = -1, measuredY = -1;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        auto transform = rt::Composition::Current()->Remember<std::shared_ptr<MutableContentTransform>>([] {
            return Both([](TransformScope& ts, IntSize) { ts.SetOffset({ -100, -100 }); }, [](TransformScope& ts, IntSize) { ts.SetOffset({ -100, -100 }); });
        });
        DeferredAnimatedContent(t, Modifier{}, [&](rt::Key) {
            Sized(100, "", [&](const LayoutCoordinates& c) {
                measuredX = c.PositionInRoot().x;
                measuredY = c.PositionInRoot().y;
            });
        }, [](Scope&) {
            return TogetherWith(SlideInHorizontally([](int) { return 500; }) + SlideInVertically([](int) { return 500; }),
                                SlideOutHorizontally([](int) { return -500; }) + SlideOutVertically([](int) { return -500; }));
        }, Alignment::TopStart(), [transform](Scope&) { return transform; }, {}, [](std::uint64_t page) { return page / 10; });
    });
    rule.WaitForIdle();
    CHECK(Near(measuredX, 0, 0.1f));
    CHECK(Near(measuredY, 0, 0.1f));
    // One content key: neither the slides nor the hand-set offset run.
    rule.RunOnIdle([&] { state.Defer(targetPage); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(Near(measuredX, 0, 0.1f));
    CHECK(Near(measuredY, 0, 0.1f));
    rule.RunOnIdle([&] { state.AnimateTo(targetPage); });
    rule.WaitForIdle();
    CHECK(Near(measuredX, 0, 0.1f));
    CHECK(Near(measuredY, 0, 0.1f));
}

TEST(DeferredAnimatedContentFromTwoMutableTransformsAppliesInitialAndTargetDuringDefer) {
    DeferredTransitionState<std::uint64_t> state(0);
    float initialX = 0, targetX = 0;
    auto initialTransform = std::make_shared<MutableTransform>();
    initialTransform->Update([](TransformScope& ts, IntSize) { ts.SetOffset({ -80, 0 }); });
    auto targetTransform = std::make_shared<MutableTransform>();
    targetTransform->Update([](TransformScope& ts, IntSize) { ts.SetOffset({ 120, 0 }); });
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [&](rt::Key k) {
            const std::uint64_t page = k.value;
            Sized(100, "", [&, page](const LayoutCoordinates& c) { (page == 0 ? initialX : targetX) = c.PositionInRoot().x; });
        }, [](Scope&) { return TogetherWith(EnterTransition::None(), ExitTransition::None()); }, Alignment::TopStart(), [&](Scope&) {
            auto m = std::make_shared<MutableContentTransform>();
            m->initialTransform = initialTransform;
            m->targetTransform = targetTransform;
            return m;
        });
    });
    rule.WaitForIdle();
    CHECK(Near(initialX, 0, 0.1f));
    rule.RunOnIdle([&] { state.Defer(1); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(Near(initialX, -80, 0.1f));
    CHECK(Near(targetX, 120, 0.1f));
}

TEST(DeferredAnimatedContentMutableTransformOverridesUnmutatedPropertiesToRestingValues) {
    DeferredTransitionState<std::uint64_t> state(A);
    rt::State<bool> useMutableTransform(true);
    float targetWidth = 0, targetOffsetX = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [&](rt::Key k) {
            const std::uint64_t page = k.value;
            Sized(100, "", [&, page](const LayoutCoordinates& c) {
                if (page == B) {
                    targetWidth = c.BoundsInRoot().Width();
                    targetOffsetX = c.PositionInRoot().x;
                }
            });
        }, [](Scope&) { return Using(LinearScale(500), SizeTransform{ false }); }, Alignment::TopStart(),
        [&](Scope&) -> std::shared_ptr<MutableContentTransform> {
            if (!useMutableTransform.Get()) return nullptr;
            return Both([](TransformScope& ts, IntSize) { ts.SetOffset({ 50, 0 }); }, {});   // the offset only
        });
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    // With a transform, B's unmutated scale rests at 1 rather than its initial 0.
    rule.RunOnIdle([&] { state.Defer(B); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(Near(targetOffsetX, 50, 1));
    CHECK(Near(targetWidth, 100, 1));
    rule.RunOnIdle([&] { state.AnimateTo(B); });   // the scale stays 1 while the offset hands off
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(100);
    rule.WaitForIdle();
    CHECK(Near(targetWidth, 100, 1));
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    // Without one, the incoming content starts from the transition's initial scale.
    rule.RunOnIdle([&] {
        useMutableTransform.Set(false);
        state.AnimateTo(A);
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { state.Defer(B); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(Near(targetWidth, 0, 1));
}

namespace {
    struct GestureDraw {
        DeferredTransitionState<std::uint64_t> state{ A };
        DrawInspection draw;
        DeferredRule rule;
        explicit GestureDraw(kiln::Function<void(TransformScope&, IntSize)> gesture, bool targetVeil = false) {
            auto transform = MakeMutableContentTransform(false, targetVeil);
            if (targetVeil) transform->TargetContentTransform(gesture);
            else transform->InitialContentTransform(gesture);
            const Dp d(targetVeil ? 200 : 100);
            rule.SetContent([this, transform, d, targetVeil] {
                Box(SizeMod({}, d, d), Alignment::TopStart(), false, [this, transform, d, targetVeil] {
                    auto& transition = RememberDeferredTransition(state);
                    DeferredAnimatedContent(transition, {}, [d, targetVeil](rt::Key k) {
                        auto m = SizeMod({}, d, d);
                        if (!targetVeil && k.value == A) m = DrawBehind(m, [](ui::DrawScope& s) { s.DrawRect(ui::Color::Red(), {}, s.GetSize()); });
                        Box(m);
                    }, [targetVeil](Scope&) { return LinearFade(targetVeil ? 1000 : 100); }, Alignment::TopStart(), [transform](Scope&) { return transform; });
                });
            });
            if (targetVeil) rule.MainClock().autoAdvance = false;
            state.Defer(B);
        }
        void Capture() {
            rule.WaitForIdle();
            draw.Capture(rule);
        }
    };
}

TEST(DeferredAnimatedContentAlphaOnlyGestureUpdatesRenderedAlphaEveryFrame) {
    rt::State<float> alpha(.5f);
    GestureDraw g([&](TransformScope& s, IntSize) { s.SetAlpha(alpha.Get()); });
    for (float v : { .5f, .2f }) {
        alpha.Set(v);
        g.Capture();
        CHECK(std::ranges::find(g.draw.layerAlphas, v) != g.draw.layerAlphas.end());
    }
}

TEST(DeferredAnimatedContentVeilOnlyGestureUpdatesRenderedVeilEveryFrame) {
    rt::State<float> alpha(.5f);
    GestureDraw g([&](TransformScope& s, IntSize) { s.SetVeil(ui::Color::Black().WithAlpha(alpha.Get())); });
    for (float v : { .5f, .2f }) {
        alpha.Set(v);
        g.Capture();
        CHECK(std::ranges::any_of(g.draw.commands, [v](const auto& c) { return c.color == ui::Color::Black().WithAlpha(v); }));
    }
}

TEST(DeferredAnimatedContentScaleGestureUpdatesRenderedScaleAndTransformOriginEveryFrame) {
    rt::State<float> scale(1);
    rt::State<TransformOrigin> origin(TransformOrigin::Center());
    GestureDraw g([&](TransformScope& s, IntSize) { s.SetScale(scale.Get()); s.SetTransformOrigin(origin.Get()); });
    auto check = [&](ui::Rect expected) {
        g.Capture();
        CHECK(std::ranges::any_of(g.draw.commands, [&](const auto& c) { return c.color == ui::Color::Red() && c.bounds == expected; }));
    };
    check({ 0, 0, 100, 100 });
    scale.Set(.5f);
    check({ 25, 25, 75, 75 });
    origin.Set({ 0, 0 });
    check({ 0, 0, 50, 50 });
}

namespace {
    void CheckCancel(bool coalesced) {
        DeferredTransitionState<std::uint64_t> state(A);
        rt::State<float, rt::NeverEqual> progress(0);
        ui::Rect outgoing, entering;
        auto transform = Both(coalesced ? kiln::Function<void(TransformScope&, IntSize)>([&](TransformScope& s, IntSize full) {
            s.SetOffset({ ui::RoundJava(-full.width / 2.f * (1 - progress.Get())), 0 });
        }) : nullptr, [&](TransformScope& s, IntSize full) {
            s.SetScale(1 - progress.Get() * .3f);
            if (!coalesced) s.SetOffset({ ui::RoundJava(full.width / 2.f * progress.Get()), 0 });
        });
        DeferredRule rule;
        rule.SetContent([&] {
            auto& t = RememberDeferredTransition(state);
            DeferredAnimatedContent(t, {}, [&](rt::Key k) {
                Sized(coalesced ? 200 : 100, Tag(k.value), [&, k](const LayoutCoordinates& c) {
                    (k.value == A ? outgoing : entering) = c.FindRootCoordinates().LocalBoundingBoxOf(c);
                });
            }, [coalesced](Scope& scope) {
                if (!coalesced) return LinearFade(100);
                return scope.targetState.value == B ? TogetherWith(SlideInHorizontally(), ScaleOut(DefaultScaleSpring(), .7f))
                                                   : TogetherWith(FadeIn(), SlideOutHorizontally());
            }, Alignment::TopStart(), [transform](Scope&) { return transform; });
        });
        const float fullWidth = outgoing.Width();
        CHECK_EQ(fullWidth, coalesced ? 200.f : 100.f);
        rule.MainClock().autoAdvance = false;
        state.Defer(B);
        rule.MainClock().AdvanceTimeByFrame();
        const auto steps = coalesced ? std::vector{ .5f, .25f, .16f, .06f, .035f, .01f, .001f, .001f } : std::vector{ .2f, .5f, .35f, .2f, .08f, 0.f };
        for (float p : steps) {
            rule.MainClock().AdvanceTimeByFrame();
            progress.Set(p);
            rule.WaitForIdle();
            if (p == .5f) CHECK_NEAR(outgoing.Width(), .85f * fullWidth, .5f);
        }
        const auto width = outgoing.Width(), left = entering.left;
        if (coalesced) CHECK_NEAR(left, -fullWidth / 2, .5f);
        state.AnimateTo(A);
        for (int i = 0; i < (coalesced ? 15 : 10); ++i) {
            rule.MainClock().AdvanceTimeByFrame();
            rule.WaitForIdle();
            CHECK(outgoing.Width() <= fullWidth + .5f && outgoing.Width() >= width - .5f);
            if (coalesced) CHECK(entering.left <= left + .5f && entering.left >= -fullWidth / 2 - .5f);
            else CHECK_NEAR(outgoing.left, 0, .5f);
        }
    }
}

TEST(DeferredAnimatedContentCancelAtRestingProgressDoesNotOvershoot) { CheckCancel(false); }
TEST(DeferredAnimatedContentCancelWithCoalescedFinalFrameDoesNotBounceOrOvershoot) { CheckCancel(true); }

TEST(DeferredAnimatedContentVeilMatchParentSizeIsPreservedDuringHandoff) {
    GestureDraw g([](TransformScope& s, IntSize) { s.SetScale(.5f); s.SetVeil(ui::Color::Red()); }, true);
    g.rule.MainClock().AdvanceTimeBy(80);
    g.rule.WaitForIdle();
    g.state.AnimateTo(B);
    g.rule.MainClock().AdvanceTimeByFrame();
    g.Capture();
    CHECK(std::ranges::any_of(g.draw.commands, [](const auto& c) {
        return c.color.Alpha() > 0 && c.bounds == (ui::Rect{ 0, 0, 200, 200 });
    }));
}

// What comes is composed but not seen while it waits, when nothing says how it should look then.
TEST(DeferredAnimatedContentIsNotSeenWhileItWaits) {
    DeferredTransitionState<std::uint64_t> state(A);
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedContent(t, Modifier{}, [](rt::Key k) {
            Box(DrawBehind(SizeMod(TestTag({}, Tag(k.value)), Dp(100), Dp(100)),
                           [b = k.value == B](ui::DrawScope& s) { s.DrawRect(b ? ui::Color::Red() : ui::Color::Blue(), {}, s.GetSize()); }));
        }, [](Scope&) { return LinearFade(100); });
    });
    rule.RunOnIdle([&] { state.Defer(B); });
    rule.WaitForIdle();
    rule.OnNodeWithTag("content_B").AssertExists();
    DrawInspection draw;
    draw.Capture(rule);
    CHECK_EQ(draw.commands.size(), 1u);
    if (!draw.commands.empty()) CHECK_EQ(draw.commands[0].color, ui::Color::Blue());
}

// The same from C, C++ and Rust, where a transform with nothing in it is none.
TEST(DeferredTransitionContentIsNotSeenWhileItWaits) {
    DeferredStates* states = nullptr;
    DeferredRule rule;
    rule.SetContent([&] {
        states = &RememberDeferredStates(1);
        DeferredTransitionContent(RememberDeferredStateTransition(*states), {}, [](std::int64_t k) {
            Box(DrawBehind(SizeMod({}, Dp(100), Dp(100)),
                           [b = k == 2](ui::DrawScope& s) { s.DrawRect(b ? ui::Color::Red() : ui::Color::Blue(), {}, s.GetSize()); }));
        });
    });
    rule.RunOnIdle([&] { states->Defer(2); });
    rule.WaitForIdle();
    DrawInspection draw;
    draw.Capture(rule);
    CHECK_EQ(draw.commands.size(), 1u);
    if (!draw.commands.empty()) CHECK_EQ(draw.commands[0].color, ui::Color::Blue());
}
