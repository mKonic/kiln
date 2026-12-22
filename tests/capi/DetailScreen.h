// One screen, written in kiln++ (KilnppDetail.cpp) and in Rust (rust/src/detail.rs), that must do the same in
// both: colours in other colour spaces, where the parts of a text are, what a styled text holds, a text that
// chooses its size, focus that is held and given back, the pixels of a picture, a drag between places that the
// app may refuse, where a finger was between two events, and which keyboards and mice there are.
#pragma once

#include "StyleScreen.h"

#include "kiln/test/MonospaceText.h"
#include "kiln/ui/InputDevices.h"

inline void CheckDetailScreen(void (*content)()) {
    using std::string;
    kiln::test::MonospaceText letters;
    kiln::test::ComposeUiTestOptions options;
    options.text = &letters;
    kiln::test::ComposeUiTest rule(options);
    rule.SetContent([content] { content(); });
    rule.WaitForIdle();
    const auto said = [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().config.text.front(); };
    const auto click = [&](const char* tag) { rule.OnNodeWithTag(tag).PerformClick(); rule.WaitForIdle(); };

    // sRGB's red in thousandths of Display P3, and back; half grey where values are the root of the light;
    // white in L*a*b*; what is halfway from black to white for the eye.
    CHECK_EQ(said("p3"), string("Display P3: 917 200 139, back ffff0000"));
    CHECK_EQ(said("roots"), string("465 465 465"));
    CHECK_EQ(said("lab"), string("100, 0 to 100"));
    CHECK_EQ(said("half"), string("ff636363"));

    CHECK_EQ(said("word"), string("wide, 6 to 10"));
    CHECK_EQ(said("boxes"), string("1 line, 4 letters, 1 selected, outline as wide: true"));
    CHECK_EQ(said("held"), string("0 to 16, right to left: false false"));
    CHECK_EQ(said("notes"), string("user=7 at 3-10; https://a.example at 14-18; bold at 3-10"));
    CHECK_EQ(said("part"), string("someone: user=7 at 0-7"));
    // 40, 20 and 10 sp tried in 60 px.
    click("chosen");
    CHECK_EQ(said("chosen"), string("smaller than 40: true, tried more than one: true"));

    click("hold");
    CHECK_EQ(said("hold"), string("held true, other false, freed true, other true"));
    click("give back");
    CHECK_EQ(said("give back"), string("saved true, moved true, back true, second has it: true"));

    CHECK_EQ(said("pixels"), string("ffff0000 ff00ff00 | ff0000ff | 4 x 6"));

    // The app refuses the third place: a drag to there goes back, one to the second stays.
    CHECK_EQ(said("sheet"), string("at 0 of 0 to 80, near 30: 1, half: 50"));
    const auto drag = [&](float by) {
        rule.OnNodeWithTag("dragged").PerformTouchInput([by](auto& t) {
            t.Down({ 10, 10 });
            for (int i = 0; i < 4; ++i) t.MoveBy({ 0, by / 4 });
            t.AdvanceEventTime(500);
            t.Up();
        });
        rule.WaitForIdle();
    };
    drag(95);
    CHECK_EQ(said("sheet").substr(0, 5), string("at 0 "));
    drag(55);
    CHECK_EQ(said("sheet").substr(0, 5), string("at 1 "));

    rule.OnNodeWithTag("pad").PerformTouchInput([](auto& t) { t.Down({ 10, 10 }); t.UpdatePointerTo({ 30, 10 }); t.MoveWithHistory({ -10, -5 }, { { 20, 10 }, { 25, 10 } }); t.Up(); });
    rule.WaitForIdle();
    CHECK_EQ(said("history"), string("20 then 25 then 30"));

    CHECK_EQ(said("devices"), string("0"));
    kiln::ui::InputDeviceInfo keyboard;
    keyboard.id = 4;
    keyboard.sources = kiln::ui::InputDeviceInfo::SourceKeyboard;
    keyboard.keyboardType = kiln::ui::InputDeviceInfo::Alphabetic;
    rule.Owner().Devices().Update(keyboard);
    rule.WaitForIdle();
    CHECK_EQ(said("devices"), string("1: keyboard 4"));
}
