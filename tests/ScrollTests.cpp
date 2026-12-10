#include "Check.h"
#include <kiln/Function.h>

#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Scroll.h"
#include "kiln/foundation/Scrollable2D.h"
#include "kiln/foundation/MutatorMutex.h"
#include "kiln/foundation/text/input/Transformations.h"
#include "kiln/foundation/Gestures.h"
#include "kiln/material3/Carousel.h"
#include "kiln/material3/ListItem.h"
#include "kiln/material3/Slider.h"
#include "kiln/material3/MaterialTheme.h"
#include "kiln/material3/Surface.h"

#include <cmath>
#include <limits>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::ui;

namespace {
    struct Harness {
        Owner owner;
        rt::Dispatcher& d = rt::Dispatcher::Main();
        rt::Composition composition{ owner.Root(), d };
        std::int64_t frameNs = 0;
        Harness() { owner.SetDensity({ 1, 1 }); owner.Config().touchSlop = 8; }
        void Run(kiln::Function<void()> content) { composition.SetContent(std::move(content)); Pump(); }
        void Pump() { composition.Recompose(); owner.MeasureAndLayout({ 100, 100 }); }
        void Touch(PointerEventType type, float x, float y, bool down, std::int64_t t) {
            RawPointerEvent e;
            e.type = type;
            e.uptimeMillis = t;
            e.pointers.push_back({ 1, { x, y }, down, PointerType::Touch, {} });
            owner.ProcessPointer(e);
            d.RunPending();
            Pump();
        }
        void Frames(int n) { for (int i = 0; i < n; ++i) { frameNs += 16'000'000; d.RunFrame(frameNs); Pump(); } }
    };

    void Tall(ScrollState& state, int items) {
        Column(VerticalScroll(FillMax(Modifier{}, Axis::Both), state), [&, items] {
            for (int i = 0; i < items; ++i) Box(SizeMod(Modifier{}, Dp(100), Dp(50)), Alignment::TopStart(), false, {}, rt::Key(i));
        });
    }
}

TEST(DragScrollsByFingerMinusSlop) {
    Harness h;
    ScrollState state;
    h.Run([&] { Tall(state, 10); });
    CHECK_EQ(state.MaxValue(), 400);   // 500 content - 100 viewport
    h.Touch(PointerEventType::Press, 50, 90, true, 0);
    h.Touch(PointerEventType::Move, 50, 70, true, 100);   // 20 up: 12 past slop
    h.Touch(PointerEventType::Move, 50, 40, true, 200);   // 30 more
    CHECK_EQ(state.Value(), 42);
    h.Touch(PointerEventType::Release, 50, 40, false, 400);   // slow: no fling
    h.Frames(5);
    CHECK_EQ(state.Value(), 42);
}

TEST(MovesBetweenFramesAllScroll) {
    // A slow frame: several MotionEvents arrive before the main loop runs again. Each one's
    // movement scrolls (Compose resumes awaitPointerEvent within the dispatch).
    Harness h;
    ScrollState state;
    h.Run([&] { Tall(state, 10); });
    const auto send = [&](PointerEventType type, float y, bool down, std::int64_t t) {
        RawPointerEvent e;
        e.type = type;
        e.uptimeMillis = t;
        e.pointers.push_back({ 1, { 50, y }, down, PointerType::Touch, {} });
        h.owner.ProcessPointer(e);
    };
    send(PointerEventType::Press, 90, true, 0);
    send(PointerEventType::Move, 80, true, 100);
    send(PointerEventType::Move, 70, true, 200);   // 20 up: 12 past slop
    send(PointerEventType::Move, 50, true, 300);
    send(PointerEventType::Move, 40, true, 400);   // 30 more
    h.d.RunPending();
    h.Pump();
    CHECK_EQ(state.Value(), 42);
}

TEST(FlingContinuesAndStopsAtTheEdge) {
    Harness h;
    ScrollState state;
    h.Run([&] { Tall(state, 10); });
    h.Touch(PointerEventType::Press, 50, 95, true, 0);
    for (int i = 1; i <= 6; ++i) h.Touch(PointerEventType::Move, 50, 95.0f - 10 * i, true, 10 * i);
    h.Touch(PointerEventType::Release, 50, 35, false, 70);
    const int afterDrag = state.Value();
    CHECK(state.IsScrollInProgress());
    h.Frames(10);
    CHECK(state.Value() > afterDrag);
    h.Frames(200);
    // 1000 px/s at density 1 flies ~194 px with the platform spline (drag was 60 - 8 slop).
    CHECK(std::abs(state.Value() - (afterDrag + 194)) <= 2);
    CHECK(!state.IsScrollInProgress());
    // A faster fling from near the end stops at the edge.
    h.Touch(PointerEventType::Press, 50, 95, true, 5000);
    for (int i = 1; i <= 6; ++i) h.Touch(PointerEventType::Move, 50, 95.0f - 15 * i, true, 5000 + 10 * i);
    h.Touch(PointerEventType::Release, 50, 5, false, 5070);
    h.Frames(200);
    CHECK_EQ(state.Value(), 400);
}

TEST(PressCatchesAFling) {
    Harness h;
    ScrollState state;
    h.Run([&] { Tall(state, 40); });
    h.Touch(PointerEventType::Press, 50, 95, true, 0);
    for (int i = 1; i <= 6; ++i) h.Touch(PointerEventType::Move, 50, 95.0f - 10 * i, true, 10 * i);
    h.Touch(PointerEventType::Release, 50, 35, false, 70);
    h.Frames(5);
    h.Touch(PointerEventType::Press, 50, 50, true, 2000);
    const int caught = state.Value();
    h.Frames(20);
    CHECK_EQ(state.Value(), caught);
    CHECK(state.IsScrollInProgress());    // the fling stopped, the finger is now dragging
    h.Touch(PointerEventType::Move, 50, 47, true, 2050);
    CHECK_EQ(state.Value(), caught + 3);  // startDragImmediately skips touch slop
    h.Touch(PointerEventType::Release, 50, 47, false, 2150);
    CHECK(!state.IsScrollInProgress());
}

TEST(NestedScrollPassesLeftoverToParent) {
    Harness h;
    ScrollState outer, inner;
    h.Run([&] {
        Column(VerticalScroll(FillMax(Modifier{}, Axis::Both), outer), [&] {
            // The height goes before verticalScroll, or the scrolled content itself is 60 tall.
            Box(VerticalScroll(Height(Modifier{}, Dp(60)), inner), Alignment::TopStart(), false, [&] {
                Box(SizeMod(Modifier{}, Dp(100), Dp(80)));   // inner can scroll 20
            });
            Box(SizeMod(Modifier{}, Dp(100), Dp(200)));
        });
    });
    CHECK_EQ(inner.MaxValue(), 20);
    h.Touch(PointerEventType::Press, 50, 50, true, 0);
    h.Touch(PointerEventType::Move, 50, 42, true, 100);    // slop
    h.Touch(PointerEventType::Move, 50, 2, true, 300);     // 40 more
    CHECK_EQ(inner.Value(), 20);
    CHECK_EQ(outer.Value(), 20);                           // the leftover went to the parent
    h.Touch(PointerEventType::Release, 50, 2, false, 600);
}

TEST(DragOverClickableChildrenScrollsAndCancelsTheClick) {
    Harness h;
    ScrollState state;
    int clicks = 0;
    h.Run([&] {
        Column(VerticalScroll(FillMax(Modifier{}, Axis::Both), state), [&] {
            for (int i = 0; i < 10; ++i)
                Box(Clickable(SizeMod(Modifier{}, Dp(100), Dp(50)), [&] { ++clicks; }), Alignment::TopStart(), false, {}, rt::Key(i));
        });
    });
    h.Touch(PointerEventType::Press, 50, 90, true, 0);
    h.Touch(PointerEventType::Move, 50, 60, true, 100);
    h.Touch(PointerEventType::Move, 50, 40, true, 200);
    h.Touch(PointerEventType::Release, 50, 40, false, 600);
    CHECK_EQ(state.Value(), 42);
    CHECK_EQ(clicks, 0);
}

TEST(DragOverLongClickableMaterialListItemsScrollsAndCancelsActions) {
    for (bool longClickable : { false, true }) {
        Harness h;
        ScrollState state;
        int clicks = 0, longs = 0;
        h.Run([&] {
            material3::MaterialTheme([&] {
                Column(VerticalScroll(FillMax({}, Axis::Both), state), [&] {
                    material3::Surface({}, {}, [&] {
                        Column({}, [&] {
                            for (int i = 0; i < 10; ++i) {
                                material3::ListItemOptions options;
                                if (longClickable) options.onLongClick = [&] { ++longs; };
                                material3::ListItem([&] { ++clicks; }, {}, options, [] { Box(SizeMod({}, 40_dp, 20_dp)); });
                            }
                        });
                    });
                });
            });
        });
        // Exercise frame-by-frame movement and recomposition after the delayed press starts,
        // not only a single move that jumps past slop before the indication changes.
        h.owner.Config().tapTimeoutMillis = 0;
        for (int gesture = 0; gesture < 4; ++gesture) {
            const auto start = std::int64_t(gesture) * 1000;
            h.Touch(PointerEventType::Press, 50, 90, true, start);
            for (int step = 1; step <= 25; ++step) {
                h.Frames(1);
                h.Touch(PointerEventType::Move, 50, 90 - float(step) * 2, true, start + step * 16);
            }
            h.Touch(PointerEventType::Release, 50, 40, false, start + 600);
            CHECK_EQ(state.Value(), 42 * (gesture + 1));
            CHECK_EQ(clicks, 0);
            CHECK_EQ(longs, 0);
        }
    }
}

TEST(SlidersDoNotStealAnAcceptedVerticalScrollWhenTheFingerMovesSideways) {
    for (bool range : { false, true }) {
        Harness h;
        ScrollState scroll;
        material3::SliderState single(0.5f);
        material3::RangeSliderState pair(0.25f, 0.75f);
        h.Run([&] { material3::MaterialTheme([&] {
            Column(VerticalScroll(FillMax({}, Axis::Both), scroll), [&] {
                if (range) material3::RangeSlider(pair, [&](material3::SliderRange v) { pair.SetStartValue(v.start); pair.SetEndValue(v.endInclusive); }, Width({}, 100_dp));
                else material3::Slider(single, [&](float v) { single.SetValue(v); }, Width({}, 100_dp));
                Box(SizeMod({}, 100_dp, 500_dp));
            });
        }); });
        h.Touch(PointerEventType::Press, 50, 30, true, 0);
        h.Touch(PointerEventType::Move, 50, 10, true, 100);
        CHECK_EQ(scroll.Value(), 12);
        h.Touch(PointerEventType::Move, 90, 5, true, 200);
        h.Touch(PointerEventType::Move, 90, -10, true, 300);
        h.Touch(PointerEventType::Release, 90, -10, false, 600);
        CHECK_EQ(scroll.Value(), 32);
        CHECK_EQ(single.Value(), 0.5f);
        CHECK_EQ(pair.StartValue(), 0.25f); CHECK_EQ(pair.EndValue(), 0.75f);
    }
}

TEST(DragScrollsWhileContentRecomposesEveryFrame) {
    Harness h;
    ScrollState state;
    rt::State<int> tick(0);
    h.Run([&] {
        auto& c = *rt::Composition::Current();
        (void)c;
        Column(VerticalScroll(FillMax(Modifier{}, Axis::Both), state), [&] {
            Box(SizeMod(Modifier{}, Dp(100), Dp(float(50 + tick.Get() % 2))));   // read: recomposes
            for (int i = 0; i < 9; ++i) Box(SizeMod(Modifier{}, Dp(100), Dp(50)), Alignment::TopStart(), false, {}, rt::Key(i));
        });
    });
    std::int64_t t = 0;
    h.Touch(PointerEventType::Press, 50, 90, true, t);
    for (int i = 1; i <= 10; ++i) {
        tick.Set(i);
        h.Pump();
        h.Touch(PointerEventType::Move, 50, 90 - float(i) * 5, true, t += 16);
    }
    h.Touch(PointerEventType::Release, 50, 40, false, t += 16);
    CHECK(state.Value() > 30);
}

#include "kiln/foundation/Overscroll.h"

TEST(OverscrollPullsAtTheEdgeAndRelaxesFirst) {
    OverscrollEffect e;
    e.UpdateSize({ 100, 400 });
    float scrolled = 0;
    auto perform = [&](Offset d) {
        // Content at the top: it can only move towards negative y (scroll down).
        const float can = d.y > 0 ? 0.0f : d.y;
        scrolled += can;
        return Offset{ 0, can };
    };
    // Dragging down at the top: nothing scrolls, the top edge stretches.
    Offset c = e.ApplyToScroll({ 0, 40 }, NestedScrollSource::UserInput, perform);
    CHECK_EQ(scrolled, 0.0f);
    CHECK(e.IsInProgress());
    CHECK_EQ(c.y, 0.0f);
    float sx = 0, sy = 0;
    e.Advance(0, sx, sy);
    CHECK(sy > 0);                                   // top stretch is positive
    // Dragging back up relaxes the stretch before the content scrolls.
    c = e.ApplyToScroll({ 0, -20 }, NestedScrollSource::UserInput, perform);
    CHECK_EQ(c.y, -20.0f);
    CHECK_EQ(scrolled, 0.0f);
    c = e.ApplyToScroll({ 0, -40 }, NestedScrollSource::UserInput, perform);
    CHECK(!e.IsInProgress());
    CHECK(scrolled < 0);                             // the rest scrolled the content
}

TEST(OverscrollSpringsBackAfterRelease) {
    OverscrollEffect e;
    std::int64_t t = 1'000'000;
    e.clock = [&t] { return t; };
    e.UpdateSize({ 100, 400 });
    auto none = [](Offset) { return Offset{}; };
    e.ApplyToScroll({ 0, 60 }, NestedScrollSource::UserInput, none);
    e.AbsorbPostFling({});                           // finger up, no velocity: release
    float sx = 0, sy = 0;
    bool animating = true;
    for (int i = 0; i < 200 && animating; ++i) animating = e.Advance(t += 16, sx, sy);
    CHECK(!animating);
    CHECK(!e.IsInProgress());
    CHECK_EQ(sy, 0.0f);
}

#include "kiln/foundation/BringIntoView.h"
#include "kiln/foundation/Focus.h"

TEST(FocusAndRequestersBringContentIntoView) {
    Harness h;
    ScrollState state;
    FocusRequester focus;
    BringIntoViewRequester requester;
    h.Run([&] {
        Column(VerticalScroll(FillMax(Modifier{}, Axis::Both), state), [&] {
            for (int i = 0; i < 10; ++i) {
                Modifier m = SizeMod(Modifier{}, Dp(100), Dp(50));
                if (i == 7) m = Focusable(FocusRequesterModifier(std::move(m), focus));
                if (i == 2) m = BringIntoViewRequesterMod(std::move(m), requester);
                Box(m, Alignment::TopStart(), false, {}, rt::Key(i));
            }
        });
    });
    CHECK(focus.RequestFocus());
    h.Frames(60);
    CHECK_EQ(state.Value(), 300);   // item 7 (350..400) lines up with the bottom edge
    requester.BringIntoView();
    h.Frames(60);
    CHECK_EQ(state.Value(), 100);   // item 2 (100..150) lines up with the top edge
    // A rect within a node: the part asked for, not the whole node.
    requester.BringIntoView(Rect{ 0, 40, 100, 50 });
    h.Frames(60);
    CHECK_EQ(state.Value(), 100);   // already visible
}

TEST(ShrinkingViewportKeepsTheFocusedChildVisible) {
    Harness h;
    ScrollState state;
    FocusRequester focus;
    rt::State<int> height{ 100 };
    h.Run([&] {
        Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&] {
            Column(VerticalScroll(Height(Modifier{}, Dp(float(height.Get()))), state), [&] {
                for (int i = 0; i < 10; ++i) {
                    Modifier m = SizeMod(Modifier{}, Dp(100), Dp(50));
                    if (i == 1) m = Focusable(FocusRequesterModifier(std::move(m), focus));
                    Box(m, Alignment::TopStart(), false, {}, rt::Key(i));
                }
            });
        });
    });
    CHECK(focus.RequestFocus());
    h.Frames(10);
    CHECK_EQ(state.Value(), 0);     // visible already
    height.Set(60);                 // an IME takes 40 px
    h.Pump();
    h.Frames(60);
    CHECK_EQ(state.Value(), 40);    // item 1 (50..100) back above the new bottom edge
}

#include "kiln/ui/Locals.h"

TEST(HorizontalScrollReversesItsDragInRtl) {
    Harness h;
    h.owner.SetDirection(LayoutDirection::Rtl);
    ScrollState state;
    h.Run([&] {
        rt::Composition::Current()->Provide(LocalLayoutDirection, LayoutDirection::Rtl, [&] {
            Row(HorizontalScroll(FillMax(Modifier{}, Axis::Both), state), Arrangement::Start(), AlignmentV::Top(), [] {
                for (int i = 0; i < 6; ++i) Box(SizeMod(Modifier{}, Dp(50), Dp(50)), Alignment::TopStart(), false, {}, rt::Key(i));
            });
        });
    });
    // The start is on the right; dragging right (towards the start side's opposite) scrolls forward.
    h.Touch(PointerEventType::Press, 10, 50, true, 0);
    h.Touch(PointerEventType::Move, 30, 50, true, 100);
    h.Touch(PointerEventType::Move, 50, 50, true, 200);
    CHECK_EQ(state.Value(), 32);   // 40 moved, 8 of it slop
    h.Touch(PointerEventType::Release, 50, 50, false, 500);
}

TEST(PageKeysScrollByAViewport) {
    Harness h;
    ScrollState state;
    FocusRequester focus;
    h.Run([&] {
        Column(VerticalScroll(FillMax(Modifier{}, Axis::Both), state), [&] {
            for (int i = 0; i < 10; ++i) {
                Modifier m = SizeMod(Modifier{}, Dp(100), Dp(50));
                if (i == 0) m = Focusable(FocusRequesterModifier(std::move(m), focus));
                Box(m, Alignment::TopStart(), false, {}, rt::Key(i));
            }
        });
    });
    CHECK(focus.RequestFocus());
    h.Frames(5);
    KeyEvent down{ keys::PageDown, KeyEventType::KeyDown };
    CHECK(h.owner.DispatchKeyEvent(down));
    h.Pump();
    CHECK_EQ(state.Value(), 100);
    KeyEvent up{ keys::PageUp, KeyEventType::KeyDown };
    CHECK(h.owner.DispatchKeyEvent(up));
    h.Pump();
    CHECK_EQ(state.Value(), 0);
    KeyEvent ctrl{ keys::PageDown, KeyEventType::KeyDown, kMetaCtrl };
    CHECK(!h.owner.DispatchKeyEvent(ctrl) || state.Value() == 0);
    h.Pump();
    CHECK_EQ(state.Value(), 0);
}

#include "kiln/foundation/Overscroll.h"

TEST(OverscrollFactoryCanTurnOverscrollOff) {
    Harness h;
    std::shared_ptr<OverscrollEffect> withDefault, withNone;
    h.Run([&] {
        withDefault = RememberOverscrollEffect();
        rt::Composition::Current()->Provide(LocalOverscrollFactory, std::shared_ptr<const OverscrollFactory>{}, [&] {
            withNone = RememberOverscrollEffect();
        });
    });
    CHECK(withDefault != nullptr);
    CHECK(withNone == nullptr);
}

TEST(ChildOverscrollStretchesOnlyWhatTheParentLeaves) {
    Harness h;
    ScrollState outer, inner;
    auto innerEffect = std::make_shared<OverscrollEffect>();
    auto outerEffect = std::make_shared<OverscrollEffect>();
    innerEffect->UpdateSize({ 100, 60 });    // normally learnt while drawing
    outerEffect->UpdateSize({ 100, 100 });
    h.Run([&] {
        Column(VerticalScroll(FillMax(Modifier{}, Axis::Both), outer, true, false, outerEffect), [&] {
            Box(VerticalScroll(Height(Modifier{}, Dp(60)), inner, true, false, innerEffect), Alignment::TopStart(), false, [&] {
                Box(SizeMod(Modifier{}, Dp(100), Dp(80)));
            });
            Box(SizeMod(Modifier{}, Dp(100), Dp(200)));
        });
    });
    // Inner at its end, outer can take the rest: no stretch anywhere.
    h.Touch(PointerEventType::Press, 50, 50, true, 0);
    h.Touch(PointerEventType::Move, 50, 42, true, 100);
    h.Touch(PointerEventType::Move, 50, 2, true, 300);
    CHECK(!innerEffect->IsInProgress());
    CHECK(!outerEffect->IsInProgress());
    h.Touch(PointerEventType::Release, 50, 2, false, 600);
    h.Frames(60);
    // Both at their start: pulling down stretches the inner one (the leftover after the parent).
    outer.ScrollTo(0);
    inner.ScrollTo(0);
    h.Pump();
    h.Touch(PointerEventType::Press, 50, 10, true, 1000);
    h.Touch(PointerEventType::Move, 50, 20, true, 1100);
    h.Touch(PointerEventType::Move, 50, 50, true, 1200);
    CHECK(innerEffect->IsInProgress());
    CHECK(!outerEffect->IsInProgress());
    h.Touch(PointerEventType::Release, 50, 50, false, 1500);
}

namespace {
    // One wheel notch towards the end (AXIS_VSCROLL -1; the host flips it to scrollDelta +1).
    void Wheel(Harness& h, float notches, std::int64_t t) {
        RawPointerEvent e;
        e.type = PointerEventType::Scroll;
        e.uptimeMillis = t;
        RawPointer p{ 1, { 50, 50 }, false, PointerType::Mouse, {} };
        p.scrollDelta = { 0, notches };
        e.pointers.push_back(p);
        h.owner.ProcessPointer(e);
        h.d.RunPending();
        h.Pump();
    }
}

TEST(OneAxisScrollPriorityCoordinatesTouchWheelAndProgrammaticScroll) {
    ScrollState state;
    Harness h;
    h.Run([&] { Tall(state, 10); });
    const auto hold = [](const ScrollScope& s) -> rt::Task<> {
        CHECK_EQ(s.ScrollBy(20), 20.0f);
        co_await rt::AwaitCancellation{};
    };
    auto blocked = rt::Launch(h.d, state.Scroll(hold, MutatePriority::PreventUserInput));
    h.Touch(PointerEventType::Press, 50, 90, true, 0);
    h.Touch(PointerEventType::Move, 50, 40, true, 50);
    h.Touch(PointerEventType::Release, 50, 40, false, 60);
    Wheel(h, 1, 80);
    h.Frames(10);
    CHECK(blocked.Active());
    CHECK(state.IsScrollInProgress());
    CHECK_EQ(state.Value(), 20);
    CHECK_EQ(state.ScrollTo(0), 0.0f);
    auto animate = rt::Launch(h.d, state.AnimateScrollTo(80));
    CHECK(!animate.Active());
    state.StopScroll();
    CHECK(blocked.Active());
    state.StopScroll(MutatePriority::PreventUserInput);
    CHECK(!blocked.Active());
    CHECK(!state.IsScrollInProgress());

    auto defaultScroll = rt::Launch(h.d, state.Scroll(hold));
    h.Touch(PointerEventType::Press, 50, 90, true, 1000);
    CHECK(!defaultScroll.Active());
    CHECK(state.IsScrollInProgress());
    h.Touch(PointerEventType::Move, 50, 85, true, 1020); // the press caught the scroll, no slop
    CHECK_EQ(state.Value(), 45);
    auto rejected = rt::Launch(h.d, state.Scroll(hold));
    CHECK(!rejected.Active());
    auto replacesDrag = rt::Launch(h.d, state.Scroll(hold, MutatePriority::PreventUserInput));
    h.Touch(PointerEventType::Move, 50, 50, true, 1040);
    h.Touch(PointerEventType::Release, 50, 40, false, 1050);
    CHECK(replacesDrag.Active());
    CHECK(state.IsScrollInProgress());
    CHECK_EQ(state.Value(), 65); // neither the replaced drag nor its fling can write
    replacesDrag.Cancel();
    CHECK(!state.IsScrollInProgress());
}

TEST(OneAxisScrollReplacementSurvivesReentrantCancellationCleanup) {
    rt::Dispatcher dispatcher;
    ScrollState state;
    rt::Job newest;
    bool middleRan = false;
    auto first = rt::Launch(dispatcher, state.Scroll([&](const ScrollScope&) -> rt::Task<> {
        struct Cleanup {
            rt::Dispatcher& dispatcher;
            ScrollState& state;
            rt::Job& newest;
            ~Cleanup() {
                newest = rt::Launch(dispatcher, state.Scroll([](const ScrollScope&) -> rt::Task<> {
                    co_await rt::AwaitCancellation{};
                }, MutatePriority::PreventUserInput));
            }
        } cleanup{ dispatcher, state, newest };
        co_await rt::AwaitCancellation{};
    }));
    auto middle = rt::Launch(dispatcher, state.Scroll([&](const ScrollScope&) -> rt::Task<> {
        middleRan = true;
        co_return;
    }, MutatePriority::UserInput));
    CHECK(!first.Active());
    CHECK(!middle.Active());
    CHECK(!middleRan);
    CHECK(newest.Active());
    CHECK(state.IsScrollInProgress());
    newest.Cancel();
    CHECK(!state.IsScrollInProgress());
}

TEST(CarouselScrollUsesThePagersPriorityAndClearsItsTarget) {
    material3::CarouselState state(0, 0, [] { return 15; });
    Harness h;
    h.Run([&] {
        material3::HorizontalUncontainedCarousel(state, Dp(80), {}, [](const material3::CarouselItemScope&, int) {
            Box(SizeMod({}, Dp(80), Dp(80)));
        });
    });
    auto held = rt::Launch(h.d, state.Scroll([&](const ScrollScope& scope) -> rt::Task<> {
        CHECK_EQ(scope.ScrollBy(20), 20.0f);
        state.PagerState().UpdateTargetPage(3);
        co_await rt::AwaitCancellation{};
    }, MutatePriority::PreventUserInput));
    CHECK(state.IsScrollInProgress());
    CHECK_EQ(state.PagerState().TargetPage(), 3);
    state.ScrollToItem(12);
    auto animate = rt::Launch(h.d, state.AnimateScrollToItem(12));
    CHECK(!animate.Active());
    CHECK(held.Active());
    CHECK_EQ(state.CurrentItem(), 0);
    CHECK_EQ(state.PagerState().TargetPage(), 3);
    held.Cancel();
    CHECK(!state.IsScrollInProgress());
    CHECK_EQ(state.PagerState().TargetPage(), state.CurrentItem());
    state.ScrollToItem(12);
    h.Pump();
    CHECK_EQ(state.CurrentItem(), 12);
}

TEST(CarouselFlingFactoriesUseCustomDecayAndSnapAndReportDistance) {
    struct DecayProbe final : anim::DecaySpec {
        mutable int targetCalls = 0;
        float TargetValue(float from, float) const override { ++targetCalls; return from; }
        float ValueAt(std::int64_t, float from, float) const override { return from; }
        float VelocityAt(std::int64_t, float, float) const override { return 0; }
        std::int64_t DurationNanos(float, float) const override { return 0; }
    };
    struct SnapProbe final : anim::AnimationSpec {
        anim::SpecPtr tween = anim::Tween(64, 0, anim::Linear());
        mutable int durationCalls = 0;
        anim::Vec ValueAt(std::int64_t t, const anim::Vec& from, const anim::Vec& to, const anim::Vec& v, int dims) const override {
            return tween->ValueAt(t, from, to, v, dims);
        }
        anim::Vec VelocityAt(std::int64_t t, const anim::Vec& from, const anim::Vec& to, const anim::Vec& v, int dims) const override {
            return tween->VelocityAt(t, from, to, v, dims);
        }
        std::int64_t DurationNanos(const anim::Vec& from, const anim::Vec& to, const anim::Vec& v, int dims) const override {
            ++durationCalls;
            return tween->DurationNanos(from, to, v, dims);
        }
    };
    material3::CarouselState state(0, 0, [] { return 15; });
    Harness h;
    h.Run([&] {
        material3::HorizontalUncontainedCarousel(state, Dp(100), {}, [](const material3::CarouselItemScope&, int) {
            Box(SizeMod({}, Dp(100), Dp(75)));
        });
    });
    namespace defaults = material3::CarouselDefaults;
    CHECK(defaults::ContentPadding == PaddingValues{});
    auto decay = std::make_shared<DecayProbe>();
    for (bool multi : { false, true }) {
        CHECK_EQ(state.DispatchRawDelta(20), 20.0f);
        auto snap = std::make_shared<SnapProbe>();
        const auto fling = multi ? defaults::multiBrowseFlingBehavior(state, decay, snap) : defaults::singleAdvanceFlingBehavior(state, snap);
        std::vector<float> remaining;
        float scrolled = 0;
        auto run = [&]() -> rt::Task<> {
            co_await fling([&](float px) {
                const float used = state.DispatchRawDelta(px);
                scrolled += used;
                return used;
            }, 0.0f, [&](float px) { remaining.push_back(px); });
        };
        auto job = rt::Launch(h.d, run());
        h.Frames(12);
        CHECK(!job.Active());
        CHECK(snap->durationCalls > 0);
        CHECK(std::abs(scrolled + 20.0f) < 0.5f);
        CHECK(!remaining.empty() && remaining.back() == 0.0f);
        CHECK(std::find(remaining.begin(), remaining.end(), -20.0f) != remaining.end());
    }
    CHECK(decay->targetCalls > 0);
}

TEST(MouseWheelScrollsSmoothly) {
    Harness h;
    ScrollState state;
    h.Run([&] { Tall(state, 10); });
    Wheel(h, 1, 0);
    CHECK_EQ(state.Value(), 6);              // the 6 dp threshold at once
    CHECK(state.IsScrollInProgress());
    h.Frames(2);
    CHECK(state.Value() > 6 && state.Value() < 64);   // then animated (1 dp/ms)
    h.Frames(4);
    CHECK_EQ(state.Value(), 64);             // one notch = the scroll factor
    // The scroll waits 50 ms minus the animation's 58 ms for more notches: none here.
    CHECK(!state.IsScrollInProgress());
    // Notches during the animation retarget it: two notches land 128 further.
    Wheel(h, 1, 300);
    h.Frames(1);
    Wheel(h, 1, 316);
    h.Frames(20);
    CHECK_EQ(state.Value(), 192);
    // Wheel up scrolls back.
    Wheel(h, -1, 900);
    h.Frames(20);
    CHECK_EQ(state.Value(), 128);
}

TEST(MouseWheelAtTheEdgeIsLeftForOthers) {
    Harness h;
    ScrollState inner;
    int outerScrolled = 0;
    ScrollState outer;
    h.Run([&] {
        Column(VerticalScroll(FillMax(Modifier{}, Axis::Both), outer), [&] {
            Column(VerticalScroll(Height(Modifier{}, Dp(60)), inner), [&] {
                Box(SizeMod(Modifier{}, Dp(100), Dp(80)));
            });
            Box(SizeMod(Modifier{}, Dp(100), Dp(200)));
        });
    });
    // Wheel up with both at the top: neither can take it.
    Wheel(h, -1, 0);
    h.Frames(10);
    CHECK_EQ(inner.Value(), 0);
    CHECK_EQ(outer.Value(), 0);
    // Down: the inner one scrolls to its end (20 px) and the rest goes up to the outer one.
    Wheel(h, 1, 100);
    h.Frames(20);
    CHECK_EQ(inner.Value(), 20);
    outerScrolled = outer.Value();
    CHECK_EQ(outerScrolled, 44);
    // The inner one is at its end now: the next notch goes straight to the outer one.
    Wheel(h, 1, 400);
    h.Frames(20);
    CHECK_EQ(outer.Value(), 108);
}

namespace {
    void Pan(Harness& h, PointerEventType type, float panY, std::int64_t t) {
        RawPointerEvent e;
        e.type = type;
        e.uptimeMillis = t;
        RawPointer p{ 1, { 50, 50 }, false, PointerType::Mouse, {} };
        p.panOffset = { 0, panY };
        e.pointers.push_back(p);
        h.owner.ProcessPointer(e);
        h.d.RunPending();
        h.Pump();
    }
}

TEST(TrackpadPanScrollsWithoutSlopAndFlings) {
    Harness h;
    ScrollState state;
    h.Run([&] { Tall(state, 10); });
    Pan(h, PointerEventType::PanStart, 0, 0);
    for (int i = 1; i <= 3; ++i) { Pan(h, PointerEventType::PanMove, 10, 10 * i); h.Frames(1); }
    CHECK_EQ(state.Value(), 30);             // offsets apply directly: no touch slop
    CHECK(state.IsScrollInProgress());
    Pan(h, PointerEventType::PanEnd, 0, 31);
    h.Frames(60);
    CHECK(state.Value() > 45);               // ~1000 px/s carries on as a fling
    CHECK(!state.IsScrollInProgress());
}

TEST(MouseDragDoesNotScroll) {
    Harness h;
    ScrollState state;
    h.Run([&] { Tall(state, 10); });
    auto mouse = [&](PointerEventType type, float y, bool down, std::int64_t t) {
        RawPointerEvent e;
        e.type = type;
        e.uptimeMillis = t;
        e.buttons = down ? 1 : 0;
        e.pointers.push_back({ 1, { 50, y }, down, PointerType::Mouse, {} });
        h.owner.ProcessPointer(e);
        h.d.RunPending();
        h.Pump();
    };
    mouse(PointerEventType::Press, 90, true, 0);
    mouse(PointerEventType::Move, 50, true, 50);
    mouse(PointerEventType::Move, 10, true, 100);
    mouse(PointerEventType::Release, 10, false, 150);
    h.Frames(10);
    CHECK_EQ(state.Value(), 0);
}

namespace {
    // A View parent (an app bar) that takes half of every pre-scroll, in View signs.
    struct FakeViewParent final : HostNestedScrollParent {
        int started = 0, stopped = 0, preScrolled = 0, scrolledUnconsumed = 0;
        bool Start(int axes, bool) override { started |= axes; return true; }
        void PreScroll(int, int dy, bool, int consumed[2]) override { consumed[1] = dy / 2; preScrolled += dy / 2; }
        void Scroll(int, int, int, int dyUnconsumed, bool, int consumed[2]) override { scrolledUnconsumed += dyUnconsumed; consumed[1] = 0; }
        bool PreFling(float, float) override { return false; }
        bool Fling(float, float, bool) override { return false; }
        void StopAll() override { ++stopped; }
    };
}

TEST(NestedScrollInteropSharesScrollWithTheHostViewParent) {
    Harness h;
    ScrollState state;
    FakeViewParent parent;
    h.Run([&] {
        rt::Composition::Current()->Provide(LocalHostNestedScrollParent, static_cast<HostNestedScrollParent*>(&parent), [&] {
            auto interop = RememberNestedScrollInteropConnection();
            Column(VerticalScroll(NestedScroll(FillMax(Modifier{}, Axis::Both), interop), state), [&] {
                for (int i = 0; i < 10; ++i) Box(SizeMod(Modifier{}, Dp(100), Dp(50)), Alignment::TopStart(), false, {}, rt::Key(i));
            });
        });
    });
    h.Touch(PointerEventType::Press, 50, 90, true, 0);
    h.Touch(PointerEventType::Move, 50, 70, true, 100);   // 12 past slop
    h.Touch(PointerEventType::Move, 50, 40, true, 200);   // 30 more
    CHECK_EQ(parent.started, 2);                          // vertical
    CHECK_EQ(parent.preScrolled, 6 + 15);                 // the View side scrolled content up (+)
    CHECK_EQ(state.Value(), 42 - 21);
    h.Touch(PointerEventType::Release, 50, 40, false, 400);
    h.Frames(5);
    CHECK(parent.stopped >= 1);                           // the fling's end stops nested scrolling
}

TEST(BringIntoViewReachesTheHostWithTheScrolledRect) {
    Harness h;
    ScrollState state;
    BringIntoViewRequester requester;
    std::vector<Rect> host;
    h.owner.SetRequestRectangleOnScreen([&](Rect r) { host.push_back(r); });
    h.Run([&] {
        Column(VerticalScroll(FillMax(Modifier{}, Axis::Both), state), [&] {
            for (int i = 0; i < 10; ++i) {
                Modifier m = SizeMod(Modifier{}, Dp(100), Dp(50));
                if (i == 7) m = BringIntoViewRequesterMod(std::move(m), requester);
                Box(m, Alignment::TopStart(), false, {}, rt::Key(i));
            }
        });
    });
    requester.BringIntoView();
    // At once, before the scroll animates: where the container will have put it (the bottom edge).
    CHECK_EQ(int(host.size()), 1);
    if (!host.empty()) {
        CHECK_EQ(host[0].top, 50.0f);
        CHECK_EQ(host[0].bottom, 100.0f);
    }
    h.Frames(60);
    CHECK_EQ(state.Value(), 300);
}

TEST(BringIntoViewSpecDecidesHowFarToScroll) {
    for (int mode = 0; mode < 2; ++mode) {
        Harness h;
        ScrollState state;
        BringIntoViewRequester requester;
        h.Run([&] {
            auto content = [&] {
                Column(VerticalScroll(FillMax(Modifier{}, Axis::Both), state), [&] {
                    for (int i = 0; i < 20; ++i) {
                        Modifier m = SizeMod(Modifier{}, Dp(100), Dp(20));
                        if (i == 7) m = BringIntoViewRequesterMod(std::move(m), requester);
                        Box(m, Alignment::TopStart(), false, {}, rt::Key(i));
                    }
                });
            };
            auto* c = rt::Composition::Current();
            // A TV gets the pivot by default; elsewhere it can be provided.
            if (mode == 0) c->Provide(LocalBringIntoViewSpec, PivotBringIntoViewSpec(), content);
            else c->Provide(LocalIsTelevision, true, content);
        });
        requester.BringIntoView();
        h.Frames(60);
        CHECK_EQ(state.Value(), 140 - 30);   // item 7 (140..160) at 30 % of the viewport
    }
}

TEST(BringIntoViewSeesLayerTransforms) {
    Harness h;
    ScrollState state;
    BringIntoViewRequester requester;
    h.Run([&] {
        Column(VerticalScroll(FillMax(Modifier{}, Axis::Both), state), [&] {
            for (int i = 0; i < 10; ++i) {
                Modifier m = SizeMod(Modifier{}, Dp(100), Dp(50));
                if (i == 2) {
                    // Laid out at 100..150 but drawn 100 lower, at 200..250.
                    GraphicsLayerParams p;
                    p.translationY = 100;
                    m = BringIntoViewRequesterMod(GraphicsLayer(std::move(m), p), requester);
                }
                Box(m, Alignment::TopStart(), false, {}, rt::Key(i));
            }
        });
    });
    requester.BringIntoView();
    h.Frames(60);
    CHECK_EQ(state.Value(), 150);   // the drawn bottom (250) at the viewport's bottom (100)
}

TEST(ScrollWaitsForAParentsPostFling) {
    // onPostFling suspends: the parent animates (here, a 300 ms wait) and answers with the
    // velocity it used; the child's fling (and its scroll in progress) lasts until it answers.
    struct Parent final : NestedScrollConnection {
        bool started = false, finished = false;
        rt::Task<Offset> OnPostFling(Offset, Offset available) override {
            started = true;
            co_await rt::Delay(300);
            finished = true;
            co_return available;
        }
    };
    Harness h;
    ScrollState state;
    auto parent = std::make_shared<Parent>();
    h.Run([&] {
        Box(NestedScroll(FillMax(Modifier{}, Axis::Both), parent), Alignment::TopStart(), false, [&] { Tall(state, 3); });
    });
    // A fling to the end: the parent hears of what is left (nothing, here) afterwards.
    h.Touch(PointerEventType::Press, 50, 95, true, 0);
    for (int i = 1; i <= 6; ++i) h.Touch(PointerEventType::Move, 50, 95.0f - 15 * i, true, 10 * i);
    h.Touch(PointerEventType::Release, 50, 5, false, 70);
    h.Frames(200);
    CHECK(parent->started && !parent->finished);
    CHECK(state.IsScrollInProgress());
    rt::Dispatcher::Main().AdvanceTimeBy(std::chrono::milliseconds(400));
    h.d.RunPending();
    h.Frames(2);
    CHECK(parent->finished);
    CHECK(!state.IsScrollInProgress());
}

// ScrollTest's scrollIndicatorState cases: five 10 px cells in a scroller `size` long.
namespace {
    void Scroller(Harness& h, ScrollState& state, bool vertical, int size, bool reverse = false) {
        h.Run([&, vertical, size, reverse] {
            const auto cells = [vertical] { for (int i = 0; i < 5; ++i) Box(SizeMod({}, Dp(vertical ? 40 : 10), Dp(vertical ? 10 : 40)), Alignment::TopStart(), false, {}, rt::Key(i)); };
            Box({}, Alignment::TopStart(), false, [&, vertical, size, reverse, cells] {
                if (vertical) Column(VerticalScroll(SizeMod({}, Dp(40), Dp(float(size))), state, true, reverse), cells);
                else Row(HorizontalScroll(SizeMod({}, Dp(float(size)), Dp(40)), state, true, reverse), cells);
            });
        });
    }
    void CheckIndicator(const ScrollState& state, int offset, int content, int viewport) {
        const ScrollIndicatorState* s = state.ScrollIndicator();
        CHECK(s != nullptr);
        if (!s) return;
        CHECK_EQ(s->ScrollOffset(), offset);
        CHECK_EQ(s->ContentSize(), content);
        CHECK_EQ(s->ViewportSize(), viewport);
    }
}

TEST(ScrollIndicatorWhenContentFits) {
    for (bool vertical : { true, false }) {
        Harness h;
        ScrollState state(0);
        Scroller(h, state, vertical, 60);
        // The scroller passes its minimum on: the content fills the viewport.
        CheckIndicator(state, 0, 60, 60);
        state.ScrollTo(5);
        h.Pump();
        CheckIndicator(state, 0, 60, 60);
    }
}

TEST(ScrollIndicatorWhenContentDoesNotFit) {
    for (bool vertical : { true, false }) {
        Harness h;
        ScrollState state(0);
        Scroller(h, state, vertical, 40);
        CheckIndicator(state, 0, 50, 40);
        state.ScrollTo(5);
        h.Pump();
        CheckIndicator(state, 5, 50, 40);
    }
}

TEST(ScrollIndicatorReverseScrolling) {
    for (bool vertical : { true, false }) {
        Harness h;
        ScrollState state(0);
        Scroller(h, state, vertical, 40, true);
        CheckIndicator(state, 10, 50, 40);
    }
}

TEST(FlingIntoAnEdgeLeavesItsVelocityToParents) {
    // DefaultFlingBehavior returns the velocity of the frame that hit the edge; nested scroll
    // parents get it in onPostFling (an app bar zeroes its content offset on a downward one).
    struct Recorder final : NestedScrollConnection {
        float postFling = 0;
        rt::Task<Offset> OnPostFling(Offset, Offset available) override { postFling = available.y; co_return Offset{}; }
    };
    Harness h;
    ScrollState state;
    auto recorder = std::make_shared<Recorder>();
    h.Run([&] {
        Box(NestedScroll(FillMax(Modifier{}, Axis::Both), recorder), Alignment::TopStart(), false, [&] {
            Column(VerticalScroll(FillMax(Modifier{}, Axis::Both), state), [] { Box(SizeMod(Modifier{}, Dp(100), Dp(150))); });
        });
    });
    state.ScrollTo(30);
    h.Pump();
    // A quick flick down: 20 px of scroll left, then the top.
    std::int64_t t = 0;
    h.Touch(PointerEventType::Press, 50, 20, true, t);
    for (int i = 1; i <= 5; ++i) h.Touch(PointerEventType::Move, 50, 20 + 8.0f * float(i), true, t += 10);
    h.Touch(PointerEventType::Release, 50, 60, false, t += 1);
    h.Frames(60);
    CHECK_EQ(state.Value(), 0);
    CHECK(recorder->postFling > 100);
}

TEST(OverscrollWrappersSplitEventsFromTheVisual) {
    auto inner = std::make_shared<OverscrollEffect>();
    inner->UpdateSize({ 100, 200 });
    auto events = OverscrollEffect::WithoutVisualEffect(inner);
    auto visual = OverscrollEffect::WithoutEventHandling(inner);
    auto none = [](Offset) { return Offset{ 0, 0 }; };
    // Only the event-handling wrapper pulls the shared effect.
    visual->ApplyToScroll({ 0, 40 }, NestedScrollSource::UserInput, none);
    CHECK(!inner->IsInProgress());
    events->ApplyToScroll({ 0, 40 }, NestedScrollSource::UserInput, none);
    CHECK(inner->IsInProgress());
    CHECK(visual->IsInProgress());
    // Only the visual wrapper draws (the inner effect's edges).
    CHECK(events->Visual() == nullptr);
    CHECK(visual->Visual() == inner.get());
}

// DefaultScrollableState: scrollBy notes the direction (lastScrolledForward / Backward);
// dispatchRawDelta does not.
TEST(ScrollStateRemembersTheLastScrollDirection) {
    kiln::foundation::ScrollState s;
    s.SetBounds(500, 100, 600, false);
    CHECK(!s.LastScrolledForward());
    CHECK(!s.LastScrolledBackward());
    s.ScrollTo(100);
    CHECK(s.LastScrolledForward());
    CHECK(!s.LastScrolledBackward());
    s.ScrollBy(-30);
    CHECK(!s.LastScrolledForward());
    CHECK(s.LastScrolledBackward());
    s.ConsumeScrollDelta(20);   // raw: no scroll action
    CHECK(s.LastScrolledBackward());
    CHECK_EQ(s.Value(), 90);
    CHECK_EQ(s.ScrollBy(std::numeric_limits<float>::quiet_NaN()), 0.0f);
}

// canScrollForward / canScrollBackward are computedStateOf: a reader recomposes when the answer
// changes, not for every scrolled pixel (after ScrollTest canScrollForward / canScrollBackward).
TEST(ScrollStateCanScrollIsObservable) {
    Harness h;
    kiln::foundation::ScrollState s;
    int runs = 0;
    bool backward = true, forward = false;
    h.Run([&] {
        ++runs;
        backward = s.CanScrollBackward();
        forward = s.CanScrollForward();
    });
    CHECK(!backward && forward);
    s.SetBounds(50, 100, 150, false);
    h.Pump();
    CHECK_EQ(runs, 1);   // still forward, not backward
    CHECK_EQ(s.ScrollTo(10), 10.0f);
    h.Pump();
    CHECK(backward && forward);
    CHECK_EQ(runs, 2);
    s.ScrollTo(20);
    h.Pump();
    CHECK_EQ(runs, 2);   // same answers
    s.ScrollTo(80);      // clamped to the end
    h.Pump();
    CHECK(backward && !forward);
    CHECK_EQ(s.Value(), 50);
    s.SetBounds(200, 100, 300, false);   // the content grew
    h.Pump();
    CHECK(forward);
    s.SetBounds(0, 100, 100, false);     // shrank: the value is clamped to 0
    h.Pump();
    CHECK(!backward && !forward);
}

// animateScrollBy keeps going at an edge and retries what a frame could not consume, so content
// that grows during the animation is still scrolled to the target.
TEST(AnimateScrollByReachesTheTargetWhenContentGrows) {
    Harness h;
    kiln::foundation::ScrollState s;
    s.SetBounds(50, 100, 150, false);
    float consumed = -1;
    rt::Job job = rt::Launch(h.d, [](kiln::foundation::ScrollState& state, float& out) -> rt::Task<> {
        out = co_await kiln::foundation::AnimateScrollBy(state, 100, anim::Tween(160, 0, anim::Linear()));
    }(s, consumed));
    h.Frames(6);
    CHECK_EQ(s.Value(), 50);   // held at the edge, still animating
    CHECK(s.IsScrollInProgress());
    s.SetBounds(300, 100, 400, false);
    h.Frames(12);
    CHECK_EQ(s.Value(), 100);
    CHECK_EQ(consumed, 100.0f);
}

namespace {
    // Records the size its content's min intrinsics are asked for (ScrollTest's layoutModifier).
    struct IntrinsicSpyParams { int* out; bool operator==(const IntrinsicSpyParams&) const = default; };
    struct IntrinsicSpy final : ui::ModifierNode, ui::LayoutModifier {
        IntrinsicSpyParams params;
        explicit IntrinsicSpy(IntrinsicSpyParams p) : params(p) {}
        void OnParamsChanged() {}
        LayoutModifier* AsLayout() override { return this; }
        MeasureResult Measure(MeasureScope& s, Measurable& m, const Constraints& c) override {
            Placeable& p = m.Measure(c);
            return s.Layout(p.Width(), p.Height(), [&p](PlacementScope& place) { place.Place(p, 0, 0); });
        }
        int MinIntrinsicWidth(MeasureScope&, Measurable& m, int height) override { *params.out = height; return m.MinIntrinsicWidth(height); }
        int MinIntrinsicHeight(MeasureScope&, Measurable& m, int width) override { *params.out = width; return m.MinIntrinsicHeight(width); }
    };
}

// ScrollTest minIntrinsic_mainAxis / minIntrinsic_crossAxis: the content's intrinsics are asked
// with the scroll axis unbounded; the main axis query keeps its cross size.
TEST(VerticalScrollIntrinsicsUnboundTheScrollAxis) {
    Harness h;
    kiln::foundation::ScrollState s;
    int main = 0, cross = 0;
    h.Run([&] {
        Column({}, [&] {
            Box(VerticalScroll(Height({}, IntrinsicSize::Min), s).With<IntrinsicSpy>(IntrinsicSpyParams{ &main }));
            Box(VerticalScroll(Width({}, IntrinsicSize::Min), s).With<IntrinsicSpy>(IntrinsicSpyParams{ &cross }));
        });
    });
    CHECK(main != Constraints::Infinity);
    CHECK_EQ(cross, Constraints::Infinity);
}

// checkScrollableContainerConstraints: a scroll container inside another on the same axis is an error.
TEST(NestedVerticalScrollWithoutABoundThrows) {
    Harness h;
    kiln::foundation::ScrollState outer, inner;
    bool threw = false;
    try {
        h.Run([&] { Box(VerticalScroll({}, outer), Alignment::TopStart(), false, [&] { Box(VerticalScroll({}, inner)); }); });
    } catch (const std::logic_error& e) {
        threw = std::string(e.what()).starts_with("Vertically scrollable component was measured with an infinity maximum height");
    }
    CHECK(threw);
}

// MutatorMutex.tryMutate, Scrollable2DState.canScroll, KeyboardOptions.merge.
TEST(FoundationSmallMembers) {
    kiln::foundation::MutatorMutex mutex;
    int runs = 0;
    CHECK(mutex.TryMutate([&] { ++runs; }));
    const std::uint64_t held = mutex.Acquire(kiln::foundation::MutatePriority::Default, {});
    CHECK(!mutex.TryMutate([&] { ++runs; }));
    mutex.Release(held);
    CHECK(mutex.TryMutate([&] { ++runs; }));
    CHECK_EQ(runs, 2);
    kiln::foundation::Scrollable2DState s2([](Offset d) { return d; });
    CHECK(s2.CanScroll({ 1, 0 }));
    kiln::foundation::KeyboardOptions a, b;
    a.keyboardType = KeyboardType::Number;
    a.autoCorrectEnabled = false;
    b.keyboardType = KeyboardType::Email;
    const auto m = a.Merge(b);
    CHECK(m.keyboardType == KeyboardType::Email);
    CHECK(m.autoCorrectEnabled == std::optional<bool>(false));
    CHECK(a.Merge(std::nullopt) == a);
}
