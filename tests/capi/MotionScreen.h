// One screen, written in kiln++ (KilnppMotion.cpp) and in Rust (rust/src/motion.rs), that must do the
// same in both: transitions with values and contents on them, moved by time and by hand, shared
// elements, values told where to go, keyframes, curves, endless and deferred ones.
#pragma once

#include "../Check.h"

#include "kiln/test/ComposeUiTest.h"

#include <cmath>
#include <string>

inline void CheckMotionScreen(void (*content)()) {
    kiln::test::ComposeUiTest rule;
    rule.SetContent([content] { content(); });
    rule.WaitForIdle();
    const auto bounds = [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().boundsInRoot; };
    const auto says = [&](const char* tag) {
        const auto& t = rule.OnNodeWithTag(tag).FetchSemanticsNode().config.text;
        return t.empty() ? std::string() : std::string(t.front());
    };
    const auto near = [](float a, float b) { return std::abs(a - b) <= 1.5f; };
    const auto press = [&](const char* tag) { rule.OnNodeWithTag(tag).PerformClick(); };
    const float px = bounds("ten").Width() / 10;

    CHECK_EQ(says("curves"), std::string("5 of 10, 250 ms, back 5"));

    // A transition by time: through its keyframe, contents with it.
    CHECK_EQ(says("state"), std::string("0 to 0"));
    CHECK(near(bounds("wide").Width(), 20 * px));
    CHECK(near(bounds("shared").Width(), 10 * px));
    rule.OnNodeWithTag("only one").AssertDoesNotExist();
    rule.MainClock().autoAdvance = false;
    press("go");
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    CHECK_EQ(says("state"), std::string("0 to 1, moving"));
    float widest = 0;
    for (int i = 0; i < 20; ++i) {
        rule.MainClock().AdvanceTimeByFrame();
        widest = std::max(widest, bounds("wide").Width());
        if (i == 3) {   // side by side, moving to the left
            CHECK(bounds("slid").left > 20 * px && bounds("slid").left < 100 * px);
            CHECK(near(bounds("from").right, bounds("slid").left));
        }
        if (i == 8) rule.OnNodeWithText("Page 0").AssertExists();   // on its way out
    }
    CHECK(widest > 80 * px);                        // the keyframe at 100, past the end's 60
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK_EQ(says("state"), std::string("1 to 1"));
    CHECK(near(bounds("wide").Width(), 60 * px));
    CHECK(near(bounds("shared").Width(), 40 * px));
    rule.OnNodeWithTag("only one").AssertExists();
    rule.OnNodeWithText("Page 0").AssertDoesNotExist();
    rule.OnNodeWithText("Page 1").AssertExists();
    rule.OnNodeWithText("Faded 1").AssertExists();

    // By hand.
    press("half");
    rule.WaitForIdle();
    CHECK_EQ(says("sought"), std::string("50 at 50"));
    press("rest");
    rule.WaitForIdle();
    CHECK_EQ(says("sought"), std::string("100 at 0"));

    // Told where to go, and where it ended.
    press("run");
    rule.WaitForIdle();
    CHECK_EQ(says("ran"), std::string("30, reached its bound"));

    // Waiting to go: both are there, then only the new one.
    press("defer");
    rule.WaitForIdle();
    CHECK_EQ(says("pending"), std::string("0, then 1"));
    rule.OnNodeWithText("Later 0").AssertExists();
    rule.OnNodeWithText("Later 1").AssertExists();
    press("release");
    rule.WaitForIdle();
    CHECK_EQ(says("pending"), std::string("1"));
    rule.OnNodeWithText("Later 0").AssertDoesNotExist();

    // Without end.
    rule.MainClock().autoAdvance = false;
    press("spin");
    for (int i = 0; i < 6; ++i) rule.MainClock().AdvanceTimeByFrame();
    CHECK(says("turned") != "0");
    CHECK(!says("turned").empty());
}
