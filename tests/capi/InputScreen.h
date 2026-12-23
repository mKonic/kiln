// One screen, written in kiln++ (KilnppInput.cpp) and in Rust (rust/src/input.rs), that must do the same
// in both: scrolling that a parent takes part in, content dropped on it, interactions and an indication of
// the app's own, one thing at a time, a touch pad beside the screen, and what is said about an element.
#pragma once

#include "LayoutScreen.h"
#include "ScrollScreen.h"
#include "DetailScreen.h"
#include "kiln/foundation/CallbackGestures.h"

inline void CheckInputScreen(void (*content)()) {
    using std::string;
    using kiln::ui::DragAndDropEvent;
    kiln::test::ComposeUiTest rule;
    rule.SetContent([content] { content(); });
    rule.WaitForIdle();
    const auto node = [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode(); };
    const auto said = [&](const char* tag) { return node(tag).config.text.front(); };
    const auto click = [&](const char* tag) { rule.OnNodeWithTag(tag).PerformClick(); rule.WaitForIdle(); };

    // The parent takes the first 30 px of a scroll for itself; the list gets what is left.
    click("scroll");
    CHECK_EQ(said("scrolled"), string("parent 30, took -10"));

    // Of a picture and words dropped here, the inner receiver uses the picture, the outer one sees the words.
    const auto drop = node("receiver").boundsInRoot;
    DragAndDropEvent e;
    e.mimeTypes = { "image/png", "text/plain" };
    e.positionInRoot = { drop.left + 5, drop.top + 5 };
    e.action = DragAndDropEvent::Action::Started;
    CHECK(rule.Owner().DragAndDrop().OnDrag(e));
    e.action = DragAndDropEvent::Action::Entered;
    rule.Owner().DragAndDrop().OnDrag(e);
    e.action = DragAndDropEvent::Action::Location;
    rule.Owner().DragAndDrop().OnDrag(e);
    e.action = DragAndDropEvent::Action::Drop;
    e.clip = kiln::ui::ClipEntry{ { { std::nullopt, std::nullopt, string("content://picture") }, { string("words"), std::nullopt, std::nullopt } } };
    CHECK(rule.Owner().DragAndDrop().OnDrag(e));
    e.action = DragAndDropEvent::Action::Ended;
    rule.Owner().DragAndDrop().OnDrag(e);
    rule.WaitForIdle();
    CHECK_EQ(said("received"), string("start enter inner 2 content://picture outer 1 words end"));

    // Words that appear before the one clicked: each does its own.
    click("go"); click("go first"); click("go second"); click("go"); click("go");
    CHECK_EQ(said("went where"), string("go first second go go"));

    // Pressed by hand and let go; the indication saw it.
    CHECK_EQ(said("pressed"), string("up"));
    click("press");
    CHECK_EQ(said("pressed"), string("down"));
    CHECK_EQ(said("drawn"), string("pressed at 3"));
    click("press");
    CHECK_EQ(said("pressed"), string("up"));
    CHECK_EQ(said("heard"), string("start 3 end"));

    // The more important one interrupts; a less important one does not start.
    click("turns");
    CHECK_EQ(said("turn"), string("interrupted, refused, free"));

    // A drag on the pad goes to what has the focus.
    click("focus");
    constexpr kiln::ui::IntSize pad{ 400, 250 };
    rule.SendIndirectPointerInput(kiln::ui::IndirectPointerEventPrimaryDirectionalMotionAxis::Y, pad, [](auto& p) {
        p.Down({ 100, 40 });
        for (int i = 0; i < 6; ++i) p.MoveBy({ 0, 20 });
        p.Up();
    });
    rule.WaitForIdle();
    CHECK_EQ(said("padded"), string("start end, events 8"));

    using enum kiln::ui::FocusDirection;
    const auto go = [&](kiln::ui::FocusDirection to) { rule.Owner().MoveFocus(to, false); rule.WaitForIdle(); return said("focus at"); };
    click("to a");
    CHECK_EQ(said("focus at"), string("a"));
    CHECK_EQ(go(Down), string("a"));      // not from here
    CHECK_EQ(go(Right), string("c"));
    CHECK_EQ(go(Left), string("d"));      // where a line begins
    CHECK_EQ(go(Right), string("d"));     // may not leave that way
    CHECK_EQ(go(Left), string("a"));
    CHECK_EQ(go(Right), string("c"));
    CHECK_EQ(go(Left), string("c"));      // comes in once only

    click("drag");
    CHECK_EQ(said("dragged by"), string("5"));

    CHECK_EQ(said("notified"), string("nothing"));
    click("notify");
    CHECK_EQ(said("notified"), string("Deleted, Undo, long"));
    CHECK_EQ(said("day"), string("Mar 15, 2024"));
    CHECK_EQ(said("page"), string("page 1"));

    // 40 px further, of the 60 there are; then only 20 are left.
    click("by");
    CHECK_EQ(said("went"), string("40"));
    click("by");
    CHECK_EQ(said("went"), string("20"));

    const auto c = node("about").config;
    CHECK(c.progressBarRangeInfo && c.progressBarRangeInfo->current == 3 && c.progressBarRangeInfo->end == 9);
    CHECK(c.collectionInfo && *c.collectionInfo == std::pair(4, 2));
    CHECK(c.collectionItemInfo && c.collectionItemInfo->rowIndex == 1 && c.collectionItemInfo->columnIndex == 1);
    CHECK(c.verticalScrollAxisRange && c.verticalScrollAxisRange->value() == 12 && c.verticalScrollAxisRange->maxValue() == 50);
    CHECK(c.contentType && *c.contentType == std::vector<string>({ "username", "emailAddress" }));
    CHECK(c.password && c.isDialog && c.maxTextLength == 20 && c.textSelection == std::pair(1, 3));
    const auto* own = c.GetOrNull(kiln::foundation::NamedSemanticsKey("mood"));
    CHECK(own && *own == "calm");
    CHECK(c.setProgress && c.setProgress(5));
    CHECK(c.setText && c.setText("typed"));
    rule.WaitForIdle();
    CHECK_EQ(said("acted"), string("5 typed"));
}
