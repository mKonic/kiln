// compose animation's CapturedAnimatedVisibilityTest, ported on ComposeUiTest.
#include "Check.h"
#include "DrawInspection.h"
#include "kiln/foundation/Draw.h"
#include "kiln/foundation/GraphicsLayer.h"

#include "kiln/animation/Easing.h"
#include "kiln/animation/Spec.h"
#include "kiln/foundation/AnimatedVisibility.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/Transition.h"
#include "kiln/test/ComposeUiTest.h"

#include <cmath>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::test;
using ui::Dp;
using ui::Modifier;

namespace {
    // DisposableEffect(Unit) { present = true; onDispose { present = false } }
    void Presence(bool* present) {
        rt::Composition::Current()->DisposableEffect({}, [present] {
            *present = true;
            return kiln::Function<void()>([present] { *present = false; });
        });
    }
    void Content(bool* present) {
        Presence(present);
        Box(SizeMod(Modifier{}, Dp(100), Dp(100)));
    }
    IntOffset Rounded(ui::Offset o) { return { int(std::lround(o.x)), int(std::lround(o.y)) }; }
}

TEST(CapturedAnimatedVisibilityDisposesContentImmediatelyOnExit) {
    rt::State<bool> visible(true);
    bool present = false;
    ComposeUiTest rule;
    rule.SetContent([&] {
        CapturedAnimatedVisibility(visible.Get(), Modifier{}, [&] { Content(&present); }, FadeIn(anim::Tween(160)), FadeOut(anim::Tween(160)));
    });
    CHECK(present);
    rule.MainClock().autoAdvance = false;
    visible.Set(false);
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(!present);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
}

TEST(CapturedAnimatedVisibilityFadingOutReplaysDisposedContent) {
    rt::State<bool> visible(true);
    bool present = false;
    DrawInspection draw;
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        const auto square = [](ui::Color color) {
            return DrawBehind(SizeMod({}, Dp(40), Dp(40)), [color](ui::DrawScope& d) { d.DrawRect(color, {}, d.GetSize()); });
        };
        Box(square(ui::Color::White()), Alignment::TopStart(), false, [&, square] {
            CapturedAnimatedVisibility(visible.Get(), {}, [&, square] {
                Presence(&present);
                Box(square(ui::Color::Red()));
            }, EnterTransition::None(), FadeOut(anim::Tween(160, 0, anim::Linear())));
        });
    });
    auto checkDraw = [&](bool red) {
        draw.Capture(rule);
        CHECK_EQ(draw.commands.size(), red ? 2u : 1u);
        if (!draw.commands.empty()) CHECK_EQ(draw.commands.front().color, ui::Color::White());
        if (red && draw.commands.size() == 2) CHECK_EQ(draw.commands.back().color, ui::Color::Red());
        for (const auto& cmd : draw.commands) CHECK_EQ(cmd.bounds, (ui::Rect{ 0, 0, 40, 40 }));
    };
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(present);
    checkDraw(true);
    CHECK(std::ranges::all_of(draw.layerAlphas, [](float a) { return a == 1; }));
    visible.Set(false);
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(!present);
    rule.MainClock().AdvanceTimeBy(96);   // start frame + 80 ms, halfway through the exit
    checkDraw(true);
    CHECK(std::ranges::find(draw.layerAlphas, .5f) != draw.layerAlphas.end());
    rule.MainClock().AdvanceTimeBy(100);
    rule.WaitForIdle();
    checkDraw(false);
}

TEST(CapturedAnimatedVisibilityFreezesTheLastChildLayerOnExit) {
    rt::State<bool> visible(true);
    rt::State<ui::Color> tint(ui::Color::Blue());
    layer::GraphicsLayerPtr child;
    DrawInspection draw;
    ComposeUiTest rule;
    rule.SetContent([&] {
        CapturedAnimatedVisibility(visible.Get(), {}, [&] {
            child = layer::RememberGraphicsLayer();
            Box(DrawBehind(SizeMod({}, Dp(20), Dp(20)), [&](ui::DrawScope& d) {
                const auto color = tint.Get();
                child->Record(d, d.Direction(), { 20, 20 }, [color](ui::DrawScope& s) { s.DrawRect(color, {}, s.GetSize()); });
                layer::DrawLayer(d, *child);
            }));
        }, EnterTransition::None(), FadeOut(anim::Tween(160, 0, anim::Linear())));
    });
    auto check = [&](ui::Color expected) {
        draw.Capture(rule);
        CHECK_EQ(draw.commands.size(), 1u);
        if (!draw.commands.empty()) CHECK_EQ(draw.commands.front().color, expected);
    };
    check(ui::Color::Blue());
    tint.Set(ui::Color::Red());
    rule.WaitForIdle();
    check(ui::Color::Red());
    rule.MainClock().autoAdvance = false;
    visible.Set(false);
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(child->IsReleased());
    tint.Set(ui::Color::Green());
    rule.MainClock().AdvanceTimeBy(96);
    check(ui::Color::Red());
}

TEST(CapturedAnimatedVisibilityMutableTransitionState) {
    MutableTransitionState<bool> visibleState(false);
    bool present = false;
    ComposeUiTest rule;
    rule.SetContent([&] {
        CapturedAnimatedVisibility(visibleState, Modifier{}, [&] { Content(&present); }, FadeIn(anim::Tween(160)), FadeOut(anim::Tween(160)));
    });
    CHECK(!present);
    CHECK(visibleState.IsIdle());
    CHECK(!visibleState.CurrentState());
    CHECK(!visibleState.TargetState());
    visibleState.SetTargetState(true);
    rule.WaitForIdle();
    CHECK(present);
    CHECK(visibleState.IsIdle());
    CHECK(visibleState.CurrentState());
    rule.MainClock().autoAdvance = false;
    visibleState.SetTargetState(false);
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(!present);
    rule.MainClock().AdvanceTimeBy(200);
    rule.WaitForIdle();
    CHECK(visibleState.IsIdle());
    CHECK(!visibleState.CurrentState());
    CHECK(!visibleState.TargetState());
}

TEST(CapturedAnimatedVisibilityMutableTransitionStateInitialTrue) {
    MutableTransitionState<bool> visibleState(true);
    bool present = false;
    ComposeUiTest rule;
    rule.SetContent([&] {
        CapturedAnimatedVisibility(visibleState, Modifier{}, [&] { Content(&present); }, FadeIn(anim::Tween(160)), FadeOut(anim::Tween(160)));
    });
    CHECK(present);
    CHECK(visibleState.IsIdle());
    CHECK(visibleState.CurrentState());
    CHECK(visibleState.TargetState());
}

TEST(CapturedAnimatedVisibilityInterruptExitWithEnter) {
    MutableTransitionState<bool> visibleState(true);
    bool present = false;
    ComposeUiTest rule;
    rule.SetContent([&] {
        CapturedAnimatedVisibility(visibleState, Modifier{}, [&] { Content(&present); }, FadeIn(anim::Tween(160)), FadeOut(anim::Tween(160)));
    });
    CHECK(present);
    rule.MainClock().autoAdvance = false;
    visibleState.SetTargetState(false);
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(!present);
    CHECK(!visibleState.IsIdle());
    rule.MainClock().AdvanceTimeBy(80);
    CHECK(!present);
    // Interrupted by an enter: the content composes at once.
    visibleState.SetTargetState(true);
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(present);
    CHECK(!visibleState.IsIdle());
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(visibleState.IsIdle());
    CHECK(visibleState.CurrentState());
    CHECK(visibleState.TargetState());
    CHECK(present);
}

TEST(CapturedAnimatedVisibilityInterruptEnterWithExit) {
    MutableTransitionState<bool> visibleState(false);
    bool present = false;
    ComposeUiTest rule;
    rule.SetContent([&] {
        CapturedAnimatedVisibility(visibleState, Modifier{}, [&] { Content(&present); }, FadeIn(anim::Tween(160)), FadeOut(anim::Tween(160)));
    });
    CHECK(!present);
    rule.MainClock().autoAdvance = false;
    visibleState.SetTargetState(true);
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(present);
    rule.MainClock().AdvanceTimeBy(80);
    CHECK(present);
    CHECK(!visibleState.IsIdle());
    visibleState.SetTargetState(false);
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(!present);
    rule.MainClock().AdvanceTimeBy(200);
    rule.WaitForIdle();
    CHECK(visibleState.IsIdle());
    CHECK(!visibleState.CurrentState());
    CHECK(!visibleState.TargetState());
    CHECK(!present);
}

TEST(CapturedAnimatedVisibilityInLookaheadScope) {
    std::vector<IntSize> lookaheadSizes;
    rt::State<bool> visible(true);
    bool present = false;
    ComposeUiTest rule;   // density 1
    rule.SetContent([&] {
        foundation::LookaheadScope([&](ui::LookaheadScope&) {
            Box(LayoutMod(Modifier{}, [&](MeasureScope& s, Measurable& m, const Constraints& c) {
                Placeable& p = m.Measure(c);
                if (s.IsLookingAhead()) lookaheadSizes.push_back({ p.Width(), p.Height() });
                Placeable* pp = &p;
                return s.Layout(p.Width(), p.Height(), [pp](PlacementScope& place) { place.Place(*pp, 0, 0); });
            }), Alignment::TopStart(), false, [&] {
                CapturedAnimatedVisibility(visible.Get(), Modifier{}, [&] {
                    Presence(&present);
                    Box(SizeMod(Modifier{}, Dp(200), Dp(100)));
                }, ExpandVertically(anim::Tween(160)), ShrinkVertically(anim::Tween(160)));
            });
        });
    });
    rule.RunOnIdle([&] {
        CHECK(visible.Peek());
        CHECK(present);
        CHECK(!lookaheadSizes.empty());
        for (IntSize s : lookaheadSizes) CHECK(s == (IntSize{ 200, 100 }));
        lookaheadSizes.clear();
        rule.MainClock().autoAdvance = false;
        visible.Set(false);
    });
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(!present);
    rule.RunOnIdle([&] {
        CHECK(!visible.Peek());
        CHECK(!lookaheadSizes.empty());
        for (IntSize s : lookaheadSizes) CHECK(s == (IntSize{ 0, 0 }));
    });
}

TEST(CapturedAnimatedVisibilitySiblingLookaheadInColumn) {
    rt::State<bool> visible(true);
    std::optional<ui::Offset> siblingLookahead, siblingApproach;
    ComposeUiTest rule;
    rule.SetContent([&] {
        foundation::LookaheadScope([&](ui::LookaheadScope& scope) {
            ui::LookaheadScope* sp = &scope;
            Column(Modifier{}, [&, sp] {
                CapturedAnimatedVisibility(visible.Get(), Modifier{}, [] { Box(SizeMod(Modifier{}, Dp(200), Dp(100))); },
                                           ExpandVertically(anim::Tween(160, 0, anim::Linear())), ShrinkVertically(anim::Tween(160, 0, anim::Linear())));
                Box(LayoutMod(SizeMod(Modifier{}, Dp(200), Dp(50)), [&, sp](MeasureScope& s, Measurable& m, const Constraints& c) {
                    Placeable& p = m.Measure(c);
                    const bool lookingAhead = s.IsLookingAhead();
                    Placeable* pp = &p;
                    return s.Layout(p.Width(), p.Height(), [&, sp, pp, lookingAhead](PlacementScope& place) {
                        if (place.Coordinates()) {
                            const ui::LayoutCoordinates scopeCoords = sp->LookaheadScopeCoordinates(place);
                            if (lookingAhead) siblingLookahead = sp->LocalLookaheadPositionOf(scopeCoords, *place.Coordinates());
                            else siblingApproach = scopeCoords.LocalPositionOf(*place.Coordinates());
                        }
                        place.Place(*pp, 0, 0);
                    });
                }));
            });
        });
    });
    rule.RunOnIdle([&] {
        CHECK(siblingLookahead && Rounded(*siblingLookahead) == (IntOffset{ 0, 100 }));
        CHECK(siblingApproach && Rounded(*siblingApproach) == (IntOffset{ 0, 100 }));
    });
    rule.MainClock().autoAdvance = false;
    visible.Set(false);
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    // The lookahead target jumps to the destination.
    CHECK(Rounded(*siblingLookahead) == (IntOffset{ 0, 0 }));
    // Half of the 160 ms shrink.
    rule.MainClock().AdvanceTimeBy(80);
    CHECK(Rounded(*siblingApproach) == (IntOffset{ 0, 50 }));
    rule.MainClock().AdvanceTimeBy(100);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(Rounded(*siblingLookahead) == (IntOffset{ 0, 0 }));
    CHECK(Rounded(*siblingApproach) == (IntOffset{ 0, 0 }));
}

TEST(CapturedAnimatedVisibilityInterruptExitWithNewSize) {
    rt::State<bool> visible(true);
    rt::State<float> contentHeight(100);
    int measuredHeight = 0;
    bool present = false;
    ComposeUiTest rule;
    rule.SetContent([&] {
        Box(LayoutMod(Modifier{}, [&](MeasureScope& s, Measurable& m, const Constraints& c) {
            Placeable& p = m.Measure(c);
            measuredHeight = p.Height();
            Placeable* pp = &p;
            return s.Layout(p.Width(), p.Height(), [pp](PlacementScope& place) { place.Place(*pp, 0, 0); });
        }), Alignment::TopStart(), false, [&] {
            CapturedAnimatedVisibility(visible.Get(), Modifier{}, [&] {
                Presence(&present);
                Box(SizeMod(Modifier{}, Dp(100), Dp(contentHeight.Get())));
            }, ExpandVertically(anim::Tween(160, 0, anim::Linear())), ShrinkVertically(anim::Tween(160, 0, anim::Linear())));
        });
    });
    rule.RunOnIdle([&] {
        CHECK(present);
        CHECK_EQ(measuredHeight, 100);
    });
    rule.MainClock().autoAdvance = false;
    visible.Set(false);
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(!present);
    rule.MainClock().AdvanceTimeBy(80);
    CHECK_EQ(measuredHeight, 50);
    // Back in, at a new size.
    visible.Set(true);
    contentHeight.Set(200);
    rule.MainClock().AdvanceTimeByFrame();
    CHECK(present);
    rule.MainClock().AdvanceTimeBy(200);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(present);
    CHECK_EQ(measuredHeight, 200);
}
