// One screen, written in kiln++ (KilnppParts.cpp) and in Rust (rust/src/screen.rs), that must do the
// same in both: styled text with an element in it, pictures, states of lists and pagers, drawing,
// layouts, insets, animated values.
#pragma once

#include "../Check.h"

#include "kiln/test/ComposeUiTest.h"

#include <string>

inline void CheckLanguageScreen(void (*content)()) {
    kiln::test::ComposeUiTest rule;
    rule.SetContent([content] { content(); });
    rule.WaitForIdle();
    const auto bounds = [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().boundsInRoot; };
    const auto says = [&](const char* tag) {
        const auto& t = rule.OnNodeWithTag(tag).FetchSemanticsNode().config.text;
        return t.empty() ? std::string() : std::string(t.front());
    };
    const float px = bounds("ten").Width() / 10;

    CHECK_EQ(says("rich"), std::string("Read the guide, now *"));
    CHECK_EQ(says("lines"), std::string("1 line, 21 long"));
    CHECK_EQ(bounds("star").Width(), 12 * px);
    CHECK_EQ(bounds("picture").Width(), 30 * px);
    CHECK_EQ(says("picture size"), std::string("2x1"));
    CHECK_EQ(bounds("inset").Width(), 15 * px);     // 10 and 5 of insets around nothing
    CHECK_EQ(bounds("cut").Width(), 5 * px);        // without the left one
    CHECK_EQ(says("drawn"), std::string("40x20"));
    CHECK_EQ(bounds("own layout").Width(), 2 * bounds("in it").Width());
    CHECK_EQ(says("intrinsic"), std::string("asked 10"));

    CHECK_EQ(says("at"), std::string("list 50, page 1"));
    CHECK_EQ(says("bar"), std::string("scrolled"));
    rule.OnNodeWithText("Row 50").AssertExists();
    rule.OnNodeWithText("Page 1").AssertExists();
    rule.OnNodeWithText("Stays").AssertExists();
    rule.OnNodeWithTag("go").PerformClick();
    rule.WaitForIdle();
    CHECK_EQ(says("at"), std::string("list 500, page 2"));
    rule.OnNodeWithText("Row 500").AssertExists();
    rule.OnNodeWithText("Page 2").AssertExists();
    CHECK_EQ(bounds("grows").Width(), 40 * px);     // the animation's end
}
