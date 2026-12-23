// The public UI testing library (kiln_ui_test): finders, actions, asserts, the clock and the
// failure messages, the way an app's tests use it.
#include "Check.h"

#include "kiln/test/ComposeUiTest.h"
#include "kiln/test/DeviceConfigurationOverride.h"
#include "kiln/test/StateRestorationTester.h"
#include "kiln/runtime/Saveable.h"
#include "kiln/ui/Configuration.h"
#include "kiln/ui/Locals.h"
#include "kiln/ui/PlatformServices.h"

#include "kiln/foundation/Animate.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Focus.h"
#include "kiln/foundation/Gestures.h"
#include "kiln/foundation/Lazy.h"
#include "kiln/foundation/Scroll.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/foundation/Subcompose.h"
#include "kiln/foundation/text/BasicText.h"
#include "kiln/material3/Button.h"
#include "kiln/material3/Checkbox.h"
#include "kiln/material3/MaterialTheme.h"
#include "kiln/material3/Slider.h"
#include "kiln/material3/Text.h"
#include "kiln/material3/TextField.h"

#include <fstream>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::material3;
using namespace kiln::test;
using ui::Modifier;

namespace {
    // The message an assertion throws, or empty when it passes.
    template <typename F>
    std::string Failure(F&& f) {
        try {
            f();
        } catch (const AssertionError& e) {
            return e.what();
        }
        return {};
    }
    bool Has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }
}

TEST(UiTestClicksAButtonAndSeesTheText) {
    ComposeUiTest t;
    rt::State<int> count{ 0 };
    t.SetContent([&] {
        MaterialTheme([&] {
            Column({}, [&] {
                Text(count.Get() == 1 ? "Pressed 1 time" : "Pressed " + std::to_string(count.Get()) + " times", TestTag({}, "label"));
                Button([&] { count.Set(count.Get() + 1); }, TestTag({}, "add"), {}, [] { Text("Add"); });
            });
        });
    });
    t.OnNodeWithText("Pressed 0 times").AssertIsDisplayed();
    // The button merges its label: found by its text, it is the clickable node.
    t.OnNodeWithText("Add").AssertHasClickAction().AssertIsEnabled().PerformClick();
    CHECK_EQ(count.Peek(), 1);
    t.OnNodeWithText("Pressed 1 time").AssertExists();
    t.OnNodeWithTag("label").AssertTextEquals({ "Pressed 1 time" });
    t.OnNodeWithTag("add").Assert(HasRole(ui::Role::Button)).AssertHeightIsAtLeast(40);
    // Unmerged, the label is its own node under the button.
    t.OnNodeWithText("Add", false, false, true).OnParent().Assert(HasTestTag("add"));
    t.OnAllNodes(HasClickAction()).AssertCountEquals(1);
    t.OnNode(HasText("pressed", true, true)).AssertExists();
    t.OnNode(HasAnyChild(HasText("Add")), true).Assert(HasTestTag("add"));
    t.OnNodeWithText("Add").PerformClick().PerformClick();
    t.OnNodeWithTag("label").AssertTextContains("3 times", true);
}

TEST(UiTestWaitsForContentComposedDuringMeasure) {
    ComposeUiTest t;
    rt::State<int> count{ 0 };
    t.SetContent([&] {
        foundation::BoxWithConstraints({}, ui::Alignment::TopStart(), false, [&](const foundation::BoxWithConstraintsScope&) {
            BasicText(std::to_string(count.Get()), TestTag({}, "count"));
        });
    });
    // From a task of the main thread, as a loader's answer comes.
    for (int i = 1; i <= 2; ++i) {
        rt::Dispatcher::Main().Post([&, i] { count.Set(i); });
        t.WaitForIdle();
        t.OnNodeWithTag("count").AssertTextEquals({ std::to_string(i) });
    }
}

TEST(UiTestReportsWhatFailed) {
    ComposeUiTest t;
    t.SetContent([] {
        Column({}, [] {
            Box(TestTag(Clickable(SizeMod({}, 40_dp, 20_dp), [] {}), "one"));
            Box(TestTag(SizeMod({}, 40_dp, 20_dp), "two"));
            Box(TestTag(SizeMod({}, 40_dp, 20_dp), "two"));
        });
    });
    std::string m = Failure([&] { t.OnNodeWithTag("missing").AssertExists(); });
    CHECK(Has(m, "could not find any node") && Has(m, "TestTag = 'missing'"));
    m = Failure([&] { t.OnNodeWithTag("two").AssertExists(); });
    CHECK(Has(m, "found '2' nodes") && Has(m, "Tag: 'two'"));
    m = Failure([&] { t.OnNodeWithTag("one").AssertHasNoClickAction(); });
    CHECK(Has(m, "Failed to assert the following") && Has(m, "Actions = [OnClick"));
    m = Failure([&] { t.OnNodeWithTag("one").AssertDoesNotExist(); });
    CHECK(Has(m, "Did not expect any node"));
    m = Failure([&] { t.OnNodeWithTag("one").AssertWidthIsEqualTo(41); });
    CHECK(Has(m, "Actual width is 40.dp"));
    CHECK(Failure([&] { t.OnNodeWithTag("one").AssertWidthIsEqualTo(40).AssertPositionInRootIsEqualTo(0, 0); }).empty());
    t.OnNodeWithTag("missing").AssertDoesNotExist();
    t.OnAllNodesWithTag("two").AssertCountEquals(2).AssertAll(HasNoClickAction());
    t.OnAllNodesWithTag("two").OnLast().AssertTopPositionInRootIsEqualTo(40);
    m = Failure([&] { t.OnAllNodesWithTag("two").AssertCountEquals(3); });
    CHECK(Has(m, "Expected '3' nodes but found '2'"));
    m = Failure([&] { t.WaitUntil([] { return false; }, 100, "never"); });
    CHECK(Has(m, "(never)"));
    CHECK(Has(t.PrintTree(), "Tag: 'one'"));
}

TEST(UiTestEntersText) {
    ComposeUiTest t;
    TextFieldState name("");
    int submitted = 0;
    t.SetContent([&] {
        MaterialTheme([&] {
            TextFieldOptions o;
            o.keyboardOptions.imeAction = ui::ImeAction::Done;
            o.onKeyboardAction = [&](kiln::Function<void()>) { ++submitted; };
            TextField(name, TestTag({}, "name"), o);
        });
    });
    t.OnNodeWithTag("name").Assert(IsEditable()).PerformTextInput("Ada");
    CHECK_EQ(name.TextUtf8(), std::string("Ada"));
    t.OnNodeWithTag("name").AssertIsFocused().PerformTextInput(" L.");
    CHECK_EQ(name.TextUtf8(), std::string("Ada L."));
    t.OnNodeWithTag("name").PerformTextReplacement("Grace");
    CHECK_EQ(name.TextUtf8(), std::string("Grace"));
    t.OnNodeWithTag("name").PerformTextInputSelection(0, 2).PerformTextInput("T");
    CHECK_EQ(name.TextUtf8(), std::string("Tace"));
    t.OnNodeWithTag("name").PerformImeAction();
    CHECK_EQ(submitted, 1);
    t.OnNodeWithTag("name").PerformTextClearance();
    CHECK(name.TextUtf8().empty());
}

TEST(UiTestTogglesAndScrolls) {
    ComposeUiTest t({ .windowSize = { 400, 300 } });
    rt::State<bool> checked{ false };
    ScrollState scroll;
    t.SetContent([&] {
        MaterialTheme([&] {
            Column(VerticalScroll(FillMax({}, Axis::Both), scroll), [&] {
                Checkbox(checked.Get(), [&](bool v) { checked.Set(v); }, TestTag({}, "check"));
                for (int i = 0; i < 20; ++i) Text("Row " + std::to_string(i), SizeMod({}, 100_dp, 40_dp));
            });
        });
    });
    t.OnNodeWithTag("check").AssertIsToggleable().AssertIsOff().PerformClick().AssertIsOn();
    CHECK(checked.Peek());
    t.OnNodeWithText("Row 15").AssertIsNotDisplayed().PerformScrollTo().AssertIsDisplayed();
    CHECK(scroll.Value() > 0);
    // Whole, at the viewport's bottom edge.
    const ui::Rect b = t.OnNodeWithText("Row 15").GetBoundsInRoot();
    CHECK(std::abs(b.bottom - 300) < 1);
    t.OnNodeWithText("Row 0").PerformScrollTo();
    CHECK_EQ(scroll.Value(), 48);   // the checkbox's 48 dp stay above it
    t.OnRoot().OnChild().PerformTouchInput([](TouchInjectionScope& s) { s.SwipeUp(); });
    CHECK(scroll.Value() > 48);
}

TEST(UiTestScrollsALazyListToAnIndex) {
    ComposeUiTest t({ .windowSize = { 300, 300 } });
    LazyListState state;
    t.SetContent([&] {
        LazyColumn(TestTag(FillMax({}, Axis::Both), "list"), state, [](LazyListScope& s) {
            s.Items(100, [](int i) { Box(TestTag(SizeMod({}, 100_dp, 30_dp), "item" + std::to_string(i))); });
        });
    });
    t.OnNodeWithTag("item50").AssertDoesNotExist();
    t.OnNodeWithTag("list").Assert(HasScrollToIndexAction()).PerformScrollToIndex(50);
    t.OnNodeWithTag("item50").AssertIsDisplayed().AssertTopPositionInRootIsEqualTo(0);
    t.OnNodeWithTag("list").OnChildren().AssertCountEquals(10).OnFirst().Assert(HasTestTag("item50"));
}

TEST(UiTestDrivesTheClock) {
    ComposeUiTest t;
    rt::State<bool> big{ false };
    float seen = 0;
    t.SetContent([&] {
        seen = AnimateFloatAsState(big.Get() ? 100.f : 0.f, anim::Tween(320, 0, anim::Linear()));
    });
    // Auto-advancing: waiting for idle runs the animation to its end.
    big.Set(true);
    t.WaitForIdle();
    CHECK_EQ(seen, 100.f);
    CHECK(t.MainClock().CurrentTime() >= 320);
    // Paused: the test steps it.
    t.MainClock().autoAdvance = false;
    big.Set(false);
    t.WaitForIdle();
    t.MainClock().AdvanceTimeByFrame();
    t.MainClock().AdvanceTimeBy(160);
    CHECK(seen > 30 && seen < 70);
    t.MainClock().AdvanceTimeUntil([&] { return seen == 0; });
    CHECK_EQ(seen, 0.f);
    t.MainClock().autoAdvance = true;
}

TEST(UiTestLongAndDoubleClicks) {
    ComposeUiTest t;
    int clicks = 0, longs = 0, doubles = 0;
    t.SetContent([&] {
        ClickableOptions o;
        o.onLongClick = [&] { ++longs; };
        o.onDoubleClick = [&] { ++doubles; };
        Box(TestTag(Clickable(SizeMod({}, 100_dp, 100_dp), [&] { ++clicks; }, o), "target"));
    });
    t.OnNodeWithTag("target").PerformTouchInput([](TouchInjectionScope& s) { s.LongClick(); });
    CHECK_EQ(longs, 1);
    CHECK_EQ(clicks, 0);
    t.OnNodeWithTag("target").PerformTouchInput([](TouchInjectionScope& s) { s.DoubleClick(); });
    CHECK_EQ(doubles, 1);
    t.OnNodeWithTag("target").PerformClick();
    t.MainClock().AdvanceTimeBy(400);
    CHECK_EQ(clicks, 1);
}

TEST(UiTestKeyInputKeepsChordsAndGeneratesRepeatsOnTheTestClock) {
    ComposeUiTest t;
    std::vector<ui::KeyEvent> events;
    t.SetContent([&] {
        Box(TestTag(Focusable(OnKeyEvent(SizeMod({}, 100_dp, 100_dp), [&](const ui::KeyEvent& e) {
            events.push_back(e);
            return true;
        })), "keyboard"));
    });
    t.OnNodeWithTag("keyboard").RequestFocus();
    constexpr int Shift = 59, A = 29, CapsLock = 115;
    t.OnRoot().PerformKeyInput([](KeyInjectionScope& k) { k.KeyDown(Shift); });
    t.OnRoot().PerformKeyInput([](KeyInjectionScope& k) {
        CHECK(k.IsShiftDown());
        k.PressKey(A, 575);
        k.KeyUp(Shift);
    });
    CHECK_EQ(events.size(), 6u);
    if (events.size() == 6) {
        CHECK_EQ(events[1].unicode, std::uint32_t('A'));
        CHECK(events[1].Shift());
        CHECK_EQ(events[2].repeatCount, 1);
        CHECK_EQ(events[2].uptimeMillis - events[1].uptimeMillis, 500);
        CHECK_EQ(events[3].repeatCount, 2);
        CHECK_EQ(events[3].uptimeMillis - events[2].uptimeMillis, 50);
        CHECK_EQ(events[4].uptimeMillis - events[1].uptimeMillis, 575);
        CHECK(!events[5].Shift());
    }
    t.OnRoot().PerformKeyInput([](KeyInjectionScope& k) {
        k.WithKeyToggled(CapsLock, [](KeyInjectionScope& locked) { CHECK(locked.IsCapsLockOn()); });
        CHECK(!k.IsCapsLockOn());
        k.WithKeyDown(Shift, [](KeyInjectionScope& shifted) { CHECK(shifted.IsShiftDown()); });
        CHECK(!k.IsShiftDown());
    });
}

TEST(UiTestKeyInputFailsWhenNothingIsFocused) {
    ComposeUiTest t;
    t.SetContent([] { Box(TestTag(Focusable(SizeMod({}, 100_dp, 100_dp)), "target")); });
    std::string message;
    try { t.OnNodeWithTag("target").PerformKeyInput([](KeyInjectionScope& k) { k.KeyDown(29); }); }
    catch (const AssertionError& e) { message = e.what(); }
    CHECK(message.find("Cannot send key down event for 29, because nothing is focused") != std::string::npos);
    // Modifiers and the keys that move focus into the content are sent.
    t.OnNodeWithTag("target").PerformKeyInput([](KeyInjectionScope& k) {
        k.PressKey(59);
        k.PressKey(ui::keys::Tab);
    });
    t.OnNodeWithTag("target").AssertIsFocused();
    t.OnNodeWithTag("target").PerformKeyInput([](KeyInjectionScope& k) { k.PressKey(29); });
}

TEST(UiTestMouseInputKeepsCursorAndButtonsAndCancelsTouch) {
    ComposeUiTest t({ .windowSize = { 300, 300 } });
    std::vector<ui::PointerEvent> events;
    t.SetContent([&] {
        Column({}, [&] {
            Box(SizeMod({}, 100_dp, 40_dp));
            auto m = PointerInput(SizeMod({}, 100_dp, 100_dp), {}, [&](PointerInputScope& s) -> rt::Task<> {
                for (;;) {
                    if (auto e = co_await s.AwaitPointerEvent()) events.push_back(std::move(*e));
                }
            });
            Box(TestTag(m, "cursor-target"));
        });
    });
    auto target = t.OnNodeWithTag("cursor-target");
    target.PerformTouchInput([](TouchInjectionScope& s) { s.Down(s.Center()); });
    target.PerformMouseInput([](MouseInjectionScope& m) {
        m.MoveTo(m.Center());
        m.Press(MouseButton::Secondary);
    });
    target.PerformTouchInput([](TouchInjectionScope& s) { CHECK(!s.CurrentPosition()); });
    target.PerformMouseInput([](MouseInjectionScope& m) {
        CHECK(m.CurrentPosition() == m.Center());
        m.MoveBy({10, 0}, 12);
        m.Scroll(2);
        m.Release(MouseButton::Secondary);
        m.Exit();
    });
    using E = ui::PointerEventType;
    auto saw = [&](E type, bool right) {
        for (const auto& e : events) {
            if (e.type != type || e.buttons.IsSecondaryPressed() != right) continue;
            for (const auto& c : e.changes) if (c.type == ui::PointerType::Mouse) return true;
        }
        return false;
    };
    CHECK(saw(E::Enter, false));
    CHECK(saw(E::Press, true));
    CHECK(saw(E::Scroll, true));
    CHECK(saw(E::Release, false));
    CHECK(saw(E::Exit, false));
    for (const auto& e : events) if (e.type == E::Scroll) {
        CHECK_EQ(e.changes.front().position.x, 60.f);
        CHECK_EQ(e.changes.front().position.y, 50.f);
        CHECK_EQ(e.changes.front().scrollDelta.y, 2.f);
    }
}

TEST(UiTestTouchKeepsPointerInRootCoordinatesBetweenBlocks) {
    ComposeUiTest t({ .windowSize = { 300, 300 } });
    t.SetContent([] {
        Column({}, [] {
            Box(SizeMod({}, 100_dp, 40_dp));
            Box(TestTag(SizeMod({}, 100_dp, 100_dp), "target"));
        });
    });
    t.OnNodeWithTag("target").PerformTouchInput([](TouchInjectionScope& s) { s.Down({10, 20}); });
    t.OnRoot().PerformTouchInput([](TouchInjectionScope& s) {
        CHECK((s.CurrentPosition() == ui::Offset{10, 60}));
        s.UpdatePointerBy({7, 1});
        s.Move(17);
    });
    t.OnNodeWithTag("target").PerformTouchInput([](TouchInjectionScope& s) {
        CHECK((s.CurrentPosition() == ui::Offset{17, 21}));
        s.Up();
        CHECK(!s.CurrentPosition());
    });
}

TEST(UiTestMultiModalSharesEventTimeAcrossKeyAndRotary) {
    std::vector<std::pair<char, std::int64_t>> order;
    std::vector<ui::RotaryScrollEvent> rotary;
    ComposeUiTest t;
    t.SetContent([&] {
        auto m = OnKeyEvent(SizeMod({}, 100_dp, 100_dp), [&](const ui::KeyEvent& e) {
            order.emplace_back('k', e.uptimeMillis);
            return true;
        });
        m = OnRotaryScrollEvent(m, [&](const ui::RotaryScrollEvent& e) {
            rotary.push_back(e);
            order.emplace_back('r', e.uptimeMillis);
            return true;
        });
        Box(TestTag(Focusable(m), "focus"));
    });
    t.OnNodeWithTag("focus").RequestFocus();
    t.OnRoot().PerformMultiModalInput([](MultiModalInjectionScope& s) {
        s.Key([](KeyInjectionScope& k) { k.KeyDown(ui::keys::Space); });
        s.AdvanceEventTime(11);
        s.Rotary([](RotaryInjectionScope& r) { r.RotateToScrollVertically(12); });
        s.AdvanceEventTime(7);
        s.Key([](KeyInjectionScope& k) { k.KeyUp(ui::keys::Space); });
    });
    CHECK_EQ(order.size(), 3u);
    if (order.size() == 3) {
        CHECK_EQ(order[0].first, 'k');
        CHECK_EQ(order[1].first, 'r');
        CHECK_EQ(order[2].first, 'k');
        CHECK_EQ(order[1].second - order[0].second, 11);
        CHECK_EQ(order[2].second - order[0].second, 18);
    }
    CHECK_EQ(rotary.size(), 1u);
    if (!rotary.empty()) CHECK_EQ(rotary[0].verticalScrollPixels, 12.f);
}

TEST(UiTestTouchHistoryAndMultiPointerSwipes) {
    std::vector<ui::PointerEvent> events;
    ComposeUiTest t({ .windowSize = { 300, 300 } });
    t.SetContent([&] {
        Column({}, [&] {
            Box(SizeMod({}, 200_dp, 40_dp));
            auto m = PointerInput(SizeMod({}, 200_dp, 200_dp), {}, [&](PointerInputScope& s) -> rt::Task<> {
                for (;;) {
                    if (auto e = co_await s.AwaitPointerEvent()) events.push_back(std::move(*e));
                }
            });
            Box(TestTag(m, "pad"));
        });
    });
    auto pad = t.OnNodeWithTag("pad");
    pad.PerformTouchInput([](TouchInjectionScope& s) {
        s.Down(7, {10, 20});
        s.Down(2, {50, 60});
        s.UpdatePointerTo(2, {55, 60});
        s.UpdatePointerTo(7, {15, 20});
        s.MoveWithHistoryMultiPointer({-10, -4}, {{{52, 60}, {54, 60}}, {{12, 20}, {14, 20}}}, 13);
        s.Up(2);
        s.Up(7);
    });
    bool matched = false;
    for (const auto& e : events) for (const auto& c : e.changes) if (c.id == 2 && c.historical.size() == 2) {
        matched = true;
        CHECK((c.historical[0].position == ui::Offset{52, 60}));
        CHECK((c.historical[1].originalEventPosition == ui::Offset{54, 100}));
        CHECK_EQ(c.uptimeMillis - c.historical[0].uptimeMillis, 10);
    }
    CHECK(matched);
    events.clear();
    const auto start = t.MainClock().CurrentTime();
    pad.PerformTouchInput([](TouchInjectionScope& s) {
        s.MultiTouchSwipeWithVelocity({{{10, 20}, {110, 20}, 250}, {{50, 60}, {100, 60}, 200}}, 85, {23, 65});
    });
    bool atKeyTime = false, atEnd = false;
    for (const auto& e : events) {
        if (e.type != ui::PointerEventType::Move || e.changes.size() != 2) continue;
        const auto elapsed = e.changes.front().uptimeMillis - start;
        atKeyTime |= elapsed == 23;
        if (elapsed == 85) {
            atEnd = true;
            CHECK((e.changes[0].position == ui::Offset{110, 20}));
            CHECK((e.changes[1].position == ui::Offset{100, 60}));
        }
    }
    CHECK(atKeyTime);
    CHECK(atEnd);
}

TEST(UiTestTrackpadPanAndScaleStayOnTheSharedCursor) {
    std::vector<ui::PointerEvent> events;
    ComposeUiTest t({ .windowSize = { 120, 120 } });
    t.SetContent([&] {
        auto m = PointerInput(FillMax({}, Axis::Both), {}, [&](PointerInputScope& s) -> rt::Task<> {
            for (;;) {
                if (auto e = co_await s.AwaitPointerEvent()) events.push_back(std::move(*e));
            }
        });
        Box(TestTag(m, "pad"));
    });
    auto pad = t.OnNodeWithTag("pad");
    const ui::Offset position{14, 20};
    pad.PerformMultiModalInput([&](MultiModalInjectionScope& s) {
        s.Mouse([&](MouseInjectionScope& m) { m.MoveTo(position); });
        s.Trackpad([&](TrackpadInjectionScope& p) {
            CHECK(p.CurrentPosition() == position);
            p.PanStart();
        });
    });
    pad.PerformTrackpadInput([](TrackpadInjectionScope& p) {
        p.PanMoveBy({2, -15}, 21);
        p.PanEnd();
        p.Scale(1.25f);
    });
    using E = ui::PointerEventType;
    const std::vector<E> expected{E::PanStart, E::PanMove, E::PanEnd, E::ScaleStart, E::ScaleChange, E::ScaleEnd};
    std::vector<E> seen;
    std::int64_t panStart = 0;
    for (const auto& e : events) {
        if (std::find(expected.begin(), expected.end(), e.type) == expected.end()) continue;
        seen.push_back(e.type);
        CHECK_EQ(e.changes.size(), 1u);
        if (e.changes.empty()) continue;
        const auto& c = e.changes.front();
        CHECK(c.position == position);
        CHECK(!c.pressed);
        if (e.type == E::PanStart) panStart = c.uptimeMillis;
        if (e.type == E::PanMove) {
            CHECK((c.panOffset == ui::Offset{2, -15}));
            CHECK_EQ(c.uptimeMillis - panStart, 21);
        }
        if (e.type == E::ScaleChange) CHECK_EQ(c.scaleFactor, 1.25f);
    }
    CHECK(seen == expected);
}

namespace {
    struct PadRecorder {
        std::vector<ui::IndirectPointerEvent> events;
        int cancels = 0;
    };
    class RecordPadNode final : public ui::ModifierNode, public ui::IndirectPointerInputModifier {
    public:
        PadRecorder* params;
        explicit RecordPadNode(PadRecorder* p) : params(p) {}
        void OnParamsChanged() {}
        ui::IndirectPointerInputModifier* AsIndirectPointerInput() override { return this; }
        void OnIndirectPointerEvent(ui::IndirectPointerEvent& event, ui::PointerEventPass pass) override {
            if (pass == ui::PointerEventPass::Main) params->events.push_back(event);
        }
        void OnCancelIndirectPointerInput() override { ++params->cancels; }
    };
}

TEST(UiTestIndirectInputUsesPadCoordinatesAndTheFocusedPath) {
    PadRecorder focused, sibling;
    ComposeUiTest t({ .windowSize = { 100, 100 } });
    t.SetContent([&] {
        Column({}, [&] {
            Box(TestTag(Focusable(SizeMod({}, 100_dp, 30_dp).With<RecordPadNode>(&sibling)), "sibling"));
            Box(TestTag(Focusable(SizeMod({}, 100_dp, 30_dp).With<RecordPadNode>(&focused)), "focus"));
        });
    });
    using Axis = ui::IndirectPointerEventPrimaryDirectionalMotionAxis;
    constexpr ui::IntSize pad{400, 250};
    CHECK(Has(Failure([&] { t.SendIndirectPointerInput(Axis::X, pad, [](auto& p) { p.Click(); }); }), "No focused nodes"));
    t.OnNodeWithTag("focus").RequestFocus();
    CHECK_THROWS(t.SendIndirectPointerInput(Axis::X, pad, [](auto& p) { p.Down({401, 100}); }));
    CHECK(focused.events.empty());
    t.SendIndirectPointerInput(Axis::X, pad, [pad](IndirectPointerInjectionScope& p) {
        CHECK_EQ(p.InputDeviceSize(), pad);
        p.Down({280, 210});
    });
    t.SendIndirectPointerInput(Axis::X, pad, [](IndirectPointerInjectionScope& p) {
        CHECK((p.CurrentPosition() == ui::Offset{280, 210}));
        p.UpdatePointerTo({300, 200});
        p.MoveWithHistory({-7}, {{290, 205}}, 18);
        p.Up();
    });
    CHECK(sibling.events.empty());
    CHECK_EQ(focused.events.size(), 3u);
    if (focused.events.size() == 3) {
        CHECK_EQ(focused.events[1].primaryDirectionalMotionAxis, Axis::X);
        const auto& c = focused.events[1].changes.front();
        CHECK((c.position == ui::Offset{300, 200}));
        CHECK((c.previousPosition == ui::Offset{280, 210}));
        CHECK_EQ(c.uptimeMillis - c.previousUptimeMillis, 18);
        CHECK_EQ(c.historical.size(), 1u);
        if (!c.historical.empty()) CHECK_EQ(c.uptimeMillis - c.historical.front().uptimeMillis, 7);
        CHECK(focused.events[2].changes.front().ChangedToUpIgnoreConsumed());
    }
    t.OnRoot().PerformMultiModalInput([pad](MultiModalInjectionScope& s) {
        s.IndirectPointer(Axis::Y, pad, [](auto& p) { p.Down(p.Center()); });
        s.Touch([](auto& p) { p.Click(); });
        s.IndirectPointer(Axis::Y, pad, [](auto& p) { CHECK(!p.CurrentPosition()); });
    });
    CHECK_EQ(focused.cancels, 1);
    focused.events.clear();
    t.SendIndirectPointerInput(Axis::X, pad, [](IndirectPointerInjectionScope& p) {
        p.Pinch({100, 100}, {50, 100}, {150, 100}, {200, 100}, 48);
    });
    auto lastMove = std::find_if(focused.events.rbegin(), focused.events.rend(), [](const auto& e) {
        return e.type == ui::IndirectPointerEventType::Move;
    });
    CHECK(lastMove != focused.events.rend() && lastMove->changes.size() == 2);
    if (lastMove != focused.events.rend() && lastMove->changes.size() == 2) {
        CHECK_EQ(lastMove->changes[0].position.x, 50.f);
        CHECK_EQ(lastMove->changes[1].position.x, 200.f);
    }
}

TEST(UiTestScrollsToKeysAndFindsOffscreenLazyDescendants) {
    LazyListState state;
    ComposeUiTest t({ .windowSize = { 200, 100 } });
    t.SetContent([&] {
        LazyColumn(TestTag(FillMax({}, Axis::Both), "list"), state, [](LazyListScope& s) {
            s.Items(32, [](int i) {
                Box(TestTag(ProgressSemantics(SizeMod({}, 100_dp, 25_dp), float(i), 0, 32), "entry" + std::to_string(i)));
            }, [](int i) { return rt::Key(1000 + i); });
        });
    });
    auto list = t.OnNodeWithTag("list");
    list.Assert(HasScrollToKeyAction()).Assert(HasScrollToNodeAction());
    CHECK_THROWS(list.PerformScrollToKey(rt::Key(-10)));
    list.PerformScrollToKey(rt::Key(1030));
    t.OnNodeWithTag("entry30").AssertIsDisplayed().AssertRangeInfoEquals({30, 0, 32});
    list.PerformScrollToNode(HasProgressBarRangeInfo({12, 0, 32}));
    list.OnDescendants().FilterToOne(HasTestTag("entry12")).AssertIsDisplayed();
    CHECK(!Failure([&] { list.PerformScrollToNode(HasTestTag("not in the list")); }).empty());
    t.OnNodeWithTag("entry31").AssertIsDisplayed();
}

TEST(UiTestAccessibilityLabelMatchingRequiresAUniqueAction) {
    int ran = 0;
    ComposeUiTest t;
    t.SetContent([&] {
        Box(TestTag(Semantics(SizeMod({}, 100_dp, 30_dp), [&](ui::SemanticsConfiguration& c) {
            c.customActions = {{"Archive item", [&] { ++ran; return true; }}, {"Delete item", [&] { --ran; return true; }}};
        }), "actions"));
    });
    auto node = t.OnNodeWithTag("actions");
    node.PerformCustomAccessibilityActionWithLabelMatching([](const std::string& label) { return label.starts_with("Archive"); }, "archive action");
    CHECK_EQ(ran, 1);
    const auto error = Failure([&] {
        node.PerformCustomAccessibilityActionWithLabelMatching([](const std::string& label) { return label.ends_with("item"); }, "item action");
    });
    CHECK(Has(error, "found 2"));
    CHECK_EQ(ran, 1);
}

TEST(UiTestRestoresSaveableButNotOrdinaryRememberedState) {
    ComposeUiTest t;
    StateRestorationTester restore(t);
    CHECK_THROWS(restore.EmulateSaveAndRestore());
    restore.SetContent([] {
        auto& saved = rt::RememberSaveableState(0);
        auto& temporary = RememberState(0);
        Column({}, [&] {
            Text(std::to_string(saved.Get()) + ":" + std::to_string(temporary.Get()), TestTag({}, "values"));
            Box(TestTag(Clickable(SizeMod({}, 80_dp, 30_dp), [&saved, &temporary] {
                saved.Set(saved.Peek() + 1);
                temporary.Set(temporary.Peek() + 1);
            }), "increment"));
        });
    });
    t.OnNodeWithTag("increment").PerformClick();
    t.OnNodeWithTag("values").AssertTextEquals({"1:1"});
    restore.EmulateSaveAndRestore();
    t.OnNodeWithTag("values").AssertTextEquals({"1:0"});
    t.OnNodeWithTag("increment").PerformClick();
    restore.EmulateSaveAndRestore();
    t.OnNodeWithTag("values").AssertTextEquals({"2:0"});
}

TEST(UiTestWaitsForResourcesAndSuppressesImplicitSynchronization) {
    struct Busy : IdlingResource {
        int polls = 0, remaining = 0;
        bool IsIdleNow() override { ++polls; if (!remaining) return true; --remaining; return false; }
        std::string GetDiagnosticMessageIfBusy() const override { return "worker fixture busy"; }
    } busy;
    rt::State<bool> show{false};
    ComposeUiTest t({ .idlingResourceTimeoutMillis = 1000 });
    t.SetContent([&] { if (show.Get()) Box(TestTag(SizeMod({}, 80_dp, 30_dp), "visible")); });
    t.RegisterIdlingResource(busy);
    t.RegisterIdlingResource(busy);
    busy.remaining = 2;
    t.WaitForIdle();
    CHECK_EQ(busy.polls, 3);

    t.RunWithoutImplicitWait([&] {
        t.OnNodeWithTag("visible").AssertDoesNotExist();
        show.Set(true);
        CHECK(t.HasPendingWork());
        t.RunWithoutImplicitWait([&] { t.OnNodeWithTag("visible").AssertDoesNotExist(); });
        CHECK_EQ(busy.polls, 3);
        t.WaitForIdle(); // explicitly drive UI work; the merged tree stays cached within the block
        t.OnNodeWithTag("visible").AssertDoesNotExist();
        t.OnNodeWithTag("visible", true).AssertExists();
    });
    CHECK(!t.HasPendingWork());
    t.WaitUntilExactlyOneExists(HasTestTag("visible"));
    bool awaited = false;
    auto check = [&]() -> rt::Task<> { co_await t.AwaitIdle(); awaited = true; };
    auto job = rt::Launch(rt::Dispatcher::Main(), check());
    t.WaitForIdle();
    CHECK(awaited && job.Done());
    t.UnregisterIdlingResource(busy);
    show.Set(false);
    t.WaitUntilDoesNotExist(HasTestTag("visible"));
}

TEST(UiTestTimeoutsReportBusyResourcesAndDoNotAdvanceAPausedClock) {
    struct Busy : IdlingResource {
        bool IsIdleNow() override { return false; }
        std::string GetDiagnosticMessageIfBusy() const override { return "mock network call"; }
    } busy;
    ComposeUiTest t({ .idlingResourceTimeoutMillis = 0 });
    t.RegisterIdlingResource(busy);
    CHECK(Has(Failure([&] { t.WaitForIdle(); }), "mock network call"));
    t.UnregisterIdlingResource(busy);
    t.MainClock().autoAdvance = false;
    const auto before = t.MainClock().CurrentTime();
    try {
        t.WaitUntilAtLeastOneExists(HasTestTag("missing"), 5);
        CHECK(false);
    } catch (const ComposeTimeoutException& e) {
        CHECK(Has(e.what(), "missing"));
    }
    CHECK_EQ(t.MainClock().CurrentTime(), before);
}

TEST(UiTestConfigurationOverridesAreScopedAndFitTheRequestedDpSize) {
    ComposeUiTest t({ .windowSize = { 200, 120 } });
    t.SetContent([] {
        using Override = DeviceConfigurationOverride;
        Box(FillMax({}, Axis::Both), ui::Alignment::TopStart(), false, [] {
            Box(TestTag(SizeMod({}, 20_dp, 20_dp), "normal"));
            Override::DarkMode(true).Then(Override::RoundScreen(true)).Then(Override::FontScale(1.3f))
                .Then(Override::LayoutDirection(ui::LayoutDirection::Rtl)).Then(Override::WindowSize({400_dp, 200_dp}))
                .Override([] {
                    auto& c = *rt::Composition::Current();
                    const auto config = c.Read(ui::LocalConfiguration);
                    const auto density = c.Read(ui::LocalDensity);
                    const auto* window = c.Read(ui::LocalWindowInfo);
                    CHECK(config.IsNightModeActive() && config.IsScreenRound());
                    CHECK_EQ(config.screenWidthDp, 400);
                    CHECK_EQ(config.screenHeightDp, 200);
                    CHECK_EQ(config.orientation, ui::Configuration::kOrientationLandscape);
                    CHECK_EQ(config.densityDpi, 80);
                    CHECK_EQ(density.density, .5f);
                    CHECK_EQ(density.fontScale, 1.3f);
                    CHECK_EQ(c.Read(ui::LocalLayoutDirection), ui::LayoutDirection::Rtl);
                    CHECK(window && (window->ContainerSize() == ui::IntSize{200, 100}));
                    Box(TestTag(FillMax({}, Axis::Both), "forced"));
                });
            CHECK(!ui::IsSystemInDarkTheme());
        });
    });
    t.OnNodeWithTag("normal").AssertWidthIsEqualTo(20);
    const auto node = t.OnNodeWithTag("forced").FetchSemanticsNode();
    CHECK_EQ(node.unclippedBoundsInRoot.Width(), 200.f);
    CHECK_EQ(node.unclippedBoundsInRoot.Height(), 100.f);
    t.OnNodeWithTag("forced").AssertWidthIsEqualTo(400).AssertHeightIsEqualTo(200).PerformTouchInput([](TouchInjectionScope& s) {
        CHECK_EQ(s.Density(), 0.5f);
        CHECK_EQ(s.FontScale(), 1.3f);
        CHECK_EQ(s.Width(), 200.f);
    });
}

TEST(UiTestDeviceOverridesSupplyLocalesInputConfigurationAndInsets) {
    ComposeUiTest t;
    t.SetContent([] {
        using Override = DeviceConfigurationOverride;
        using Config = ui::Configuration;
        Override::InsetTypes insets{};
        insets[std::size_t(ui::InsetsType::StatusBars)] = {{0, 17, 0, 0}, {0, 19, 0, 0}, true};
        insets[std::size_t(ui::InsetsType::Ime)] = {{0, 0, 0, 99}, {}, false};
        auto& c = *rt::Composition::Current();
        const auto initialLocales = ui::CurrentLocaleList();
        const auto* initialInsets = c.Read(ui::LocalWindowInsets);
        Override::DarkMode(true).Then(Override::UiMode(4)).Then(Override::FontWeightAdjustment(150))
            .Then(Override::Locales(text::LocaleList("ar-EG,en-US")))
            .Then(Override::Keyboard(Config::kKeyboardQwerty, true)).Then(Override::Navigation(Config::kNavigationDpad, true))
            .Then(Override::Touchscreen(false)).Then(Override::WindowInsets(insets, {{1, 2, 3, 4}})).Override([&c] {
                const auto& config = c.Read(ui::LocalConfiguration);
                CHECK_EQ(config.uiMode, 4 | Config::kUiModeNightYes);
                CHECK_EQ(config.fontWeightAdjustment, 150);
                CHECK_EQ(c.Read(ui::LocalDensity).fontWeightAdjustment, 150);
                CHECK_EQ(config.keyboard, Config::kKeyboardQwerty);
                CHECK_EQ(config.hardKeyboardHidden, Config::kHardKeyboardHiddenYes);
                CHECK_EQ(config.navigation, Config::kNavigationDpad);
                CHECK_EQ(config.navigationHidden, 2);
                CHECK_EQ(config.touchscreen, Config::kTouchscreenNoTouch);
                CHECK_EQ(ui::CurrentLocaleList(), (std::vector<std::string>{"ar-EG", "en-US"}));
                CHECK_EQ(c.Read(ui::LocalLayoutDirection), ui::LayoutDirection::Rtl);
                const auto* holder = c.Read(ui::LocalWindowInsets);
                CHECK(holder && holder->HasInsets());
                if (!holder) return;
                CHECK_EQ(holder->Get(ui::InsetsType::StatusBars).top, 17);
                CHECK_EQ(holder->GetIgnoringVisibility(ui::InsetsType::StatusBars).top, 19);
                CHECK(holder->IsVisible(ui::InsetsType::StatusBars));
                CHECK_EQ(holder->Get(ui::InsetsType::Ime).bottom, 0);
                CHECK_EQ(holder->CutoutRects(), (std::vector<ui::InsetsRect>{{1, 2, 3, 4}}));
            });
        CHECK_EQ(ui::CurrentLocaleList(), initialLocales);
        CHECK_EQ(c.Read(ui::LocalWindowInsets), initialInsets);
    });
}

TEST(UiTestBoundsDistinguishTouchTargetsAndFindLinksAndBaselines) {
    int clicks = 0;
    ComposeUiTest t({ .windowSize = { 300, 240 }, .boundsAssertionTolerance = ui::Dp(1.5f) });
    t.SetContent([&] {
        Column({}, [&] {
            Box(TestTag(Clickable(SizeMod({}, 20_dp, 10_dp), [] {}), "target"));
            text::AnnotatedStringBuilder b;
            b.Append("read ");
            b.WithLink(text::LinkAnnotation::Clickable("help", {}, [&](const text::LinkAnnotation&) { ++clicks; }), [&] { b.Append("help"); });
            BasicText(b.ToAnnotatedString(), TestTag({}, "link"));
        });
    });
    t.OnNodeWithTag("target").AssertWidthIsEqualTo(21).AssertTouchWidthIsEqualTo(48).AssertTouchHeightIsEqualTo(48);
    CHECK_THROWS(t.OnNodeWithTag("target").AssertWidthIsEqualTo(21, 0.25f));
    CHECK(!t.OnNodeWithTag("target").GetAlignmentLinePosition(ui::FirstBaseline).Specified());
    auto link = t.OnNodeWithTag("link");
    CHECK(link.GetAlignmentLinePosition(ui::FirstBaseline).value > 0);
    const auto box = link.GetFirstLinkBounds();
    CHECK(box && box->left > 0 && box->Width() > 0 && box->Height() > 0);
    link.PerformFirstLinkClick([](const auto& range) { return range.item.tag == "help"; });
    CHECK_EQ(clicks, 1);
    CHECK(!link.GetFirstLinkBounds([](const auto&) { return false; }));
    CHECK_THROWS(link.PerformFirstLinkClick([](const auto&) { return false; }));
}

TEST(UiTestFailurePolicyReportsTheOriginalFailureAndWritesTheSemanticsTree) {
    const auto dir = MakeTempDir("kiln-ui-failure-");
    CHECK(!dir.empty());
    if (dir.empty()) return;
    ComposeUiTestOptions options;
    options.failurePolicy.uiHierarchyCaptureMode = TestFailurePolicy::CaptureMode::Enabled;
    options.failurePolicy.artifactDirectory = dir;
    options.failurePolicy.failureHandlers.push_back([](const FailureContext&) { throw std::runtime_error("handler failure"); });
    std::filesystem::path artifact;
    options.failurePolicy.failureHandlers.push_back([&](const FailureContext& failure) {
        CHECK_EQ(failure.artifacts.size(), 1u);
        if (!failure.artifacts.empty()) artifact = failure.artifacts.front().fileName;
        try { std::rethrow_exception(failure.error); }
        catch (const AssertionError& e) { CHECK(Has(e.what(), "original failure")); }
    });
    const auto message = Failure([&] {
        RunComposeUiTest([](ComposeUiTest& test) {
            test.SetContent([] { Box(TestTag(SizeMod({}, 10_dp, 10_dp), "failure-tag")); });
            throw AssertionError("original failure");
        }, options);
    });
    CHECK(Has(message, "original failure"));
    {
        std::ifstream file(artifact);
        const std::string contents{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        CHECK(Has(contents, "failure-tag"));
    }
    if (!artifact.empty() && artifact.parent_path() == dir) std::filesystem::remove(artifact);
    std::filesystem::remove(dir);
}

// A held ripple stands still after its sparkle has run: nothing keeps drawing, and the test goes idle.
TEST(UiTestIsIdleWithAFingerHeldOnAButton) {
    ComposeUiTest t;
    int clicks = 0;
    t.SetContent([&] { MaterialTheme([&] { Button([&] { ++clicks; }, TestTag({}, "button"), {}, [] { Text("Hold"); }); }); });
    t.OnNodeWithTag("button").PerformTouchInput([](TouchInjectionScope& s) { s.Down(s.Center()); });
    t.WaitForIdle();
    t.OnNodeWithTag("button").PerformTouchInput([](TouchInjectionScope& s) { s.Up(); });
    t.WaitForIdle();
    CHECK_EQ(clicks, 1);
}

TEST(UiTestACancelledTouchDoesNotMoveARangeSlider) {
    ComposeUiTest t;
    RangeSliderState state(0.25f, 0.75f);
    int finished = 0;
    t.SetContent([&] { MaterialTheme([&] {
        RangeSlider(state, [&](SliderRange v) { state.SetStartValue(v.start); state.SetEndValue(v.endInclusive); }, TestTag(Width({}, ui::Dp(240)), "slider"),
                    { .onValueChangeFinished = [&] { ++finished; } });
    }); });
    t.OnNodeWithTag("slider").PerformTouchInput([](TouchInjectionScope& s) { s.Down(s.Center()); s.Cancel(); });
    t.WaitForIdle();
    CHECK_EQ(state.StartValue(), 0.25f);
    CHECK_EQ(state.EndValue(), 0.75f);
    CHECK_EQ(finished, 0);
    t.OnNodeWithTag("slider").PerformTouchInput([](TouchInjectionScope& s) { s.Click(s.Center()); });
    t.WaitForIdle();
    CHECK_EQ(finished, 1);
}
