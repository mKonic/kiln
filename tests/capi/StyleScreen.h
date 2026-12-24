// One screen, written in kiln++ (KilnppStyle.cpp) and in Rust (rust/src/style.rs), that must do the
// same in both: a style with values for each state, animated ones, a style for the element inside, and
// the measuring, drawing and reading of what it says.
#pragma once

#include "DrawingScreen.h"
#include "kiln/text/Paragraph.h"

inline void CheckStyleScreen(void (*content)()) {
    using std::string;
    kiln::test::ComposeUiTest rule;
    rule.SetContent([content] { content(); });
    rule.WaitForIdle();
    const auto bounds = [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().boundsInRoot; };
    const auto click = [&](const char* tag) { rule.OnNodeWithTag(tag).PerformClick(); };
    const auto near = [](float a, float b) { return std::abs(a - b) <= 1.5f; };
    const float px = bounds("ten").Width() / 10;
    drawing_screen::Probe probe;
    const auto color = [&](uint32_t argb) {
        probe = {};
        auto* previous = std::exchange(kiln::ui::detail::DrawInspection::current, &probe);
        rule.Owner().Draw({});
        kiln::ui::detail::DrawInspection::current = previous;
        return probe.Find(argb) != nullptr;
    };
    const auto left = [&](const char* tag) { return bounds(tag).left / px; };
    const auto width = [&](const char* tag) { return bounds(tag).Width() / px; };

    // As it is; the element inside takes the style kept for it, and the inherited colour.
    CHECK(near(left("chip"), 8));
    CHECK(near(width("chip"), 100));
    CHECK(color(0xFFFF0000) && !color(0xFF0000FF));
    CHECK(near(left("label"), 8 + 5));
    CHECK(near(width("label"), 50));            // half of the chip: one side alone takes nothing, as in Compose
    CHECK(color(0xFF00FF00));

    // What it says, by the kind of property.
    click("read");
    rule.WaitForIdle();
    CHECK_EQ(string(rule.OnNodeWithTag("said").FetchSemanticsNode().config.text.front()),
             string("inset 8, 2 shadows of 3 and 6, flag true, unset -1 false, chip/inset"));

    const auto words = rule.OnNodeWithTag("said").FetchSemanticsNode().config.getTextLayoutResult;
    CHECK(words && words() && words()->LayoutInput().style.span.fontSize.value == 18);

    // Selected: its own values win over the ones around them, and move there in a tenth of a second.
    rule.MainClock().autoAdvance = false;
    click("select");
    rule.MainClock().AdvanceTimeBy(66);
    const float halfway = left("chip");
    CHECK(halfway > 20 && halfway < 100);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(near(left("chip"), 108));
    CHECK(color(0xFF0000FF));
    click("select");
    rule.WaitForIdle();
    CHECK(near(left("chip"), 8));

    // Hovered, through the interaction source; a state of the app's own, over it; a number of its own.
    rule.OnNodeWithTag("chip").PerformMouseInput([](kiln::test::MouseInjectionScope& m) { m.MoveTo(kiln::ui::Offset{ 5, 5 }); });
    rule.WaitForIdle();
    CHECK(near(width("chip"), 120));
    click("loud");
    rule.WaitForIdle();
    CHECK(near(width("chip"), 140));
    click("level");
    rule.WaitForIdle();
    CHECK(near(bounds("chip").top / px, bounds("top").top / px + 30));
}
