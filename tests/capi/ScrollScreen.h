// One screen, written in kiln++ (KilnppScroll.cpp) and in Rust (rust/src/scroll.rs), that must do the same in
// both: flings, ends, snapping and bringing into view by rules of the app's own; what a list keeps ready; an
// arrangement and a popup's place of its own; what is visible in another element; values and shared elements
// of a transition asked for while measuring.
#pragma once

#include "StyleScreen.h"

#include "kiln/ui/PrefetchScheduler.h"

#include <chrono>

inline void CheckScrollScreen(void (*content)()) {
    using std::string;
    kiln::test::ComposeUiTest rule;
    rule.SetContent([content] { content(); });
    rule.WaitForIdle();
    const auto bounds = [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().boundsInRoot; };
    const auto said = [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().config.text.front(); };
    const auto click = [&](const char* tag) { rule.OnNodeWithTag(tag).PerformClick(); rule.WaitForIdle(); };
    const auto near = [](float a, float b) { return std::abs(a - b) <= 1.5f; };

    // Each child further from the one before; and from the left although the text runs from the right.
    CHECK(near(bounds("step 1").left - bounds("step 0").left, 20) && near(bounds("step 2").left - bounds("step 0").left, 50));
    CHECK(near(bounds("left").left - bounds("from the right").left, 0));

    // Let go with speed: the app's fling goes on 5 px in each frame until 100 ms are over, whatever the speed.
    CHECK_EQ(said("flung"), string("not yet"));
    rule.OnNodeWithTag("fling list").PerformTouchInput([](auto& t) { t.SwipeUp(); });
    rule.WaitForIdle();
    CHECK_EQ(said("flung"), string("went on, up"));
    CHECK_EQ(said("ends"), string("made one"));   // the factory's effect, for the list without one of its own

    // Ten items of 20 px in 40: those ahead are composed before they are needed.
    while (kiln::ui::PrefetchScheduler::Main().Run(std::chrono::steady_clock::now() + std::chrono::seconds(1))) {}      // the app's spare time
    click("ready");
    CHECK_EQ(said("ready"), string("more than shown"));
    // The next layout starts there.
    click("jump");
    CHECK_EQ(said("jump"), string("at 7 5"));

    // A quarter of a page on; then the app says each fling goes to the third page.
    CHECK_EQ(said("pages"), string("0 and 25, 2 is 175 away"));
    rule.OnNodeWithTag("pager").PerformTouchInput([](auto& t) { t.SwipeLeft(); });
    rule.WaitForIdle();
    CHECK_EQ(said("pages"), string("3 and 0, 2 is -100 away"));
    click("pages");
    CHECK_EQ(said("pages"), string("1 and 50, 2 is 50 away"));

    // Under the anchor's right end.
    CHECK(near(bounds("popped").left - bounds("anchor").right, 5) && near(bounds("popped").top - bounds("anchor").bottom, 3));

    // In the window, but not in the element it scrolls in.
    CHECK_EQ(said("seen"), string("hidden"));
    click("seen");
    CHECK_EQ(said("seen"), string("visible"));
    CHECK_EQ(said("frame"), string("100 x 30"));
    // A child asks to be seen: the container is told where that is.
    click("show it");
    CHECK_EQ(said("brought"), string("60 to 70"));

    // Its own space, the window's and the parent's.
    CHECK_EQ(said("place"), string("5 further, back 0, in 200"));

    // 50 to 250 px, known only while measuring.
    CHECK(near(bounds("grown").Width(), 50));
    CHECK_EQ(said("match"), string("one alone"));
    rule.MainClock().autoAdvance = false;
    rule.OnNodeWithTag("grow").PerformClick();
    rule.MainClock().AdvanceTimeBy(66);
    CHECK(bounds("grown").Width() > 60 && bounds("grown").Width() < 240);
    CHECK_EQ(said("match"), string("a match"));
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(near(bounds("grown").Width(), 250));

    // The stretch by itself: pulled, let go, at rest.
    CHECK_EQ(said("stretch"), string("pulled 20, then rests"));
}
