// Screens written in kiln++ (KilnppAdaptive.cpp) and in Rust (rust/src/adaptive.rs), that must do the same in
// both: a navigation bar or rail, a list beside its details, and screens over a back stack.
#pragma once

#include "WidgetsScreen.h"

inline void CheckAdaptiveScreens(void (*content)(int part)) {
    using std::string;
    using namespace kiln;
    struct TestWindowInfo final : ui::WindowInfo {
        ui::IntSize size;
        bool IsWindowFocused() const override { return true; }
        ui::IntSize ContainerSize() const override { return size; }
    };
    static int dialogs;
    dialogs = 0;
    struct TestDialog final : ui::PlatformDialog {
        TestDialog() { ++dialogs; }
        ~TestDialog() override { --dialogs; }
        void Update(const ui::DialogWindowProperties&) override {}
    };
    const auto check = [&](int part, ui::IntSize size, kiln::Function<void(kiln::test::ComposeUiTest&)> block) {
        TestWindowInfo info;
        info.size = size;
        kiln::test::ComposeUiTest rule({ .windowSize = size });
        auto& owner = rule.Owner();
        ui::DialogHost host;
        host.create = [](ui::Owner&, const ui::DialogWindowProperties&, kiln::Function<void()>) { return std::make_unique<TestDialog>(); };
        owner.SetDialogHost(host);
        rule.SetContent([&] {
            auto& c = *rt::Composition::Current();
            c.Provide(ui::LocalOwner, &owner, [&] {
            c.Provide(ui::LocalWindowInfo, static_cast<const ui::WindowInfo*>(&info), [&] {
                foundation::Box(foundation::FillMax({}, foundation::Axis::Both), ui::Alignment::TopStart(), false, [&] { content(part); });
            });
            });
        });
        rule.WaitForIdle();
        block(rule);
    };
    const auto text = [](kiln::test::ComposeUiTest& r, const char* tag) { return r.OnNodeWithTag(tag).FetchSemanticsNode().config.text.front(); };
    const auto click = [](kiln::test::ComposeUiTest& r, const char* tag) { r.OnNodeWithTag(tag).PerformClick(); r.WaitForIdle(); };
    const auto bounds = [](kiln::test::ComposeUiTest& r, const char* tag) { return r.OnNodeWithTag(tag).FetchSemanticsNode().boundsInRoot; };
    const auto shows = [](kiln::test::ComposeUiTest& r, const char* tag) { return r.OnAllNodesWithTag(tag).FetchSemanticsNodes().size() == 1; };

    // The window, and a bar or a rail.
    check(0, { 1000, 800 }, [&](auto& r) {
        CHECK_EQ(text(r, "window"), string("wide, medium high, rail, 0 hinges"));
        CHECK_EQ(text(r, "folded"), string("on a table, 1 hinges, across at 390, half open, separating"));
        CHECK_EQ(text(r, "chosen"), string("home, shown"));
        CHECK(bounds(r, "chosen").left > 0);        // the rail is at the start
        click(r, "saved");
        CHECK_EQ(text(r, "chosen"), string("saved, shown"));
        click(r, "off");
        CHECK_EQ(text(r, "chosen"), string("saved, shown"));
        CHECK(shows(r, "action"));
        click(r, "hide");
        CHECK_EQ(text(r, "chosen"), string("saved, hidden"));
        CHECK_EQ(bounds(r, "chosen").left, 0.0f);
    });
    check(0, { 400, 800 }, [&](auto& r) {
        CHECK_EQ(text(r, "window"), string("narrow, medium high, bar, 0 hinges"));
        CHECK_EQ(bounds(r, "chosen").left, 0.0f);
        CHECK(bounds(r, "saved").top > 700);
    });

    // A list and its details: beside each other, or one of them.
    check(1, { 1000, 800 }, [&](auto& r) {
        CHECK_EQ(text(r, "now"), string("2 columns, at side, main expanded, side expanded, extra hidden, anchor -1"));
        CHECK_EQ(bounds(r, "list").left, 0.0f);
        CHECK_EQ(bounds(r, "list").Width(), 300.0f);
        CHECK_EQ(bounds(r, "note").left, 324.0f);
        CHECK_EQ(text(r, "note"), string("no note"));
        CHECK_EQ(r.OnAllNodesWithTag("line", true).FetchSemanticsNodes().size(), std::size_t(1));     // a part of the handle
        click(r, "open 7");
        CHECK_EQ(text(r, "note"), string("note 7"));
        CHECK_EQ(text(r, "now"), string("2 columns, at main, main expanded, side expanded, extra hidden, anchor -1"));
        click(r, "half");
        CHECK_EQ(text(r, "now"), string("2 columns, at main, main expanded, side expanded, extra hidden, anchor 1"));
        CHECK_NEAR(bounds(r, "note").left, 512.0f, 2.0f);
        click(r, "more");           // over the others, as there is no room
        CHECK_EQ(text(r, "now"), string("2 columns, at extra, main expanded, side expanded, extra levitated, anchor 1"));
        CHECK(shows(r, "extra"));
        click(r, "back");
        CHECK_EQ(text(r, "now"), string("2 columns, at main, main expanded, side expanded, extra hidden, anchor 1"));
        CHECK_EQ(text(r, "said"), string("went back"));
    });
    check(1, { 400, 800 }, [&](auto& r) {
        CHECK_EQ(text(r, "now"), string("1 columns, at side, main hidden, side expanded, extra hidden, anchor -1"));
        CHECK(!shows(r, "note"));
        click(r, "open 7");
        CHECK_EQ(text(r, "note"), string("note 7"));
        CHECK(!shows(r, "list"));
        // The back gesture.
        CHECK(ui::BackDispatcher::Main().Completed());
        r.WaitForIdle();
        CHECK(shows(r, "list"));
        CHECK(!shows(r, "note"));
        click(r, "back");
        CHECK_EQ(text(r, "said"), string("nowhere to go"));
    });

    // Screens over a back stack.
    check(2, { 400, 800 }, [&](auto& r) {
        CHECK_EQ(text(r, "stack"), string("home (1)"));
        CHECK_EQ(text(r, "home"), string("in a frame: home, nothing picked"));
        click(r, "to note");
        CHECK_EQ(text(r, "stack"), string("home note/7 (2)"));
        CHECK_EQ(text(r, "screen"), string("note 7"));
        CHECK(!shows(r, "home"));
        click(r, "pick");
        CHECK_EQ(text(r, "home"), string("in a frame: home, red picked"));
        CHECK_EQ(text(r, "gone"), string("note/7"));
        click(r, "ask");
        CHECK(shows(r, "home"));            // the dialog is over it
        CHECK_EQ(dialogs, 1);
        CHECK(ui::BackDispatcher::Main().Completed());
        r.WaitForIdle();
        CHECK_EQ(text(r, "stack"), string("home (1)"));
        CHECK_EQ(dialogs, 0);
        click(r, "several");
        CHECK_EQ(text(r, "stack"), string("home a b (3)"));
        CHECK_EQ(text(r, "together"), string("2 together: a and b"));
        CHECK(bounds(r, "screen a").top < bounds(r, "screen b").top);
        click(r, "replace");
        CHECK_EQ(text(r, "stack"), string("home a c (3)"));
        click(r, "to home");
        CHECK_EQ(text(r, "stack"), string("home (1), at its end"));
    });
    // Screens as panes.
    check(3, { 1000, 800 }, [&](auto& r) {
        CHECK_EQ(text(r, "placeholder"), string("pick one"));
        CHECK_EQ(bounds(r, "list").Width(), 280.0f);
        click(r, "list");
        CHECK_EQ(text(r, "note"), string("note 3"));
        CHECK(shows(r, "list"));
        CHECK(!shows(r, "placeholder"));
        CHECK_EQ(bounds(r, "note").left, 304.0f);
    });
    check(3, { 400, 800 }, [&](auto& r) {
        CHECK(!shows(r, "placeholder"));
        click(r, "list");
        CHECK_EQ(text(r, "note"), string("note 3"));
        CHECK(!shows(r, "list"));
    });

    check(4, { 400, 800 }, [&](auto& r) {
        CHECK_EQ(text(r, "link"), string("1 id 7, tabs a b"));
        CHECK_EQ(text(r, "exact"), string("0"));
        CHECK_EQ(text(r, "none"), string("-1, nothing"));
    });

    // What supports a screen beside it, and screens that move from one place to another.
    check(5, { 1000, 800 }, [&](auto& r) {
        CHECK_EQ(text(r, "video"), string("video"));
        click(r, "video");
        CHECK(shows(r, "video"));
        CHECK_EQ(text(r, "related"), string("related"));
        CHECK(bounds(r, "related").left > bounds(r, "video").left);
        CHECK_EQ(text(r, "sides"), string("1000 wide: main expanded, side reflowed"));
        CHECK(ui::BackDispatcher::Main().Completed());
        r.WaitForIdle();
        CHECK(!shows(r, "related"));
    });
}
