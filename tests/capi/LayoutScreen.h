// One screen, written in kiln++ (KilnppLayout.cpp) and in Rust (rust/src/layout.rs), that must do the same
// in both: layouts of the app's own, with rules for their sizes, numbers from their children, lines, rulers
// and layers; content composed while measuring; a lazy layout; an element on its way to where it is going;
// where it is on the screen; pages smaller than their pager.
#pragma once

#include "StyleScreen.h"

inline void CheckLayoutScreen(void (*content)()) {
    using std::string;
    kiln::test::ComposeUiTest rule;
    rule.SetContent([content] { content(); });
    rule.WaitForIdle();
    const auto bounds = [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().boundsInRoot; };
    const auto there = [&](const char* tag) { return !rule.OnAllNodes(kiln::test::HasTestTag(tag)).FetchSemanticsNodes().empty(); };
    const auto said = [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().config.text.front(); };
    const auto click = [&](const char* tag) { rule.OnNodeWithTag(tag).PerformClick(); rule.WaitForIdle(); };
    const auto near = [](float a, float b) { return std::abs(a - b) <= 1.5f; };

    // The parent asked how wide it wants to be: 300 px, shared 1 : 2 as the children say.
    CHECK(near(bounds("rules").Width(), 300));
    CHECK(near(bounds("one").Width(), 100) && near(bounds("two").Width(), 200));
    CHECK(near(bounds("two").left - bounds("rules").left, 100));
    // Its line, 30 px down, sits on the neighbour's, which is 10 px down.
    CHECK(near(bounds("beside").top - bounds("rules").top, 20));
    // A layer moved it by 7 px without a place of its own.
    CHECK(near(bounds("layered").left - bounds("layers").left, 5 + 7));
    // Rulers of a layout further out, and the room between them; no such ruler: the fallback.
    CHECK(near(bounds("ruled").left - bounds("rulers").left, 70));
    CHECK(near(bounds("inside").left - bounds("rulers").left, 70) && near(bounds("inside").Width(), 80));
    CHECK_EQ(said("fallback"), string("-1"));

    // The line is as wide as the title turned out; both slots are there, and the prepared one was used.
    CHECK(near(bounds("underline").Width(), bounds("title").Width()));
    CHECK(near(bounds("underline").top, bounds("title").bottom));
    CHECK(there("prepared"));

    // 40 px items in 100 px: three, then those from 20 on; the one asked for ahead is composed but not placed.
    CHECK(there("item 0") && there("item 2") && !there("item 3") && !there("item 20"));
    click("further");
    CHECK(!there("item 0") && there("item 20") && there("item 22"));
    CHECK(near(bounds("item 21").top - bounds("item 20").top, 40));

    // It moves 200 px, there in a tenth of a second.
    CHECK(near(bounds("moving").left, 0));
    rule.MainClock().autoAdvance = false;
    rule.OnNodeWithTag("move").PerformClick();
    rule.MainClock().AdvanceTimeBy(66);
    const float halfway = bounds("moving").left;
    CHECK(halfway > 20 && halfway < 180);
    const float sliding = bounds("sliding").left;
    CHECK(sliding > 0 && sliding < 200);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(near(bounds("moving").left, 200) && near(bounds("sliding").left, 200));

    // Told where it is, and how much of it can be seen.
    rule.MainClock().AdvanceTimeBy(200);
    rule.WaitForIdle();
    CHECK_EQ(said("where"), string("50 x 20 at 200, seen 1"));

    // Three pages of a third each, in view together, the current one in the middle.
    CHECK(near(bounds("page 0").Width(), 100));
    CHECK(near(bounds("page 1").left - bounds("page 0").left, 100));
    CHECK(near(bounds("page 0").left - bounds("pager").left, 0) || near(bounds("page 0").left - bounds("pager").left, 100));

    // What is on the screen: the list's items by index and place, the grid's by row and column.
    CHECK_EQ(said("in the list"), string("0 at 0 0 of 100x20, 1 at 0 20 of 100x20, 2 at 0 40 of 100x20, of 30"));
    CHECK_EQ(said("in the grid"), string("4 cells, last in 1 1"));
    CHECK_EQ(said("in the pager"), string("100 wide, of 3"));
    click("in the list");
    CHECK_EQ(said("in the list"), string("5 at 0 -10 of 100x20, 6 at 0 10 of 100x20, 7 at 0 30 of 100x20, of 30"));
}
