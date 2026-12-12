// compose animation's DeferredAnimatedVisibilityTest, ported on ComposeUiTest (density 1).
// The velocity samples use the test clock (testTimeSource = mainClock.currentTime).
#include "Check.h"

#include "kiln/animation/Easing.h"
#include "kiln/animation/Spec.h"
#include "kiln/foundation/AnimatedVisibility.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/foundation/Transition.h"
#include "kiln/foundation/detail/SharedMutableTransformState.h"
#include "kiln/test/ComposeUiTest.h"

#include <cmath>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::test;
using ui::Dp;
using ui::Modifier;

namespace {
    // setUp / tearDown: the hand-off velocities sample the test clock.
    struct DeferredRule : ComposeUiTest {
        DeferredRule() { kiln::foundation::detail::TestTimeSource() = [this] { return MainClock().CurrentTime(); }; }
        ~DeferredRule() { kiln::foundation::detail::TestTimeSource() = {}; }
    };
    void Presence(rt::State<bool>* composed) {
        rt::Composition::Current()->DisposableEffect({}, [composed] {
            composed->Set(true);
            return kiln::Function<void()>([composed] { composed->Set(false); });
        });
    }
    void OnDispose(rt::State<bool>* disposed) {
        rt::Composition::Current()->DisposableEffect({}, [disposed] { return kiln::Function<void()>([disposed] { disposed->Set(true); }); });
    }
    const auto Identity = [](const bool& v) { return v; };
    anim::SpecPtr LinearTween(int ms) { return anim::Tween(ms, 0, anim::Linear()); }
    Transition<EnterExitState>& ScopeTransition() { return *rt::Composition::Current()->Read(LocalAnimatedVisibilityScope)->transition; }
    bool Near(float a, float b, float delta) { return std::abs(a - b) <= delta; }
    // A 100 x 100 box whose root bounds `observe` sees.
    void Square(kiln::Function<void(const LayoutCoordinates&)> observe, const char* tag = nullptr) {
        Modifier m = SizeMod(Modifier{}, Dp(100), Dp(100));
        if (tag) m = TestTag(std::move(m), tag);
        Box(OnGloballyPositioned(std::move(m), std::move(observe)));
    }
}

TEST(DeferredAnimatedVisibilityEnterGateClosedDefersAnimationUntilReady) {
    DeferredTransitionState<bool> state(false);
    rt::State<bool> composed(false);
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedVisibility<bool>(t, Identity, Modifier{}, [&] {
            Box(TestTag(SizeMod(Modifier{}, Dp(100), Dp(100)), "content"));
            Presence(&composed);
        }, FadeIn(LinearTween(100)), FadeOut(LinearTween(100)));
    });
    rule.OnNodeWithTag("content").AssertDoesNotExist();
    CHECK(!composed.Peek());
    // Shown, but the gate held: composed for preparation, not animating.
    rule.RunOnIdle([&] { state.Defer(true); });
    rule.WaitForIdle();
    CHECK(composed.Peek());
    rule.OnNodeWithTag("content").AssertExists();
    rule.RunOnIdle([&] { state.AnimateTo(true); });
    rule.MainClock().AdvanceTimeBy(50);
    rule.OnNodeWithTag("content").AssertExists();
    rule.MainClock().AdvanceTimeBy(200);
    rule.OnNodeWithTag("content").AssertIsDisplayed();
}

TEST(DeferredAnimatedVisibilityExitGateClosedHoldsContentUntilReady) {
    DeferredTransitionState<bool> state(true);
    rt::State<bool> composed(false);
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedVisibility<bool>(t, Identity, Modifier{}, [&] {
            Box(TestTag(SizeMod(Modifier{}, Dp(100), Dp(100)), "content"));
            Presence(&composed);
        }, FadeIn(anim::Tween(100)), FadeOut(anim::Tween(100)));
    });
    rule.WaitForIdle();
    CHECK(composed.Peek());
    rule.RunOnIdle([&] { state.Defer(false); });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    rule.MainClock().AdvanceTimeBy(500);   // past the tween
    CHECK(composed.Peek());
    rule.OnNodeWithTag("content").AssertIsDisplayed();
    rule.RunOnIdle([&] { state.AnimateTo(false); });
    rule.MainClock().AdvanceTimeBy(200);
    rule.WaitForIdle();
    CHECK(!composed.Peek());
    rule.OnNodeWithTag("content").AssertIsNotDisplayed();
}

TEST(DeferredAnimatedVisibilityEnterGateFlappingCannotCloseOnceStarted) {
    DeferredTransitionState<bool> state(false);
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedVisibility<bool>(t, Identity, Modifier{}, [] { Box(TestTag(SizeMod(Modifier{}, Dp(100), Dp(100)), "content")); },
                                         FadeIn(LinearTween(1000)));
    });
    rule.RunOnIdle([&] { state.Defer(true); });
    rule.WaitForIdle();
    rule.RunOnIdle([&] { state.AnimateTo(true); });
    rule.MainClock().AdvanceTimeBy(100);
    // Closing the gate mid-animation does not stop it.
    rule.RunOnIdle([&] { state.Defer(true); });
    rule.MainClock().AdvanceTimeBy(1000);
    rule.OnNodeWithTag("content").AssertIsDisplayed();
}

TEST(DeferredAnimatedVisibilityExitGateFlappingCannotCloseOnceStarted) {
    DeferredTransitionState<bool> state(true);
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedVisibility<bool>(t, Identity, Modifier{}, [] { Box(TestTag(SizeMod(Modifier{}, Dp(100), Dp(100)), "content")); },
                                         FadeIn() + ExpandIn(), FadeOut(anim::Tween(100)));
    });
    rule.RunOnIdle([&] { state.Defer(false); });
    rule.WaitForIdle();
    rule.RunOnIdle([&] { state.AnimateTo(false); });
    rule.MainClock().AdvanceTimeBy(100);
    rule.RunOnIdle([&] { state.Defer(false); });
    rule.MainClock().AdvanceTimeBy(1000);
    rule.OnNodeWithTag("content").AssertIsNotDisplayed();
}

TEST(DeferredAnimatedVisibilityChildStateRemainsPreEnterDuringPreparation) {
    DeferredTransitionState<bool> state(false);
    std::optional<EnterExitState> currentState;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedVisibility<bool>(t, Identity, Modifier{}, [&] {
            currentState = ScopeTransition().CurrentState();
            Box(TestTag(SizeMod(Modifier{}, Dp(100), Dp(100)), "content"));
        });
    });
    rule.RunOnIdle([&] { state.Defer(true); });
    rule.WaitForIdle();
    CHECK(currentState == EnterExitState::PreEnter);
    rule.RunOnIdle([&] { state.AnimateTo(true); });
    rule.MainClock().AdvanceTimeBy(50);
    CHECK(currentState == EnterExitState::PreEnter);   // while animating
    rule.MainClock().AdvanceTimeBy(1000);
    rule.WaitForIdle();
    CHECK(currentState == EnterExitState::Visible);
}

TEST(DeferredAnimatedVisibilitySizeHeldAtInitialStateDuringPreparation) {
    DeferredTransitionState<bool> state(false);
    IntSize size{};
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedVisibility<bool>(t, Identity, OnGloballyPositioned(Modifier{}, [&](const LayoutCoordinates& c) { size = c.Size(); }),
                                         [] { Box(SizeMod(Modifier{}, Dp(100), Dp(100))); },
                                         ExpandIn(LinearTween(100), Alignment::BottomEnd(), true, [](IntSize) { return IntSize{}; }));
    });
    rule.RunOnIdle([&] { state.Defer(true); });
    rule.WaitForIdle();
    CHECK(size == (IntSize{ 0, 0 }));   // expandIn's initial size
    rule.RunOnIdle([&] { state.AnimateTo(true); });
    rule.MainClock().autoAdvance = false;
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeBy(50);
    CHECK(size.width > 0 && size.height > 0);
    rule.MainClock().AdvanceTimeBy(100);
    CHECK(size == (IntSize{ 100, 100 }));
}

TEST(DeferredAnimatedVisibilityInterruptionDeferredWhileGateClosed) {
    DeferredTransitionState<bool> state(false);
    IntSize size{};
    rt::State<bool> disposed(false);
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        DeferredAnimatedVisibility<bool>(t, Identity, OnGloballyPositioned(Modifier{}, [&](const LayoutCoordinates& c) { size = c.Size(); }), [&] {
            Box(TestTag(SizeMod(Modifier{}, Dp(100), Dp(100)), "content"));
            OnDispose(&disposed);
        }, ExpandIn(LinearTween(100), Alignment::BottomEnd(), true, [](IntSize) { return IntSize{}; }),
           ShrinkOut(LinearTween(100), Alignment::BottomEnd(), true, [](IntSize) { return IntSize{}; }));
    });
    // Half way in.
    rule.RunOnIdle([&] { state.AnimateTo(true); });
    rule.MainClock().autoAdvance = false;
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeBy(50);
    const int halfSize = size.width;
    CHECK(halfSize > 0);
    // Hidden with the exit gate closed: the enter goes on.
    rule.RunOnIdle([&] { state.Defer(false); });
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(20);
    CHECK(size.width > halfSize);
    // The gate opens: it shrinks.
    rule.RunOnIdle([&] { state.AnimateTo(false); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    const int sizeBeforeExit = size.width;
    rule.MainClock().AdvanceTimeBy(20);
    CHECK(size.width < sizeBeforeExit);
    rule.MainClock().AdvanceTimeBy(200);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    rule.OnNodeWithTag("content").AssertDoesNotExist();
    CHECK(disposed.Peek());
}

TEST(DeferredAnimatedVisibilityPreviewScaleSustainedWithoutScaleTransitions) {
    DeferredTransitionState<bool> state(true);
    rt::State<float> previewScale(1);
    float measuredWidth = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        auto& transform = rt::Composition::Current()->Remember<std::shared_ptr<MutableTransform>>([&] {
            auto m = std::make_shared<MutableTransform>();
            m->Update([&](TransformScope& s, IntSize) { if (state.PendingTargetState()) s.SetScale(previewScale.Get()); });
            return m;
        });
        // No scale in either transition.
        DeferredAnimatedVisibility<bool>(t, Identity, Modifier{}, [&] { Square([&](const LayoutCoordinates& c) { measuredWidth = c.BoundsInRoot().Width(); }); },
                                         FadeIn(anim::Tween(160)), FadeOut(anim::Tween(160)), transform);
    });
    rule.WaitForIdle();
    const float initialWidth = measuredWidth;
    CHECK(initialWidth > 0);
    rule.RunOnIdle([&] { state.Defer(false); });   // a back gesture
    rule.MainClock().AdvanceTimeByFrame();
    rule.RunOnIdle([&] { previewScale.Set(0.5f); });
    rule.WaitForIdle();
    CHECK(Near(measuredWidth, initialWidth * 0.5f, 1));
    rule.RunOnIdle([&] { state.AnimateTo(state.PendingTargetState().value_or(state.TargetState())); });   // lifted
    rule.MainClock().AdvanceTimeBy(80);
    rule.WaitForIdle();
    // Sustained (within the velocity it absorbs).
    CHECK(Near(measuredWidth, initialWidth * 0.5f, 5));
    rule.MainClock().AdvanceTimeBy(1000);
    rule.WaitForIdle();
}

TEST(DeferredAnimatedVisibilityPreviewOffsetSustainedWithoutOffsetTransitions) {
    DeferredTransitionState<bool> state(true);
    rt::State<int> previewOffset(0);
    int measuredX = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        auto& transform = rt::Composition::Current()->Remember<std::shared_ptr<MutableTransform>>([&] {
            auto m = std::make_shared<MutableTransform>();
            m->offsetVelocityProvider = [] { return ui::Offset{}; };
            m->Update([&](TransformScope& s, IntSize) { if (state.PendingTargetState()) s.SetOffset({ previewOffset.Get(), 0 }); });
            return m;
        });
        DeferredAnimatedVisibility<bool>(t, Identity, Modifier{}, [&] { Square([&](const LayoutCoordinates& c) { measuredX = int(c.PositionInRoot().x); }); },
                                         FadeIn(anim::Tween(160)), FadeOut(anim::Tween(160)), transform);
    });
    rule.WaitForIdle();
    CHECK_EQ(measuredX, 0);
    rule.RunOnIdle([&] { state.Defer(false); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.RunOnIdle([&] { previewOffset.Set(50); });
    rule.WaitForIdle();
    CHECK_EQ(measuredX, 50);
    rule.RunOnIdle([&] { state.AnimateTo(state.PendingTargetState().value_or(state.TargetState())); });
    rule.MainClock().AdvanceTimeBy(80);
    rule.WaitForIdle();
    CHECK_EQ(measuredX, 50);   // sustained
    rule.MainClock().AdvanceTimeBy(1000);
    rule.WaitForIdle();
}

TEST(DeferredAnimatedVisibilityPreviewScaleHandsOffToExitTransition) {
    DeferredTransitionState<bool> state(true);
    rt::State<float> previewScale(1);
    float measuredWidth = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        auto& transform = rt::Composition::Current()->Remember<std::shared_ptr<MutableTransform>>([&] {
            auto m = std::make_shared<MutableTransform>();
            m->Update([&](TransformScope& s, IntSize) { if (state.PendingTargetState()) s.SetScale(previewScale.Get()); });
            return m;
        });
        DeferredAnimatedVisibility<bool>(t, Identity, Modifier{}, [&] { Square([&](const LayoutCoordinates& c) { measuredWidth = c.BoundsInRoot().Width(); }, "content"); },
                                         ScaleIn(anim::Tween(160)), ScaleOut(anim::Tween(160), 0.0f), transform);
    });
    rule.WaitForIdle();
    const float initialWidth = measuredWidth;
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { state.Defer(false); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    rule.RunOnIdle([&] { previewScale.Set(0.5f); });
    rule.WaitForIdle();
    CHECK(Near(measuredWidth, initialWidth * 0.5f, 1));
    rule.RunOnIdle([&] { state.AnimateTo(state.PendingTargetState().value_or(state.TargetState())); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(80);
    rule.MainClock().AdvanceTimeByFrame();
    // From 0.5 down towards 0.
    CHECK(measuredWidth < initialWidth * 0.5f && measuredWidth > 0);
    rule.MainClock().AdvanceTimeBy(1000);
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    rule.OnNodeWithTag("content").AssertDoesNotExist();
}

TEST(DeferredAnimatedVisibilityPreviewOffsetHandsOffToEnterTransition) {
    DeferredTransitionState<bool> state(false);
    rt::State<int> previewOffset(0);
    int measuredX = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        auto& transform = rt::Composition::Current()->Remember<std::shared_ptr<MutableTransform>>([&] {
            auto m = std::make_shared<MutableTransform>();
            m->Update([&](TransformScope& s, IntSize) { if (state.PendingTargetState()) s.SetOffset({ previewOffset.Get(), 0 }); });
            return m;
        });
        DeferredAnimatedVisibility<bool>(t, Identity, Modifier{}, [&] { Square([&](const LayoutCoordinates& c) { measuredX = int(c.PositionInRoot().x); }, "content"); },
                                         SlideInHorizontally([](int) { return 200; }, anim::Tween(160)),
                                         SlideOutHorizontally([](int) { return 200; }, anim::Tween(160)), transform);
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { state.Defer(true); });
    rule.WaitForIdle();
    rule.RunOnIdle([&] { previewOffset.Set(100); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK_EQ(measuredX, 100);   // the slide would start at 200; the preview says 100
    rule.RunOnIdle([&] { state.AnimateTo(state.PendingTargetState().value_or(state.TargetState())); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(80);
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(measuredX < 100 && measuredX > 0);   // from 100 towards rest
    rule.MainClock().AdvanceTimeBy(1000);
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK_EQ(measuredX, 0);
}

TEST(DeferredAnimatedVisibilityMidAnimationDeferCombinesTransformAndTransition) {
    DeferredTransitionState<bool> state(false);
    rt::State<float> previewScale(1);
    float measuredWidth = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        auto& transform = rt::Composition::Current()->Remember<std::shared_ptr<MutableTransform>>([&] {
            auto m = std::make_shared<MutableTransform>();
            m->Update([&](TransformScope& s, IntSize) { if (state.PendingTargetState()) s.SetScale(previewScale.Get()); });
            return m;
        });
        DeferredAnimatedVisibility<bool>(t, Identity, Modifier{}, [&] { Square([&](const LayoutCoordinates& c) { measuredWidth = c.BoundsInRoot().Width(); }); },
                                         ScaleIn(LinearTween(1000), 0.0f), ScaleOut(LinearTween(1000), 0.0f), transform);
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { state.AnimateTo(true); });
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(500);
    rule.WaitForIdle();
    const float full = 100;
    const float mid = measuredWidth;
    CHECK(Near(mid, full / 2, full * 0.1f));
    // Back towards hidden, held: the preview scales the still-growing content down.
    rule.RunOnIdle([&] {
        previewScale.Set(0.5f);
        state.Defer(false);
    });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    const float withPreview1 = measuredWidth;
    CHECK(withPreview1 < full * 0.55f);
    rule.MainClock().AdvanceTimeByFrame();
    const float withPreview2 = measuredWidth;
    CHECK(withPreview2 <= withPreview1);
}

namespace {
    // A remembered MutableTransform setting the scale (while a target is pending, if `onlyPending`;
    // and while `apply` holds, if given).
    std::shared_ptr<MutableTransform> RememberScaleTransform(DeferredTransitionState<bool>& state, rt::State<float>& previewScale, bool onlyPending,
                                                             rt::State<bool>* apply = nullptr) {
        return rt::Composition::Current()->Remember<std::shared_ptr<MutableTransform>>([&state, &previewScale, onlyPending, apply] {
            auto m = std::make_shared<MutableTransform>();
            m->Update([&state, &previewScale, onlyPending, apply](TransformScope& s, IntSize) {
                if ((!onlyPending || state.PendingTargetState()) && (!apply || apply->Get())) s.SetScale(previewScale.Get());
            });
            return m;
        });
    }
}

TEST(DeferredAnimatedVisibilityDoublePreviewDoesNotSnap) {
    DeferredTransitionState<bool> state(true);
    rt::State<float> previewScale(1);
    rt::State<bool> applyScalePreview(true);
    float measuredWidth = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        auto transform = RememberScaleTransform(state, previewScale, true, &applyScalePreview);
        DeferredAnimatedVisibility<bool>(t, Identity, Modifier{}, [&] { Square([&](const LayoutCoordinates& c) { measuredWidth = c.BoundsInRoot().Width(); }); },
                                         FadeIn(anim::Tween(160)), FadeOut(anim::Tween(160)), transform);
    });
    rule.WaitForIdle();
    const float fullWidth = measuredWidth;
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] {
        state.Defer(false);
        previewScale.Set(0.5f);
    });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(Near(measuredWidth, fullWidth * 0.5f, 1));
    rule.RunOnIdle([&] { state.AnimateTo(state.PendingTargetState().value_or(state.TargetState())); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(80);
    rule.MainClock().AdvanceTimeByFrame();
    const float widthDuringExit = measuredWidth;
    CHECK(Near(widthDuringExit, fullWidth * 0.5f, 1));   // sustained during the exit
    // A second preview, without the scale.
    rule.RunOnIdle([&] {
        applyScalePreview.Set(false);
        state.Defer(true);
    });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    const float widthAfterSecondPreview = measuredWidth;
    rule.RunOnIdle([&] { state.AnimateTo(state.PendingTargetState().value_or(state.TargetState())); });
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(widthAfterSecondPreview < fullWidth * 0.9f);   // no snap to full width
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK_EQ(measuredWidth, fullWidth);
}

TEST(DeferredAnimatedVisibilityPreviewScaleHandoffThenInterruptedIsSeamless) {
    DeferredTransitionState<bool> state(true);
    rt::State<float> previewScale(1);
    float measuredWidth = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        auto transform = RememberScaleTransform(state, previewScale, true);
        DeferredAnimatedVisibility<bool>(t, Identity, Modifier{}, [&] { Square([&](const LayoutCoordinates& c) { measuredWidth = c.BoundsInRoot().Width(); }); },
                                         ScaleIn(LinearTween(1000), 0.0f), ScaleOut(LinearTween(1000), 0.0f), transform);
    });
    rule.WaitForIdle();
    const float fullWidth = measuredWidth;
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] {
        state.Defer(false);
        previewScale.Set(0.8f);
    });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(Near(measuredWidth, fullWidth * 0.8f, 1));
    rule.RunOnIdle([&] { state.AnimateTo(false); });
    rule.MainClock().AdvanceTimeByFrame();   // hand-off
    // 1 -> 0 from a hand-off at 0.8: half way is 0.4.
    rule.MainClock().AdvanceTimeBy(500);
    rule.WaitForIdle();
    const float before = measuredWidth;
    CHECK(Near(before, fullWidth * 0.4f, 5));
    rule.RunOnIdle([&] { state.AnimateTo(true); });   // cancelled
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    const float after = measuredWidth;
    CHECK(Near(after, before, 5));
    rule.MainClock().AdvanceTimeBy(100);
    rule.WaitForIdle();
    CHECK(measuredWidth > after);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(Near(measuredWidth, fullWidth, 1));
}

TEST(DeferredAnimatedVisibilityPreviewScaleSustainUnlessSpecifiedThenInterruptedIsSeamless) {
    DeferredTransitionState<bool> state(true);
    rt::State<float> previewScale(1);
    float measuredWidth = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        auto transform = RememberScaleTransform(state, previewScale, false);
        // No scale in either transition.
        DeferredAnimatedVisibility<bool>(t, Identity, Modifier{}, [&] { Square([&](const LayoutCoordinates& c) { measuredWidth = c.BoundsInRoot().Width(); }); },
                                         FadeIn(LinearTween(1000)), FadeOut(LinearTween(1000)), transform);
    });
    rule.WaitForIdle();
    const float fullWidth = measuredWidth;
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] {
        state.Defer(false);
        previewScale.Set(0.8f);
    });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(Near(measuredWidth, fullWidth * 0.8f, 1));
    rule.RunOnIdle([&] { state.AnimateTo(false); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(500);
    rule.WaitForIdle();
    const float before = measuredWidth;
    CHECK(Near(before, fullWidth * 0.8f, 1));   // the exit has no scale: sustained
    rule.RunOnIdle([&] { state.AnimateTo(true); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(measuredWidth < fullWidth * 0.95f);   // no snap to 1
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(Near(measuredWidth, fullWidth, 1));
}

TEST(DeferredAnimatedVisibilityPreviewScaleUnspecifiedEnterThenInterruptedIsSeamless) {
    DeferredTransitionState<bool> state(false);
    rt::State<float> previewScale(1);
    float measuredWidth = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        auto transform = RememberScaleTransform(state, previewScale, false);
        DeferredAnimatedVisibility<bool>(t, Identity, Modifier{}, [&] { Square([&](const LayoutCoordinates& c) { measuredWidth = c.BoundsInRoot().Width(); }); },
                                         FadeIn(LinearTween(1000)), FadeOut(LinearTween(1000)), transform);
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] {
        state.Defer(true);
        previewScale.Set(0.8f);
    });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    const float fullWidth = 100;
    CHECK(Near(measuredWidth, fullWidth * 0.8f, 1));
    rule.RunOnIdle([&] { state.AnimateTo(true); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(50);
    rule.WaitForIdle();
    const float before = measuredWidth;
    rule.RunOnIdle([&] { state.AnimateTo(false); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    const float after = measuredWidth;
    CHECK(after < fullWidth * 0.95f);
    (void)before;
    // The exit has no scale: towards 1.
    rule.MainClock().AdvanceTimeBy(100);
    rule.WaitForIdle();
    CHECK(measuredWidth > after);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(Near(measuredWidth, fullWidth, 5));
}

TEST(DeferredAnimatedVisibilityPreviewScaleHandoffVelocity) {
    DeferredTransitionState<bool> state(true);
    rt::State<float> previewScale(1);
    float measuredWidth = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        auto transform = RememberScaleTransform(state, previewScale, true);
        DeferredAnimatedVisibility<bool>(t, Identity, Modifier{}, [&] { Square([&](const LayoutCoordinates& c) { measuredWidth = c.BoundsInRoot().Width(); }); },
                                         FadeIn(anim::Tween(160)), ScaleOut(anim::Spring(1.0f, anim::spring::StiffnessVeryLow)), transform);
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    const auto simulateGesture = [&](bool fast) {
        rule.RunOnIdle([&] { state.Defer(false); });
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        const std::vector<float> steps = fast ? std::vector<float>{ 0.9f, 0.7f, 0.5f } : std::vector<float>{ 0.9f, 0.8f, 0.7f, 0.6f, 0.5f };
        for (float s : steps) {
            rule.MainClock().AdvanceTimeByFrame();
            rule.RunOnIdle([&] { previewScale.Set(s); });
            rule.WaitForIdle();
        }
        const float lastGestureWidth = measuredWidth;
        rule.RunOnIdle([&] { state.AnimateTo(false); });
        for (int i = 0; i < 3; ++i) rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        return lastGestureWidth - measuredWidth;
    };
    const float dropSlow = simulateGesture(false);
    rule.MainClock().autoAdvance = true;
    rule.RunOnIdle([&] {
        previewScale.Set(1);
        state.AnimateTo(true);
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    const float dropFast = simulateGesture(true);
    CHECK(dropFast > dropSlow);
}

TEST(DeferredAnimatedVisibilityPreviewOffsetHandoffVelocity) {
    DeferredTransitionState<bool> state(true);
    rt::State<ui::Offset> previewVelocity(ui::Offset{});
    constexpr int previewOffset = 100;
    int measuredX = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        auto& transform = rt::Composition::Current()->Remember<std::shared_ptr<MutableTransform>>([&] {
            auto m = std::make_shared<MutableTransform>();
            m->offsetVelocityProvider = [&] { return previewVelocity.Peek(); };
            m->Update([&](TransformScope& s, IntSize) { if (state.PendingTargetState()) s.SetOffset({ previewOffset, 0 }); });
            return m;
        });
        DeferredAnimatedVisibility<bool>(t, Identity, Modifier{}, [&] { Square([&](const LayoutCoordinates& c) { measuredX = int(c.PositionInRoot().x); }); },
                                         FadeIn(anim::Tween(160)),
                                         SlideOutHorizontally([](int w) { return w; }, anim::Spring(1.0f, anim::spring::StiffnessVeryLow)), transform);
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    const auto run = [&] {
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        CHECK_EQ(measuredX, previewOffset);
        rule.RunOnIdle([&] { state.AnimateTo(false); });
        for (int i = 0; i < 3; ++i) rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        return measuredX;
    };
    rule.RunOnIdle([&] { state.Defer(false); });
    const int xNoVelocity = run();
    rule.MainClock().autoAdvance = true;
    rule.RunOnIdle([&] { state.AnimateTo(true); });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] {
        previewVelocity.Set({ 2000, 0 });   // fast to the right
        state.Defer(false);
    });
    const int xWithVelocity = run();
    CHECK(xWithVelocity > xNoVelocity);
}

TEST(DeferredAnimatedVisibilityPreviewScaleInterruptedByOriginalStateIsSeamless) {
    DeferredTransitionState<bool> state(true);
    rt::State<float> previewScale(1);
    float measuredWidth = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        auto transform = RememberScaleTransform(state, previewScale, true);
        DeferredAnimatedVisibility<bool>(t, Identity, Modifier{}, [&] { Square([&](const LayoutCoordinates& c) { measuredWidth = c.BoundsInRoot().Width(); }); },
                                         ScaleIn(LinearTween(1000), 0.0f), ScaleOut(LinearTween(1000), 0.0f), transform);
    });
    rule.WaitForIdle();
    const float fullWidth = measuredWidth;
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] {
        state.Defer(false);
        previewScale.Set(0.8f);
    });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(Near(measuredWidth, fullWidth * 0.8f, 1));
    // Back to the original state from the deferred phase.
    rule.RunOnIdle([&] { state.AnimateTo(true); });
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

TEST(DeferredAnimatedVisibilityInterruptedEnterDoesNotFreezeVeil) {
    DeferredTransitionState<bool> state(false);
    rt::State<bool> activeHandoff(false);
    Color capturedColor = Color::Unspecified();
    DeferredRule rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        std::shared_ptr<MutableTransform> transform;
        if (activeHandoff.Get()) {
            transform = std::make_shared<MutableTransform>();
            transform->Update([](TransformScope& s, IntSize) { s.SetScale(0.5f); });   // the scale, not the veil
        }
        DeferredAnimatedVisibility<bool>(t, Identity, Modifier{}, [&] {
            for (const auto& a : ScopeTransition().Animations())
                if (a.Label().find("veil") != std::string::npos) capturedColor = a.ValueAs<Color>();
            Box(FillMax(Modifier{}, Axis::Both));
        }, UnveilIn(LinearTween(500), Color::Black()), ExitTransition::None(), transform);
    });
    rule.RunOnIdle([&] { state.AnimateTo(true); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeBy(250);   // half transparent
    rule.WaitForIdle();
    activeHandoff.Set(true);
    rule.RunOnIdle([&] { state.Defer(false); });   // predictive back
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    activeHandoff.Set(false);
    rule.RunOnIdle([&] { state.AnimateTo(false); });   // interrupted by the exit
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    const float handoffAlpha = capturedColor.Alpha();
    rule.MainClock().AdvanceTimeBy(100);
    rule.WaitForIdle();
    CHECK(handoffAlpha > capturedColor.Alpha());   // towards transparent
}

TEST(DeferredAnimatedVisibilityMidAnimationDeferContinuesCatchUpWhenTransitionSettles) {
    DeferredTransitionState<bool> state(false);
    float measuredWidth = 0;
    DeferredRule rule;
    rule.SetContent([&] {
        auto& t = RememberDeferredTransition(state);
        auto& transform = rt::Composition::Current()->Remember<std::shared_ptr<MutableTransform>>([] {
            auto m = std::make_shared<MutableTransform>();
            m->Update([](TransformScope& s, IntSize) { s.SetScale(0.9f); });
            return m;
        });
        DeferredAnimatedVisibility<bool>(t, Identity, Modifier{}, [&] { Square([&](const LayoutCoordinates& c) { measuredWidth = c.BoundsInRoot().Width(); }); },
                                         ScaleIn(LinearTween(100), 0.0f), ScaleOut(LinearTween(100), 0.0f), transform);
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { state.AnimateTo(true); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(50);
    rule.WaitForIdle();
    const float full = 100;
    CHECK(Near(measuredWidth, full * 0.5f, full * 0.1f));
    // Deferred mid-enter with a preview of 0.9: the catch-up spring heads there.
    rule.RunOnIdle([&] { state.Defer(false); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    // The enter settles while the catch-up is still running.
    rule.MainClock().AdvanceTimeBy(32);
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeBy(32);
    rule.WaitForIdle();
    CHECK(measuredWidth < full * 0.85f);   // not snapped to 0.9
}
