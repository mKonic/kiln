#include "Check.h"
#include <kiln/Function.h>

#include "kiln/foundation/CallbackGestures.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Draw.h"
#include "kiln/foundation/Focus.h"
#include "kiln/foundation/Gestures.h"
#include "kiln/foundation/Scrollable2D.h"
#include "kiln/ui/IndirectPointer.h"
#include "kiln/ui/Locals.h"
#include "kiln/ui/VelocityTracker.h"

#include <cmath>
#include <cstdio>

#include <string>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::ui;

namespace {
    struct Harness {
        Owner owner;
        rt::Composition composition{ owner.Root(), rt::Dispatcher::Main() };
        Harness() { owner.SetDensity({ 1, 1 }); }
        void Run(kiln::Function<void()> content) {
            composition.SetContent(std::move(content));
            composition.Recompose();
            owner.MeasureAndLayout({ 100, 100 });
        }
        void Touch(PointerEventType type, float x, float y, bool down, std::int64_t t) {
            RawPointerEvent e;
            e.type = type;
            e.uptimeMillis = t;
            e.pointers.push_back({ 1, { x, y }, down, PointerType::Touch, {} });
            owner.ProcessPointer(e);
            rt::Dispatcher::Main().RunPending();
        }
    };

    rt::Task<> LogPasses(PointerInputScope& s, std::string name, std::vector<std::string>& log, bool consumeMain) {
        for (;;) {
            auto e = co_await s.AwaitPointerEvent(PointerEventPass::Initial);
            log.push_back(name + ":I");
            auto m = co_await s.AwaitPointerEvent(PointerEventPass::Main);
            log.push_back(name + ":M" + (m->changes[0].IsConsumed() ? "c" : ""));
            if (consumeMain) m->changes[0].Consume();
            auto f = co_await s.AwaitPointerEvent(PointerEventPass::Final);
            log.push_back(name + ":F");
            (void)e; (void)f;
        }
    }
}

TEST(PointerPassesRunOuterInnerOuter) {
    Harness h;
    std::vector<std::string> log;
    h.Run([&] {
        Box(PointerInput(SizeMod(Modifier{}, Dp(100), Dp(100)), rt::Keys(1),
                         [&](PointerInputScope& s) { return LogPasses(s, "outer", log, false); }),
            Alignment::TopStart(), false, [&] {
            Box(PointerInput(SizeMod(Modifier{}, Dp(50), Dp(50)), rt::Keys(1),
                             [&](PointerInputScope& s) { return LogPasses(s, "inner", log, true); }));
        });
    });
    h.Touch(PointerEventType::Press, 10, 10, true, 0);
    std::vector<std::string> expect{ "outer:I", "inner:I", "inner:M", "outer:Mc", "outer:F", "inner:F" };
    CHECK(log == expect);
    // Outside the inner box only the outer handler sees the press.
    log.clear();
    h.Touch(PointerEventType::Release, 10, 10, false, 10);
    h.Touch(PointerEventType::Press, 80, 80, true, 20);
    std::vector<std::string> outerOnly{ "outer:I", "outer:M", "outer:F" };
    CHECK(std::vector<std::string>(log.end() - 3, log.end()) == outerOnly);
}

TEST(PointerDispatchIgnoresReentrantCancel) {
    Harness h;
    std::vector<PointerEventType> events;
    bool movedWhileDown = false;
    h.Run([&] {
        Box(PointerInput(FillMax(Modifier{}, Axis::Both), rt::Keys(1), [&](PointerInputScope& scope) -> rt::Task<> {
            for (;;) {
                const auto event = co_await scope.AwaitPointerEvent();
                if (!event) continue;
                events.push_back(event->type);
                if (event->type == PointerEventType::Press) {
                    RawPointerEvent nested;
                    nested.cancel = true;
                    h.owner.ProcessPointer(nested);
                }
                if (event->type == PointerEventType::Move) movedWhileDown = event->changes.front().previousPressed;
            }
        }));
    });
    h.Touch(PointerEventType::Press, 10, 10, true, 0);
    h.Touch(PointerEventType::Move, 20, 10, true, 10);
    h.Touch(PointerEventType::Release, 20, 10, false, 20);
    CHECK_EQ(events, (std::vector<PointerEventType>{PointerEventType::Press, PointerEventType::Move, PointerEventType::Release}));
    CHECK(movedWhileDown);
}

TEST(ClickableTapsAndCancelsWhenMovedOut) {
    Harness h;
    int clicks = 0;
    std::vector<bool> pressed;
    h.Run([&] {
        // Not the root's direct child: the root hands its children the window size as fixed.
        Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&] {
            Box(Clickable(SizeMod(Modifier{}, Dp(60), Dp(60)), [&] { ++clicks; }, [&](bool p) { pressed.push_back(p); }));
        });
    });
    h.Touch(PointerEventType::Press, 30, 30, true, 0);
    h.Touch(PointerEventType::Release, 30, 30, false, 50);
    CHECK_EQ(clicks, 1);
    CHECK(pressed == std::vector<bool>({ true, false }));
    h.Touch(PointerEventType::Press, 30, 30, true, 1000);
    h.Touch(PointerEventType::Move, 90, 30, true, 1050);   // out of bounds: cancelled
    h.Touch(PointerEventType::Release, 90, 30, false, 1100);
    CHECK_EQ(clicks, 1);
}

TEST(TouchTargetExpandsSmallNodes) {
    Harness h;
    int clicks = 0;
    h.Run([&] {
        Box(SizeMod(Modifier{}, Dp(100), Dp(100)), Alignment::Center(), false, [&] {
            Box(Clickable(SizeMod(Modifier{}, Dp(20), Dp(20)), [&] { ++clicks; }));
        });
    });
    // The 20x20 box sits at 40..60; 48dp minimum target reaches 26..74.
    h.Touch(PointerEventType::Press, 30, 50, true, 0);
    h.Touch(PointerEventType::Move, 29, 50, true, 10);   // outside the box, inside the touch target
    h.Touch(PointerEventType::Release, 29, 50, false, 30);
    CHECK_EQ(clicks, 1);
    h.Touch(PointerEventType::Press, 30, 50, true, 100);
    h.Touch(PointerEventType::Move, 25, 50, true, 110);  // outside both bounds
    h.Touch(PointerEventType::Release, 25, 50, false, 130);
    CHECK_EQ(clicks, 1);
}

TEST(IndirectPointerVelocityUsesPadHistoryAndIgnoresLiftPosition) {
    VelocityTracker tracker;
    for (int gap : { 5, 40, 41 }) {
        tracker.AddIndirectPointerInputChange({ .pressed = true, .isConsumed = true });
        CHECK(tracker.CalculateVelocity() == Offset{});
        tracker.AddIndirectPointerInputChange({ .uptimeMillis = 30, .position = { 9, -18 }, .pressed = true, .previousPressed = true,
            .historical = { { 10, { 1, -2 } }, { 20, { 4, -8 } } }, .isConsumed = true });
        const auto v = tracker.CalculateVelocity();
        CHECK_NEAR(v.x, 600.f, .1f);
        CHECK_NEAR(v.y, -1200.f, .1f);
        tracker.AddIndirectPointerInputChange({ .uptimeMillis = 30 + gap, .position = { 500, 500 }, .previousPressed = true, .isConsumed = true });
        CHECK(tracker.CalculateVelocity() == (gap > 40 ? Offset{} : v));
    }
}

TEST(IndirectPointerHistoryFiltersNonFiniteCoordinatesPerPointer) {
    IndirectPointerAdapter adapter;
    RawIndirectPointerEvent raw;
    raw.action = RawIndirectPointerEvent::Action::Move;
    raw.uptimeMillis = 30;
    raw.pointers = {
        { 1, { 25, 30 }, 1, { { 10, { 5, 10 } }, { 20, { 15, 20 } } } },
        { 2, { 300, 400 }, 1, { { 10, { 100, 200 } }, { 20, { NAN, 210 } } } },
        { 3, { 3, 4 }, 1, { { 10, { INFINITY, 10 } }, { 20, { 15, NAN } } } },
    };
    IndirectPointerEvent event;
    CHECK(adapter.Convert(raw, event));
    CHECK_EQ(event.changes.size(), 3u);
    const auto& a = event.changes.at(0);
    CHECK_EQ(a.historical.size(), 2u);
    CHECK_EQ(a.historical.at(0).uptimeMillis, 10);
    CHECK((a.historical.at(1).position == Offset{ 15, 20 }));
    const auto& b = event.changes.at(1);
    CHECK_EQ(b.historical.size(), 1u);
    CHECK((b.historical.at(0).position == Offset{ 100, 200 }));
    CHECK(event.changes.at(2).historical.empty());
}

TEST(DragCrossesSlopThenFollowsAndReportsVelocity) {
    Harness h;
    h.owner.Config().touchSlop = 8;
    Offset total;
    bool started = false, ended = false;
    VelocityTracker tracker;
    Offset velocity;
    h.Run([&] {
        Box(PointerInput(FillMax(Modifier{}, Axis::Both), rt::Keys(1), [&](PointerInputScope& s) {
            DragCallbacks cb;
            cb.onDragStart = [&](const PointerInputChange&, const PointerInputChange&, Offset) { started = true; };
            cb.onDrag = [&](const PointerInputChange& c, Offset d) { total = total + d; tracker.AddPointerInputChange(c); };
            cb.onDragEnd = [&](const PointerInputChange& up) { ended = true; tracker.AddPointerInputChange(up); velocity = tracker.CalculateVelocity(); };
            return DetectDragGestures(s, std::nullopt, cb);
        }));
    });
    h.Touch(PointerEventType::Press, 10, 50, true, 0);
    h.Touch(PointerEventType::Move, 15, 50, true, 10);     // 5 px: under slop
    CHECK(!started);
    for (int i = 1; i <= 8; ++i) h.Touch(PointerEventType::Move, 15.0f + 10 * i, 50, true, 10 + 10 * i);
    CHECK(started);
    h.Touch(PointerEventType::Release, 95, 50, false, 95);
    CHECK(ended);
    // Total drag = movement after the slop: 85 px moved, 8 px of slop removed.
    CHECK(std::abs(total.x - 77.0f) < 0.01f);
    CHECK(std::abs(total.y) < 0.01f);
    // 10 px every 10 ms = 1000 px/s.
    CHECK(std::abs(velocity.x - 1000.0f) < 1.0f);
}

TEST(DragVelocityFollowsTheFingerWhenTheNodeMovesWithIt) {
    // The node is offset by the drag, so its local positions barely change; the velocity comes
    // from the positions in the window (originalEventPosition), as Compose's tracker uses.
    Harness h;
    h.owner.Config().touchSlop = 8;
    rt::State<float> dragged{ 0 };
    VelocityTracker tracker;
    Offset velocity;
    h.Run([&] {
        Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&] {
            Box(PointerInput(OffsetMod(SizeMod(Modifier{}, Dp(100), Dp(100)), [&](const Density&) { return IntOffset{ int(dragged.Get()), 0 }; }),
                             rt::Keys(1), [&](PointerInputScope& s) {
                DragCallbacks cb;
                cb.onDrag = [&](const PointerInputChange& c, Offset d) { dragged.Set(dragged.Peek() + d.x); tracker.AddPointerInputChange(c); };
                cb.onDragEnd = [&](const PointerInputChange& up) { tracker.AddPointerInputChange(up); velocity = tracker.CalculateVelocity(); };
                return DetectDragGestures(s, std::nullopt, cb);
            }));
        });
    });
    // Each event lays out again, so the node follows the finger before the next one.
    const auto touch = [&](PointerEventType type, float x, bool down, std::int64_t t) {
        h.Touch(type, x, 50, down, t);
        h.composition.Recompose();
        h.owner.MeasureAndLayout({ 100, 100 });
    };
    touch(PointerEventType::Press, 95, true, 0);
    for (int i = 1; i <= 8; ++i) touch(PointerEventType::Move, 95.0f - 10 * i, true, 10 * i);
    touch(PointerEventType::Release, 15, false, 85);
    CHECK(dragged.Peek() < -60);
    // 10 px every 10 ms, leftwards.
    CHECK(std::abs(velocity.x + 1000.0f) < 1.0f);
}

namespace {
    // Taps (down + up) with mouse type so no touch-target expansion applies.
    void Tap(Harness& h, float x, float y, std::int64_t t) {
        auto send = [&](PointerEventType type, bool down, std::int64_t at) {
            RawPointerEvent e;
            e.type = type;
            e.uptimeMillis = at;
            e.buttons = down ? 1u : 0u;
            e.pointers.push_back({ 1, { x, y }, down, PointerType::Mouse, {} });
            h.owner.ProcessPointer(e);
            rt::Dispatcher::Main().RunPending();
        };
        send(PointerEventType::Press, true, t);
        send(PointerEventType::Release, false, t + 10);
    }
}

TEST(HitTestFollowsLayerTranslation) {
    Harness h;
    int clicks = 0;
    h.Run([&] {
        GraphicsLayerParams p;
        p.translationX = 40;
        Box(GraphicsLayer(Modifier{}, p), Alignment::TopStart(), false, [&] {
            Box(Clickable(SizeMod(Modifier{}, Dp(20), Dp(20)), [&] { ++clicks; }));
        });
    });
    Tap(h, 10, 10, 1000);          // where it would be without the layer
    CHECK_EQ(clicks, 0);
    Tap(h, 50, 10, 2000);          // where it is drawn
    CHECK_EQ(clicks, 1);
}

TEST(HitTestFollowsLayerRotation) {
    Harness h;
    int clicks = 0;
    h.Run([&] {
        GraphicsLayerParams p;
        p.rotationZ = 90;           // a 60x10 bar at (20,45) turned upright about its centre (50,50)
        Box(Padding(Modifier{}, PaddingValues{ Dp(20), Dp(45), Dp(0), Dp(0) }), Alignment::TopStart(), false, [&, p] {
            Box(Clickable(SizeMod(GraphicsLayer(Modifier{}, p), Dp(60), Dp(10)), [&] { ++clicks; }));
        });
    });
    Tap(h, 25, 50, 1000);          // inside the unrotated bar, outside the rotated one
    CHECK_EQ(clicks, 0);
    Tap(h, 50, 25, 2000);          // inside the rotated bar
    CHECK_EQ(clicks, 1);
}

#include "kiln/foundation/Scroll.h"
#include "kiln/foundation/Semantics.h"

TEST(ClickableReportsPressInteractions) {
    Harness h;
    auto source = std::make_shared<MutableInteractionSource>();
    std::vector<std::string> log;
    source->Subscribe([&](const Interaction& i) {
        if (i.kind == Interaction::Kind::Press) log.push_back(i.phase == Interaction::Phase::Start ? "press" : i.phase == Interaction::Phase::End ? "release" : "cancel");
    });
    int clicks = 0;
    h.Run([&] {
        Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&] {
            ClickableOptions o;
            o.interactionSource = source;
            Box(Clickable(SizeMod(Modifier{}, Dp(50), Dp(50)), [&] { ++clicks; }, o));
        });
    });
    h.Touch(PointerEventType::Press, 10, 10, true, 0);
    CHECK(source->IsPressed());
    h.Touch(PointerEventType::Release, 10, 10, false, 50);
    CHECK(!source->IsPressed());
    CHECK_EQ(clicks, 1);
    CHECK_EQ(log.size(), std::size_t(2));
    CHECK_EQ(log[1], std::string("release"));
    // Dragged off: cancel, no click.
    h.Touch(PointerEventType::Press, 10, 10, true, 1000);
    h.Touch(PointerEventType::Move, 90, 90, true, 1050);
    h.Touch(PointerEventType::Release, 90, 90, false, 1100);
    CHECK_EQ(clicks, 1);
    CHECK_EQ(log.back(), std::string("cancel"));
}

TEST(ClickableClearsPressOnInputCancellationAndSourceRemoval) {
    int clicks = 0;
    auto source = std::make_shared<MutableInteractionSource>();
    rt::State<bool> useSource(true);
    Harness h;
    h.Run([&] {
        ClickableOptions options;
        options.useLocalIndication = false;
        if (useSource.Get()) options.interactionSource = source;
        Box(Clickable(FillMax(Modifier{}, Axis::Both), [&] { ++clicks; }, options));
    });
    h.Touch(PointerEventType::Press, 25, 25, true, 0);
    CHECK(source->IsPressed());
    RawPointerEvent cancel;
    cancel.cancel = true;
    h.owner.ProcessPointer(cancel);
    CHECK(!source->IsPressed());
    CHECK_EQ(clicks, 0);

    h.Touch(PointerEventType::Press, 25, 25, true, 100);
    CHECK(source->IsPressed());
    useSource.Set(false);
    h.composition.Recompose();
    h.owner.MeasureAndLayout({ 100, 100 });
    CHECK(!source->IsPressed());
    h.Touch(PointerEventType::Release, 25, 25, false, 120);
    CHECK_EQ(clicks, 1);   // changing feedback does not cancel the click itself
    h.Touch(PointerEventType::Press, 25, 25, true, 200);
    CHECK(!source->IsPressed());  // the old source receives no new presses
    h.Touch(PointerEventType::Release, 25, 25, false, 220);
    CHECK_EQ(clicks, 2);
}

TEST(PressInScrollableContainerIsDelayed) {
    ScrollState state;   // outlives the composition
    Harness h;
    auto source = std::make_shared<MutableInteractionSource>();
    h.Run([&] {
        Column(VerticalScroll(FillMax(Modifier{}, Axis::Both), state), [&] {
            ClickableOptions o;
            o.interactionSource = source;
            Box(Clickable(SizeMod(Modifier{}, Dp(50), Dp(50)), [] {}, o));
            Box(SizeMod(Modifier{}, Dp(50), Dp(300)));
        });
    });
    std::vector<Interaction> events;
    const auto subscription = source->Subscribe([&](const Interaction& i) { events.push_back(i); });
    h.Touch(PointerEventType::Press, 10, 13, true, 0);
    CHECK(!source->IsPressed());                       // TapTimeout not yet passed
    CHECK(events.empty());
    h.Touch(PointerEventType::Release, 11, 14, false, 20);
    CHECK(!source->IsPressed());                       // a quick tap shows a brief press, then releases
    CHECK_EQ(events.size(), std::size_t(2));
    if (events.size() == 2) {
        CHECK(events[0].phase == Interaction::Phase::Start);
        CHECK(events[0].position == (Offset{ 10, 13 }));    // original down, not up or the origin
        CHECK(events[1].phase == Interaction::Phase::End);
        CHECK_EQ(events[0].id, events[1].id);
    }
    source->Unsubscribe(subscription);
}

TEST(ToggleableExposesStateAndFlips) {
    Harness h;
    rt::State<bool> on(false);
    h.Run([&] {
        ClickableOptions o;
        o.role = Role::Switch;
        Box(Toggleable(SizeMod(Modifier{}, Dp(50), Dp(50)), on.Get(), [&](bool v) { on.Set(v); }, o));
    });
    auto tree = h.owner.BuildSemanticsTree();
    CHECK_EQ(int(tree.children.size()), 1);
    CHECK_EQ(*tree.children[0].config.toggleableState, 0);
    CHECK(tree.children[0].config.role == Role::Switch);
    h.Touch(PointerEventType::Press, 10, 10, true, 0);
    h.Touch(PointerEventType::Release, 10, 10, false, 50);
    h.composition.Recompose();
    h.owner.MeasureAndLayout({ 100, 100 });
    CHECK(on.Peek());
    CHECK_EQ(*h.owner.BuildSemanticsTree().children[0].config.toggleableState, 1);
}

TEST(DisabledClickableKeepsSemanticsButIgnoresTaps) {
    Harness h;
    int clicks = 0;
    h.Run([&] {
        Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&] {
            ClickableOptions o;
            o.enabled = false;
            o.onClickLabel = "Open";
            Box(Clickable(SizeMod(Modifier{}, Dp(50), Dp(50)), [&] { ++clicks; }, o));
        });
    });
    h.Touch(PointerEventType::Press, 10, 10, true, 0);
    h.Touch(PointerEventType::Release, 10, 10, false, 50);
    CHECK_EQ(clicks, 0);
    const auto tree = h.owner.BuildSemanticsTree();
    CHECK_EQ(int(tree.children.size()), 1);
    CHECK(tree.children[0].config.disabled);
    CHECK(tree.children[0].config.onClickLabel.has_value());
    if (tree.children[0].config.onClickLabel) CHECK_EQ(*tree.children[0].config.onClickLabel, std::string("Open"));
}

TEST(HoverEntersAndExitsAsTheMouseMoves) {
    Harness h;
    auto a = std::make_shared<MutableInteractionSource>(), b = std::make_shared<MutableInteractionSource>();
    h.Run([&] {
        Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&] {
            Row(Modifier{}, Arrangement::Start(), AlignmentV::Top(), [&] {
                ClickableOptions oa; oa.interactionSource = a;
                ClickableOptions ob; ob.interactionSource = b;
                Box(Clickable(SizeMod(Modifier{}, Dp(40), Dp(40)), [] {}, oa));
                Box(Clickable(SizeMod(Modifier{}, Dp(40), Dp(40)), [] {}, ob));
            });
        });
    });
    auto mouse = [&](PointerEventType type, float x, std::int64_t t) {
        RawPointerEvent e;
        e.type = type;
        e.uptimeMillis = t;
        e.pointers.push_back({ 7, { x, 20 }, false, PointerType::Mouse, {} });
        h.owner.ProcessPointer(e);
        rt::Dispatcher::Main().RunPending();
    };
    mouse(PointerEventType::Enter, 10, 0);
    CHECK(a->IsHovered());
    CHECK(!b->IsHovered());
    mouse(PointerEventType::Move, 60, 10);   // into b
    CHECK(!a->IsHovered());
    CHECK(b->IsHovered());
    mouse(PointerEventType::Exit, 60, 20);   // leaves the window
    CHECK(!b->IsHovered());
}

#include "kiln/foundation/Draggable.h"

TEST(DraggableDeliversDeltasAfterSlopAndAVelocity) {
    Harness h;
    h.owner.Config().touchSlop = 8;
    float total = 0, velocity = 0;
    auto src = std::make_shared<MutableInteractionSource>();
    bool sawDrag = false;
    h.Run([&] {
        Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&] {
            auto& state = RememberDraggableState([&](float d) { total += d; if (src->IsDragged()) sawDrag = true; });
            DraggableOptions o;
            o.interactionSource = src;
            o.onDragStopped = [&](float v) { velocity = v; };
            Box(Draggable(SizeMod(Modifier{}, Dp(100), Dp(100)), state, Orientation::Horizontal, o));
        });
    });
    std::int64_t t = 0;
    h.Touch(PointerEventType::Press, 10, 50, true, t);
    for (int i = 1; i <= 5; ++i) h.Touch(PointerEventType::Move, 10 + float(i) * 10, 50, true, t += 10);
    h.Touch(PointerEventType::Release, 60, 50, false, t += 10);
    CHECK_EQ(total, 42.0f);              // 50 moved, 8 of it slop
    CHECK(sawDrag);
    CHECK(!src->IsDragged());
    CHECK(velocity > 500);               // ~1000 px/s
    // Vertical movement does not drag a horizontal draggable.
    total = 0;
    h.Touch(PointerEventType::Press, 50, 10, true, t += 1000);
    for (int i = 1; i <= 5; ++i) h.Touch(PointerEventType::Move, 50, 10 + float(i) * 10, true, t += 10);
    h.Touch(PointerEventType::Release, 50, 60, false, t += 10);
    CHECK_EQ(total, 0.0f);
}

TEST(DraggableIgnoresWindowTranslationInDragDistanceAndVelocity) {
    Harness h;
    h.owner.Config().touchSlop = 8;
    float total = 0, velocity = 0;
    h.Run([&] {
        auto& state = RememberDraggableState([&](float delta) { total += delta; });
        DraggableOptions opts;
        opts.onDragStopped = [&](float v) { velocity = v; };
        Box(Draggable(FillMax(Modifier{}, Axis::Both), state, Orientation::Horizontal, opts));
    });
    auto send = [&](PointerEventType type, float screenX, float windowX, bool down, int ms) {
        RawPointerEvent event;
        event.type = type;
        event.uptimeMillis = ms;
        event.windowOriginOnScreen = { windowX, 0 };
        event.pointers.push_back({ 1, { screenX - windowX, 50 }, down, PointerType::Touch, {} });
        h.owner.ProcessPointer(event);
    };
    send(PointerEventType::Press, 50, 0, true, 0);
    send(PointerEventType::Move, 50, 20, true, 10);
    CHECK_EQ(total, 0.0f);    // window moved, finger didn't
    send(PointerEventType::Release, 50, 20, false, 20);
    send(PointerEventType::Press, 50, 20, true, 100);
    for (int step = 1; step <= 5; ++step)
        send(PointerEventType::Move, 50 + 10 * step, 20 + 6 * step, true, 100 + 10 * step);
    send(PointerEventType::Release, 100, 50, false, 151);
    CHECK_EQ(total, 42.0f);   // 50 physical pixels minus touch slop
    CHECK(std::abs(velocity - 1000.0f) < 1.0f);
}

// DragGestureNode: lifting the tracked finger while another is down continues the drag with it.
TEST(DraggableContinuesWithAnotherPointer) {
    Harness h;
    h.owner.Config().touchSlop = 8;
    float total = 0;
    int stops = 0;
    h.Run([&] {
        Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&] {
            auto& state = RememberDraggableState([&](float d) { total += d; });
            DraggableOptions o;
            o.onDragStopped = [&](float) { ++stops; };
            Box(Draggable(SizeMod(Modifier{}, Dp(100), Dp(100)), state, Orientation::Horizontal, o));
        });
    });
    std::int64_t t = 0;
    auto send = [&](PointerEventType type, std::vector<RawPointer> pointers) {
        RawPointerEvent e;
        e.type = type;
        e.uptimeMillis = t += 10;
        e.pointers = std::move(pointers);
        h.owner.ProcessPointer(e);
        rt::Dispatcher::Main().RunPending();
    };
    send(PointerEventType::Press, { { 1, { 10, 50 }, true, PointerType::Touch, {} } });
    send(PointerEventType::Move, { { 1, { 30, 50 }, true, PointerType::Touch, {} } });
    CHECK_EQ(total, 12.0f);   // 20 moved, 8 of it slop
    send(PointerEventType::Press, { { 1, { 30, 50 }, true, PointerType::Touch, {} }, { 2, { 60, 50 }, true, PointerType::Touch, {} } });
    send(PointerEventType::Release, { { 1, { 30, 50 }, false, PointerType::Touch, {} }, { 2, { 60, 50 }, true, PointerType::Touch, {} } });
    CHECK_EQ(stops, 0);       // still dragging, now with the second finger
    send(PointerEventType::Move, { { 2, { 80, 50 }, true, PointerType::Touch, {} } });
    CHECK_EQ(total, 32.0f);
    send(PointerEventType::Release, { { 2, { 80, 50 }, false, PointerType::Touch, {} } });
    CHECK_EQ(stops, 1);
}

// DraggableTest: a mostly vertical diagonal crosses both slops, but the waiting
// vertical ancestor takes it. The same hierarchy still gives shallow drags to the child.
TEST(DraggableYieldsToWaitingScrollableAlignedWithDragAngle) {
    ScrollState scroll;
    Harness h;
    h.owner.Config().touchSlop = 20;
    float inner = 0;
    h.Run([&] {
        auto& drag = RememberDraggableState([&](float d) { inner += d; });
        Box(Scrollable(FillMax(Modifier{}, Axis::Both), scroll, Orientation::Vertical),
            Alignment::TopStart(), false, [&] {
                Box(Draggable(FillMax(Modifier{}, Axis::Both), drag, Orientation::Horizontal));
            });
    });
    h.Touch(PointerEventType::Press, 10, 10, true, 0);
    h.Touch(PointerEventType::Move, 15, 15, true, 10);
    h.Touch(PointerEventType::Move, 15, 25, true, 20);
    h.Touch(PointerEventType::Move, 55, 45, true, 30);
    CHECK_EQ(inner, 0.0f);
    CHECK_EQ(scroll.Value(), 15);
    h.Touch(PointerEventType::Release, 55, 45, false, 100);

    h.Touch(PointerEventType::Press, 10, 10, true, 200);
    h.Touch(PointerEventType::Move, 70, 35, true, 210);
    CHECK_EQ(inner, 40.0f);
    CHECK_EQ(scroll.Value(), 15);
    h.Touch(PointerEventType::Release, 70, 35, false, 300);
}

// DraggableTest.onGesturePickUp_doesNotNeedToWaitForCompleteTouchSlop, with an
// ancestor claiming the first move in Final instead of removing an inner scrollable.
TEST(DraggablePicksUpGestureAfterFinalPassConsumerLetsGo) {
    Harness h;
    h.owner.Config().touchSlop = 8;
    float delta = 0;
    Offset start;
    h.Run([&] {
        auto m = PointerInput(FillMax(Modifier{}, Axis::Both), rt::Keys(1), [](PointerInputScope& s) -> rt::Task<> {
            for (;;) {
                auto e = co_await s.AwaitPointerEvent(PointerEventPass::Final);
                if (e->changes.front().uptimeMillis == 10) e->changes.front().Consume();
            }
        });
        Box(std::move(m), Alignment::TopStart(), false, [&] {
            auto& drag = RememberDraggableState([&](float d) { delta += d; });
            DraggableOptions opts;
            opts.onDragStarted = [&](Offset at) { start = at; };
            Box(Draggable(FillMax(Modifier{}, Axis::Both), drag, Orientation::Horizontal, opts));
        });
    });
    h.Touch(PointerEventType::Press, 10, 10, true, 0);
    h.Touch(PointerEventType::Move, 16, 10, true, 10);   // 6px, consumed in Final
    h.Touch(PointerEventType::Move, 22, 10, true, 20);   // unclaimed in Final: arm pickup
    CHECK_EQ(delta, 0.0f);
    h.Touch(PointerEventType::Move, 23, 10, true, 30);   // start from the original down
    CHECK_EQ(delta, 5.0f);
    CHECK_EQ(start.x, 18.0f);
    h.Touch(PointerEventType::Release, 23, 10, false, 100);
}

TEST(ImmediateDraggableConsumesDownMovesAndUpBeforeChildren) {
    Harness h;
    std::vector<PointerEventType> blocked;
    float delta = 0;
    int starts = 0, stops = 0;
    h.Run([&] {
        auto& drag = RememberDraggableState([&](float d) { delta += d; });
        DraggableOptions opts;
        opts.startDragImmediately = true;
        opts.onDragStarted = [&](Offset) { ++starts; };
        opts.onDragStopped = [&](float) { ++stops; };
        Box(Draggable(FillMax(Modifier{}, Axis::Both), drag, Orientation::Horizontal, opts),
            Alignment::TopStart(), false, [&] {
                Box(PointerInput(FillMax(Modifier{}, Axis::Both), rt::Keys(1), [&](PointerInputScope& s) -> rt::Task<> {
                    for (;;) {
                        auto e = co_await s.AwaitPointerEvent(PointerEventPass::Main);
                        if (e->changes.front().IsConsumed()) blocked.push_back(e->type);
                        else e->changes.front().Consume();
                    }
                }));
            });
    });
    h.Touch(PointerEventType::Press, 10, 10, true, 0);
    CHECK_EQ(starts, 1);
    h.Touch(PointerEventType::Move, 13, 10, true, 10);
    h.Touch(PointerEventType::Release, 13, 10, false, 20);
    CHECK_EQ(delta, 3.0f);
    CHECK_EQ(stops, 1);
    CHECK(blocked == (std::vector{ PointerEventType::Press, PointerEventType::Move, PointerEventType::Release }));
}

// A 2D child is aligned at any angle. It wins even though the vertical parent
// also crosses its slop. A clickable grandchild may consume the down without blocking slop.
TEST(TwoDimensionalDragWinsAgainstAlignedAxisLockedAncestor) {
    for (bool scroll : { false, true }) {
        Harness h;
        h.owner.Config().touchSlop = 10;
        Offset inner;
        float outer = 0;
        h.Run([&] {
            auto& parent = RememberDraggableState([&](float d) { outer += d; });
            Box(Draggable(FillMax(Modifier{}, Axis::Both), parent, Orientation::Vertical),
                Alignment::TopStart(), false, [&] {
                    auto m = FillMax(Modifier{}, Axis::Both);
                    if (scroll) {
                        auto& state = RememberScrollable2DState([&](Offset d) { inner = inner - d; return d; });
                        m = Scrollable2D(std::move(m), state);
                    } else {
                        auto& state = RememberDraggable2DState([&](Offset d) { inner = inner + d; });
                        m = Draggable2D(std::move(m), state);
                    }
                    Box(std::move(m), Alignment::TopStart(), false, [&] {
                        Box(Clickable(FillMax(Modifier{}, Axis::Both), [] {}));
                    });
                });
        });
        h.Touch(PointerEventType::Press, 10, 10, true, 0);
        h.Touch(PointerEventType::Move, 22, 26, true, 10);   // 20 px at a mostly vertical angle
        CHECK_EQ(outer, 0.0f);
        CHECK_EQ(inner.x, 6.0f);
        CHECK_EQ(inner.y, 8.0f);
        h.Touch(PointerEventType::Release, 22, 26, false, 100);
    }
}

TEST(TransformGesturesReportZoomAndRotation) {
    Harness h;
    float zoom = 1, rotation = 0;
    h.Run([&] {
        Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&] {
            Box(PointerInput(SizeMod(Modifier{}, Dp(100), Dp(100)), rt::Keys(0), [&](PointerInputScope& s) {
                return DetectTransformGestures(s, false, [&](Offset, Offset, float z, float r) { zoom *= z; rotation += r; });
            }));
        });
    });
    auto two = [&](PointerEventType type, Offset a, Offset b, bool down, std::int64_t t) {
        RawPointerEvent e;
        e.type = type;
        e.uptimeMillis = t;
        e.pointers.push_back({ 1, a, down, PointerType::Touch, {} });
        e.pointers.push_back({ 2, b, down, PointerType::Touch, {} });
        h.owner.ProcessPointer(e);
        rt::Dispatcher::Main().RunPending();
    };
    std::int64_t t = 0;
    two(PointerEventType::Press, { 40, 50 }, { 60, 50 }, true, t);
    for (int i = 1; i <= 10; ++i) two(PointerEventType::Move, { 40 - float(i) * 2, 50 }, { 60 + float(i) * 2, 50 }, true, t += 10);
    CHECK(zoom > 1.5f);                       // 20 apart -> 60 apart (slop eats the first steps)
    two(PointerEventType::Release, { 20, 50 }, { 80, 50 }, false, t += 10);
    // Quarter turn around (50, 50).
    zoom = 1; rotation = 0;
    two(PointerEventType::Press, { 20, 50 }, { 80, 50 }, true, t += 1000);
    for (int i = 1; i <= 18; ++i) {
        const float a = float(i) * 5 * 3.14159265f / 180;
        two(PointerEventType::Move, { 50 - 30 * std::cos(a), 50 - 30 * std::sin(a) }, { 50 + 30 * std::cos(a), 50 + 30 * std::sin(a) }, true, t += 10);
    }
    // 90 degrees minus what the slop absorbed (three 5-degree steps at a 30 px radius), clockwise.
    CHECK(std::abs(rotation - 75) < 0.5f);
}

TEST(CombinedClickableLongPressHapticsCanBeDisabled) {
    struct Feedback final : HapticFeedback {
        std::vector<HapticFeedbackType> events;
        void PerformHapticFeedback(HapticFeedbackType type) override { events.push_back(type); }
    };
    auto feedback = std::make_shared<Feedback>();
    int longClicks = 0;
    Harness h;
    h.Run([&] {
        auto& c = *rt::Composition::Current();
        c.Provide(LocalHapticFeedback, std::shared_ptr<HapticFeedback>(feedback), [&] {
            Column({}, [&] {
                for (const bool enabled : { true, false }) {
                    ClickableOptions options;
                    options.onLongClick = [&] { ++longClicks; };
                    options.hapticFeedbackEnabled = enabled;
                    Box(Clickable(SizeMod(Modifier{}, 50_dp, 50_dp), [] {}, options));
                }
            });
        });
    });
    using namespace std::chrono_literals;
    h.Touch(PointerEventType::Press, 25, 25, true, 0);
    rt::Dispatcher::Main().AdvanceTimeBy(600ms);
    rt::Dispatcher::Main().RunPending();
    h.Touch(PointerEventType::Release, 25, 25, false, 650);
    CHECK_EQ(longClicks, 1);
    CHECK(feedback->events == std::vector{ HapticFeedbackType::LongPress });
    h.Touch(PointerEventType::Press, 25, 75, true, 1000);
    rt::Dispatcher::Main().AdvanceTimeBy(600ms);
    rt::Dispatcher::Main().RunPending();
    h.Touch(PointerEventType::Release, 25, 75, false, 1650);
    CHECK_EQ(longClicks, 2);
    CHECK(feedback->events == std::vector{ HapticFeedbackType::LongPress });
}

TEST(LongSecondPressKeepsItsDeadlineAndSuppressesTheFirstTap) {
    int taps = 0, doubles = 0, longs = 0;
    Harness h;
    h.owner.Config().longPressTimeoutMillis = 500;
    h.Run([&] {
        ClickableOptions options;
        options.onLongClick = [&] { ++longs; };
        options.onDoubleClick = [&] { ++doubles; };
        Box(Clickable(FillMax(Modifier{}, Axis::Both), [&] { ++taps; }, options));
    });
    auto& dispatcher = rt::Dispatcher::Main();
    using namespace std::chrono_literals;
    h.Touch(PointerEventType::Press, 25, 25, true, 0);
    h.Touch(PointerEventType::Release, 25, 25, false, 30);
    h.Touch(PointerEventType::Press, 25, 25, true, 100);
    dispatcher.AdvanceTimeBy(300ms);
    h.Touch(PointerEventType::Move, 26, 25, true, 400);
    CHECK_EQ(longs, 0);
    dispatcher.AdvanceTimeBy(210ms);
    dispatcher.RunPending();
    CHECK_EQ(longs, 1);
    h.Touch(PointerEventType::Release, 26, 25, false, 650);
    CHECK_EQ(taps, 0);
    CHECK_EQ(doubles, 0);
}

TEST(CombinedClickableLongAndDoubleClick) {
    Harness h;
    int clicks = 0, longs = 0, doubles = 0;
    h.Run([&] {
        Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&] {
            ClickableOptions o;
            o.onLongClick = [&] { ++longs; };
            o.onDoubleClick = [&] { ++doubles; };
            Box(Clickable(SizeMod(Modifier{}, Dp(60), Dp(60)), [&] { ++clicks; }, o));
        });
    });
    auto& d = rt::Dispatcher::Main();
    (void)d;
    h.Touch(PointerEventType::Press, 30, 30, true, 0);
    h.Touch(PointerEventType::Release, 30, 30, false, 50);
    h.Touch(PointerEventType::Press, 30, 30, true, 120);
    h.Touch(PointerEventType::Release, 30, 30, false, 170);
    CHECK_EQ(doubles, 1);
    CHECK_EQ(clicks, 0);
    const auto tree = h.owner.BuildSemanticsTree();
    CHECK(bool(tree.children[0].config.onLongClick));
}

namespace {
    void Mouse(Harness& h, PointerEventType type, float x, float y, bool down, std::int64_t t) {
        RawPointerEvent e;
        e.type = type;
        e.uptimeMillis = t;
        e.buttons = down ? 1 : 0;
        e.pointers.push_back({ 1, { x, y }, down, PointerType::Mouse, {} });
        h.owner.ProcessPointer(e);
        rt::Dispatcher::Main().RunPending();
    }
    rt::Task<> RecordPresses(PointerInputScope& s, std::vector<Offset>& at) {
        for (;;) {
            auto e = co_await s.AwaitPointerEvent();
            if (e->type == PointerEventType::Press) at.push_back(e->changes[0].position);
        }
    }
}

TEST(HitTestUsesTheModifiersOwnCoordinator) {
    Harness h;
    std::vector<Offset> presses;
    h.Run([&] {
        // Pointer input after the padding: hit and positioned within the padded area.
        Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&] {
            Box(PointerInput(Padding(SizeMod(Modifier{}, Dp(60), Dp(60)), Dp(10)), rt::Keys(1),
                             [&](PointerInputScope& s) { return RecordPresses(s, presses); }));
        });
    });
    Mouse(h, PointerEventType::Press, 5, 5, true, 0);
    Mouse(h, PointerEventType::Release, 5, 5, false, 10);
    CHECK(presses.empty());
    Mouse(h, PointerEventType::Press, 15, 25, true, 100);
    Mouse(h, PointerEventType::Release, 15, 25, false, 110);
    CHECK_EQ(presses.size(), 1u);
    CHECK_EQ(presses[0].x, 5.0f);
    CHECK_EQ(presses[0].y, 15.0f);
}

TEST(HitTestSkipsParentsOfAnOverflowingChild) {
    Harness h;
    std::vector<Offset> parent, child;
    h.Run([&] {
        Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&] {
            Box(PointerInput(SizeMod(Modifier{}, Dp(40), Dp(40)), rt::Keys(1), [&](PointerInputScope& s) { return RecordPresses(s, parent); }),
                Alignment::TopStart(), false, [&] {
                Box(PointerInput(SizeMod(OffsetMod(Modifier{}, Dp(50), Dp(0)), Dp(30), Dp(30)), rt::Keys(1),
                                 [&](PointerInputScope& s) { return RecordPresses(s, child); }));
            });
        });
    });
    // Outside the parent, on its child: only the child sees it (outOfBoundsHit; the parent
    // would need interceptOutOfBoundsChildEvents), in its own space.
    Mouse(h, PointerEventType::Press, 60, 10, true, 0);
    CHECK_EQ(child.size(), 1u);
    CHECK_EQ(parent.size(), 0u);
    CHECK_EQ(child[0].x, 10.0f);
    Mouse(h, PointerEventType::Release, 60, 10, false, 10);
    // Outside both: nobody.
    Mouse(h, PointerEventType::Press, 60, 60, true, 100);
    CHECK_EQ(parent.size(), 0u);
    CHECK_EQ(child.size(), 1u);
}

TEST(HitTestFollowsPerspectiveLayers) {
    Harness h;
    int clicks = 0;
    h.Run([&] {
        // Tipped 80 degrees about the horizontal axis: a thin band around y = 50.
        GraphicsLayerParams p;
        p.rotationX = 80;
        Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&, p] {
            Box(Clickable(SizeMod(GraphicsLayer(Modifier{}, p), Dp(100), Dp(100)), [&] { ++clicks; }));
        });
    });
    Tap(h, 50, 10, 1000);
    CHECK_EQ(clicks, 0);
    Tap(h, 50, 50, 2000);
    CHECK_EQ(clicks, 1);
}

TEST(HitTestFollowsTheClipShape) {
    Harness h;
    int clicks = 0;
    h.Run([&] {
        Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&] {
            Box(Clickable(Clip(SizeMod(Modifier{}, Dp(100), Dp(100)), CornerShape::Pill()), [&] { ++clicks; }));
        });
    });
    Tap(h, 6, 6, 1000);      // inside the bounds, outside the circle
    CHECK_EQ(clicks, 0);
    Tap(h, 50, 50, 2000);
    CHECK_EQ(clicks, 1);
}

namespace {
    struct CountingSound final : ui::SoundEffect {
        int clicks = 0;
        void PlayClickSound() override { ++clicks; }
    };
}

TEST(ClicksPlayTheLocalSoundUnlessTurnedOff) {
    Harness h;
    auto sound = std::make_shared<CountingSound>();
    int clicks = 0;
    bool soundsOn = true;
    rt::State<int> recompose(0);
    h.Run([&] {
        recompose.Get();
        auto* c = rt::Composition::Current();
        c->Provide(ui::LocalSoundEffect, std::shared_ptr<ui::SoundEffect>(sound), [&] {
            SoundEffectOnInteraction(soundsOn, [&] {
                Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&] {
                    Box(Clickable(SizeMod(Modifier{}, Dp(60), Dp(60)), [&] { ++clicks; }));
                });
            });
        });
    });
    Tap(h, 30, 30, 1000);
    CHECK_EQ(clicks, 1);
    CHECK_EQ(sound->clicks, 1);
    soundsOn = false;
    recompose.Set(1);
    h.composition.Recompose();
    h.owner.MeasureAndLayout({ 100, 100 });
    Tap(h, 30, 30, 2000);
    CHECK_EQ(clicks, 2);
    CHECK_EQ(sound->clicks, 1);
}

TEST(PointerButtonsFoldStylusButtons) {
    PointerButtons none;
    CHECK(!none.AreAnyPressed());
    CHECK_EQ(none.IndexOfFirstPressed(), -1);
    CHECK_EQ(none.IndexOfLastPressed(), -1);
    // The stylus side buttons read as primary and secondary.
    PointerButtons stylus(PointerButtons::StylusPrimary);
    CHECK(stylus.IsPrimaryPressed());
    CHECK(!stylus.IsSecondaryPressed());
    CHECK_EQ(stylus.IndexOfFirstPressed(), 0);
    PointerButtons side(PointerButtons::StylusSecondary | PointerButtons::Forward);
    CHECK(side.IsSecondaryPressed());
    CHECK(side.IsPressed(1));
    CHECK(side.IsPressed(4));
    CHECK_EQ(side.IndexOfFirstPressed(), 1);
    CHECK_EQ(side.IndexOfLastPressed(), 4);
}

namespace {
    rt::Task<> LogEvents(PointerInputScope& s, std::string name, std::vector<std::string>& log, bool intercept) {
        s.SetInterceptOutOfBoundsChildEvents(intercept);
        for (;;) { co_await s.AwaitPointerEvent(); log.push_back(name); }
    }
    rt::Task<> ReadPadding(PointerInputScope& s, Size& out) {
        for (;;) { co_await s.AwaitPointerEvent(); out = s.ExtendedTouchPadding(); }
    }
}

// LayoutNodeTest.hitTest_pointerInputFilterHit_outsideParent{,_interceptOutOfBoundsChildEvents}:
// a child placed past its parent's bounds is hit alone, unless the parent intercepts.
TEST(PointerOutOfBoundsChildSkipsParentUnlessIntercepting) {
    for (bool intercept : { false, true }) {
        Harness h;
        std::vector<std::string> log;
        h.Run([&] {
            Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&] {
                Box(PointerInput(SizeMod(Modifier{}, Dp(10), Dp(10)), rt::Keys(1),
                                 [&, intercept](PointerInputScope& s) { return LogEvents(s, "outer", log, intercept); }),
                    Alignment::TopStart(), false, [&] {
                    Box(PointerInput(OffsetMod(SizeMod(Modifier{}, Dp(10), Dp(10)), Dp(60), Dp(60)), rt::Keys(1),
                                     [&](PointerInputScope& s) { return LogEvents(s, "inner", log, false); }));
                });
            });
        });
        // The handlers start on their first event: a press inside the parent starts it.
        h.Touch(PointerEventType::Press, 5, 5, true, 0);
        h.Touch(PointerEventType::Release, 5, 5, false, 10);
        log.clear();
        h.Touch(PointerEventType::Press, 65, 65, true, 20);
        std::vector<std::string> expect = intercept ? std::vector<std::string>{ "inner", "outer" } : std::vector<std::string>{ "inner" };
        CHECK(log == expect);
        h.Touch(PointerEventType::Release, 65, 65, false, 30);
    }
}

TEST(PointerInputScopeExtendedTouchPadding) {
    Harness h;
    Size padding{ -1, -1 };
    h.Run([&] {
        Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&] {
            Box(PointerInput(SizeMod(Modifier{}, Dp(40), Dp(60)), rt::Keys(1), [&](PointerInputScope& s) { return ReadPadding(s, padding); }));
        });
    });
    h.Touch(PointerEventType::Press, 5, 5, true, 0);
    CHECK_EQ(padding.width, 4.f);    // (48 - 40) / 2
    CHECK_EQ(padding.height, 0.f);
}

namespace {
    rt::Task<> CountStarts(PointerInputScope& s, int& starts) {
        ++starts;
        for (;;) co_await s.AwaitPointerEvent();
    }
}

// SuspendingPointerInputModifierNodeImpl.onViewConfigurationChange restarts the handler; an
// unchanged configuration leaves it running.
TEST(PointerInputRestartsOnViewConfigurationChange) {
    Harness h;
    int starts = 0;
    h.Run([&] {
        Box(PointerInput(FillMax(Modifier{}, Axis::Both), rt::Keys(1), [&](PointerInputScope& s) { return CountStarts(s, starts); }));
    });
    h.Touch(PointerEventType::Press, 5, 5, true, 0);
    h.Touch(PointerEventType::Release, 5, 5, false, 10);
    CHECK_EQ(starts, 1);
    ViewConfiguration c = h.owner.Config();
    h.owner.SetViewConfiguration(c);
    h.Touch(PointerEventType::Press, 5, 5, true, 20);
    h.Touch(PointerEventType::Release, 5, 5, false, 30);
    CHECK_EQ(starts, 1);
    c.touchSlop += 4;
    h.owner.SetViewConfiguration(c);
    h.Touch(PointerEventType::Press, 5, 5, true, 40);
    h.Touch(PointerEventType::Release, 5, 5, false, 50);
    CHECK_EQ(starts, 2);
}

namespace {
    // A raw pointer input node that logs Main-pass events and may share with siblings.
    struct ShareParams {
        std::string name;
        std::vector<std::string>* log = nullptr;
        bool share = false;
        bool operator==(const ShareParams&) const = default;
    };
    class ShareNode final : public ModifierNode, public PointerInputModifier {
    public:
        ShareParams params;
        explicit ShareNode(ShareParams p) : params(std::move(p)) {}
        void OnParamsChanged() {}
        PointerInputModifier* AsPointerInput() override { return this; }
        void OnPointerEvent(PointerEvent&, PointerEventPass pass, IntSize) override {
            if (pass == PointerEventPass::Main) params.log->push_back(params.name);
        }
        void OnCancelPointerInput() override {}
        bool SharePointerInputWithSiblings() const override { return params.share; }
    };
    Modifier Share(Modifier m, std::string name, std::vector<std::string>& log, bool share) {
        return m.With<ShareNode>(ShareParams{ std::move(name), &log, share });
    }
}

// PointerInputModifierNode.sharePointerInputWithSiblings: overlapping siblings both get the
// event when the top one shares; otherwise only the top one.
TEST(PointerSharesWithSiblingsUnderIt) {
    for (bool share : { false, true }) {
        Harness h;
        std::vector<std::string> log;
        h.Run([&] {
            Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&] {
                Box(Share(SizeMod(Modifier{}, Dp(50), Dp(50)), "bottom", log, false));
                Box(Share(SizeMod(Modifier{}, Dp(50), Dp(50)), "top", log, share));
            });
        });
        h.Touch(PointerEventType::Press, 10, 10, true, 0);
        std::vector<std::string> expect = share ? std::vector<std::string>{ "bottom", "top" } : std::vector<std::string>{ "top" };
        CHECK(log == expect);
    }
}

// Compose hits and draws siblings in one order: zIndex, then the order they were placed in.
TEST(ATapGoesToTheSiblingPlacedLast) {
    struct Reversed final : MeasurePolicy {
        MeasureResult Measure(MeasureScope& s, std::span<Measurable* const> children, const Constraints& c) override {
            std::vector<Placeable*> ps;
            for (Measurable* m : children) ps.push_back(&m->Measure(c));
            return s.Layout(c.maxWidth, c.maxHeight, [ps](PlacementScope& p) {
                for (auto it = ps.rbegin(); it != ps.rend(); ++it) p.Place(**it, 0, 0);
            });
        }
    };
    Harness h;
    std::string tapped, drawn;
    rt::State<int> width{ 40 };
    auto child = [&](std::string name) {
        Modifier m = SizeMod(Modifier{}, Dp(float(name == "first" ? 50 : width.Get())), Dp(50));
        Box(Clickable(DrawBehind(m, [&drawn, name](DrawScope&) { drawn = name; }), [&tapped, name] { tapped = name; }));
    };
    auto policy = std::make_shared<Reversed>();
    h.Run([&] {
        Layout({}, policy, [&] {
            rt::Composition::Current()->Child([&] { child("first"); }, rt::Key(1));
            rt::Composition::Current()->Child([&] { child("second"); }, rt::Key(2));
        });
    });
    auto check = [&](const char* expected, std::int64_t t) {
        tapped = drawn = "";
        Owner::SetDrawRetention(false);   // every child draws, not what changed
        h.owner.Draw(DrawTarget{});
        Owner::SetDrawRetention(true);
        h.Touch(PointerEventType::Press, 10, 10, true, t);
        h.Touch(PointerEventType::Release, 10, 10, false, t + 10);
        CHECK_EQ(drawn, expected);
        CHECK_EQ(tapped, expected);
    };
    check("first", 1000);
    // One of them laid out again on its own stays where it was in the order.
    width.Set(45);
    rt::Composition::RecomposeAll();
    h.owner.MeasureAndLayout({ 100, 100 });
    check("first", 3000);
}

namespace {
    // "First" and "Second" appear before "Go" while `on`; what each does, and who was told.
    struct Inserted {
        Harness h;
        rt::State<bool> on{ false };
        std::vector<std::string> told;
        std::shared_ptr<MutableInteractionSource> none;
        float goAt = 0;
        void Run(kiln::Function<Modifier(Modifier, std::string)> with) {
            h.Run([this, with] {
                Column(FillMax(Modifier{}, Axis::Both), [this, with] {
                    if (on.Get()) {
                        Box(with(SizeMod(Modifier{}, Dp(60), Dp(20)), "first"));
                        Box(with(SizeMod(Modifier{}, Dp(60), Dp(20)), "second"));
                    }
                    Box(with(SizeMod(Modifier{}, Dp(60), Dp(20)), "go"));
                });
            });
        }
        void Show(bool shown) {
            on.Set(shown);
            h.composition.Recompose();
            h.owner.MeasureAndLayout({ 100, 100 });
            goAt = shown ? 40 : 0;
        }
        void Tap(float y, std::int64_t t) {
            h.Touch(PointerEventType::Press, 10, y, true, t);
            h.Touch(PointerEventType::Release, 10, y, false, t + 20);
        }
        std::vector<std::string> Take() { return std::exchange(told, {}); }
        void TapAll(std::int64_t t) {
            Tap(goAt + 10, t);
            CHECK(Take() == std::vector<std::string>{ "go" });
            if (!goAt) return;
            Tap(10, t + 1000);
            CHECK(Take() == std::vector<std::string>{ "first" });
            Tap(30, t + 2000);
            CHECK(Take() == std::vector<std::string>{ "second" });
        }
        void Check() {
            TapAll(0);      // starts the handlers
            Show(true);
            TapAll(10000);
            Show(false);
            TapAll(20000);
            Show(true);
            TapAll(30000);
        }
    };
}

TEST(HandlersStayWithTheirElementWhenOthersAppearBefore) {
    using Mod = kiln::Function<Modifier(Modifier, std::string)>;
    for (const auto& make : std::vector<kiln::Function<Mod(Inserted&)>>{
             [](Inserted& i) { return Mod([&i](Modifier m, std::string name) { return Clickable(std::move(m), [&i, name] { i.told.push_back(name); }); }); },
             [](Inserted& i) { return Mod([&i](Modifier m, std::string name) { return Toggleable(std::move(m), false, [&i, name](bool) { i.told.push_back(name); }); }); },
             [](Inserted& i) { return Mod([&i](Modifier m, std::string name) {
                 return DetectTaps(std::move(m), { .onTap = [&i, name](Offset) { i.told.push_back(name); } });
             }); },
             [](Inserted& i) { return Mod([&i](Modifier m, std::string name) {
                 return OnPointerEvents(std::move(m), [&i, name](PointerEventType type, const std::vector<PointerSample>&) {
                     if (type == PointerEventType::Release) i.told.push_back(name);
                     return true;
                 });
             }); },
         }) {
        Inserted i;
        i.Run(make(i));
        i.Check();
    }
}

TEST(DragsStayWithTheirElementWhenOthersAppearBefore) {
    Inserted i;
    i.Run([&i](Modifier m, std::string name) {
        return DetectDrags(std::move(m), { .onDrag = [&i, name](Offset, Offset) { i.told.push_back(name); }, .onDragEnd = [&i, name] { i.told.push_back(name + " end"); } });
    });
    const auto drag = [&](float y, std::int64_t t, bool insert) {
        i.h.Touch(PointerEventType::Press, 10, y, true, t);
        i.h.Touch(PointerEventType::Move, 40, y, true, t + 20);
        if (insert) i.Show(true);
        i.h.Touch(PointerEventType::Release, 40, y, false, t + 40);
    };
    drag(10, 0, false);
    CHECK(i.Take() == std::vector<std::string>({ "go", "go end" }));
    // Dragged while the others appear: it goes on, and ends for the same one.
    drag(10, 1000, true);
    CHECK(i.Take() == std::vector<std::string>({ "go", "go end" }));
    drag(50, 2000, false);
    CHECK(i.Take() == std::vector<std::string>({ "go", "go end" }));
    drag(10, 3000, false);
    CHECK(i.Take() == std::vector<std::string>({ "first", "first end" }));
}

TEST(PressGoesOnWhenOthersAppearBefore) {
    for (const bool ownSource : { false, true }) {
        Inserted i;
        std::map<std::string, std::shared_ptr<MutableInteractionSource>> sources;
        std::vector<std::string> pressed;
        i.Run([&](Modifier m, std::string name) {
            ClickableOptions o;
            if (ownSource) {
                auto& s = sources[name];
                if (!s) s = std::make_shared<MutableInteractionSource>();
                o.interactionSource = s;
            }
            return Clickable(std::move(m), [&i, name] { i.told.push_back(name); }, o);
        });
        i.h.Touch(PointerEventType::Press, 10, 10, true, 0);
        i.Show(true);
        if (ownSource) { CHECK(sources["go"]->IsPressed()); CHECK(!sources["first"]->IsPressed()); }
        // Composed again meanwhile, and the others gone again.
        i.Show(false);
        if (ownSource) CHECK(sources["go"]->IsPressed());
        i.h.Touch(PointerEventType::Release, 10, 10, false, 60);
        CHECK(i.Take() == std::vector<std::string>{ "go" });
        if (ownSource) CHECK(!sources["go"]->IsPressed());

        // The same with a key.
        i.h.owner.SetInputMode(InputMode::Keyboard);
        const auto key = [&](int code, KeyEventType type) { KeyEvent e{ code, type, 0 }; i.h.owner.DispatchKeyEvent(e); };
        key(keys::Tab, KeyEventType::KeyDown);
        key(keys::Tab, KeyEventType::KeyUp);
        CHECK(i.h.owner.ActiveFocus() != nullptr);
        key(keys::Enter, KeyEventType::KeyDown);
        i.Show(true);
        if (ownSource) { CHECK(sources["go"]->IsPressed()); CHECK(sources["go"]->IsFocused()); CHECK(!sources["first"]->IsFocused()); }
        key(keys::Enter, KeyEventType::KeyUp);
        CHECK(i.Take() == std::vector<std::string>{ "go" });
        if (ownSource) CHECK(!sources["go"]->IsPressed());
    }
}

TEST(FocusShowsOnTheSourceTheElementHasNow) {
    Harness h;
    auto a = std::make_shared<MutableInteractionSource>(), b = std::make_shared<MutableInteractionSource>();
    rt::State<int> which(0);
    h.Run([&] {
        Column(Modifier{}, [&] { Box(Focusable(SizeMod(Modifier{}, Dp(40), Dp(40)), Focusability::Always, {}, which.Get() == 0 ? a : which.Get() == 1 ? b : nullptr)); });
    });
    const auto show = [&](int n) { which.Set(n); h.composition.Recompose(); h.owner.MeasureAndLayout({ 100, 100 }); };
    h.owner.SetInputMode(InputMode::Keyboard);
    KeyEvent tab{ keys::Tab, KeyEventType::KeyDown, 0 };
    h.owner.DispatchKeyEvent(tab);
    CHECK(a->IsFocused());
    show(1);
    CHECK(!a->IsFocused());
    CHECK(b->IsFocused());
    show(2);
    CHECK(!b->IsFocused());
    show(0);
    CHECK(a->IsFocused());
}

TEST(AHandlerOfAnotherKindEndsTheOneBeforeWithItsOwnCallbacks) {
    Harness h;
    rt::State<bool> drags(false);
    std::vector<std::string> told;
    h.Run([&] {
        Column(FillMax(Modifier{}, Axis::Both), [&] {
            const auto m = SizeMod(Modifier{}, Dp(60), Dp(60));
            Box(drags.Get() ? DetectDrags(m, { .onDragCancel = [&] { told.push_back("drag cancel"); } })
                            : DetectTaps(m, { .onPress = [&](Offset) { told.push_back("press"); }, .onPressEnd = [&](bool r) { told.push_back(r ? "up" : "gone"); } }));
        });
    });
    h.Touch(PointerEventType::Press, 10, 10, true, 0);
    drags.Set(true);
    h.composition.Recompose();
    h.owner.MeasureAndLayout({ 100, 100 });
    CHECK_EQ(told.front(), std::string("press"));
    CHECK(std::find(told.begin(), told.end(), std::string("drag cancel")) == told.end());
    h.Touch(PointerEventType::Release, 10, 10, false, 60);
}

// onCancelPointerInput: handlers get every pointer as a consumed up, and gestures end as cancelled.
TEST(ACancelledPointerEndsTheGestureOfEachDetector) {
    std::vector<std::string> told;
    const auto tell = [&](std::string s) { told.push_back(std::move(s)); };
    const auto say = [&](Offset at) { return " " + std::to_string(int(at.x)) + "," + std::to_string(int(at.y)); };
    rt::State<int> kind(0);
    Harness h;
    h.Run([&] {
        const auto m = FillMax(Modifier{}, Axis::Both);
        const DragGestures drags{ .afterLongPress = kind.Get() == 2, .onDragStart = [&](Offset at) { tell("start" + say(at)); },
                                  .onDragEnd = [&] { tell("end"); }, .onDragCancel = [&] { tell("cancel"); } };
        const TapGestures taps{ .onPress = [&](Offset at) { tell("press" + say(at)); }, .onPressEnd = [&](bool up) { tell(up ? "up" : "gone"); },
                                .onTap = [&](Offset) { tell("tap"); } };
        Box(kind.Get() == 0 ? DetectTaps(m, taps) : kind.Get() < 3 ? DetectDrags(m, drags)
                            : OnPointerEvents(m, [&](PointerEventType type, const std::vector<PointerSample>& all) {
            if (type != PointerEventType::Move) tell((type == PointerEventType::Release ? "release " : "down ") + std::to_string(all.size()) + (all[0].pressed ? " pressed" : "") + (all[0].consumed ? " consumed" : ""));
            return false;
        }));
    });
    RawPointerEvent cancel;
    cancel.cancel = true;
    const auto show = [&](int k) { kind.Set(k); h.composition.Recompose(); h.owner.MeasureAndLayout({ 100, 100 }); told.clear(); };
    const auto heard = [&](std::vector<std::string> want) { rt::Dispatcher::Main().RunPending(); CHECK(told == want); told.clear(); };

    h.Touch(PointerEventType::Press, 20, 10, true, 0);
    h.owner.ProcessPointer(cancel);
    heard({ "press 20,10", "gone" });
    h.owner.ProcessPointer(cancel);   // nothing is down
    heard({});
    h.Touch(PointerEventType::Press, 20, 10, true, 100);
    h.Touch(PointerEventType::Release, 20, 10, false, 120);
    heard({ "press 20,10", "tap", "up" });   // as code after tryAwaitRelease runs
    h.owner.ProcessPointer(cancel);
    heard({});

    show(1);
    h.Touch(PointerEventType::Press, 20, 10, true, 1000);
    h.Touch(PointerEventType::Move, 60, 10, true, 1016);
    heard({ "start 60,10" });   // where the finger is, not where it went down
    h.owner.ProcessPointer(cancel);
    heard({ "cancel" });
    h.Touch(PointerEventType::Press, 20, 10, true, 1100);
    h.owner.ProcessPointer(cancel);   // before it is a drag
    heard({});
    h.Touch(PointerEventType::Press, 20, 10, true, 1200);
    h.Touch(PointerEventType::Move, 70, 10, true, 1216);
    h.Touch(PointerEventType::Release, 70, 10, false, 1232);
    heard({ "start 70,10", "end" });

    show(3);
    h.Touch(PointerEventType::Press, 20, 10, true, 2000);
    h.owner.ProcessPointer(cancel);
    heard({ "down 1 pressed", "release 1 consumed" });
}

// NodeCoordinator.hitTest: what is too small to touch also counts near it, inside a clickable parent
// and past a rounded clip; what is hit itself is not taken away from by a sibling that is only near.
TEST(ATouchNearASmallTargetReachesItInsideOthersAndPastAClip) {
    Harness h;
    std::string got;
    const auto says = [&](const char* s) { return [&got, s] { got += s; }; };
    const auto tap = [&](float x, float y, PointerType type = PointerType::Touch) {
        got.clear();
        static std::int64_t t = 0;
        for (const bool down : { true, false }) {
            RawPointerEvent e;
            e.type = down ? PointerEventType::Press : PointerEventType::Release;
            e.uptimeMillis = t += 500;
            e.buttons = down && type == PointerType::Mouse ? 1 : 0;
            e.pointers.push_back({ 1, { x, y }, down, type, {} });
            h.owner.ProcessPointer(e);
            rt::Dispatcher::Main().RunPending();
        }
        return got;
    };
    h.Run([&] {
        Box(Clickable(SizeMod(Modifier{}, Dp(100), Dp(100)), says("row")), Alignment::Center(), false, [&] {
            Box(Clickable(Clip(SizeMod(Modifier{}, Dp(20), Dp(20)), CornerShape::Pill()), says("button")));
        });
    });
    CHECK_EQ(tap(50, 50), std::string("button"));
    CHECK_EQ(tap(41, 41), std::string("button"));   // in its corner, outside the circle
    CHECK_EQ(tap(30, 50), std::string("button"));   // beside it, within 48 dp
    CHECK_EQ(tap(20, 50), std::string("row"));
    CHECK_EQ(tap(41, 41, PointerType::Mouse), std::string("row"));
    CHECK_EQ(tap(30, 50, PointerType::Mouse), std::string("row"));

    Harness two;
    std::string which;
    two.Run([&] {
        Row(Modifier{}, [&] {
            Box(Clickable(SizeMod(Modifier{}, Dp(20), Dp(20)), [&] { which += "a"; }));
            Box(Clickable(SizeMod(Modifier{}, Dp(20), Dp(20)), [&] { which += "b"; }));
        });
    });
    two.Touch(PointerEventType::Press, 18, 10, true, 0);
    two.Touch(PointerEventType::Release, 18, 10, false, 30);
    two.Touch(PointerEventType::Press, 48, 10, true, 1000);
    two.Touch(PointerEventType::Release, 48, 10, false, 1030);
    CHECK_EQ(which, std::string("ab"));
}
