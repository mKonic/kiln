// One screen, written in kiln++ (KilnppText.cpp) and in Rust (rust/src/text.rs), that must do the
// same in both: fields whose edits are changed, refused, shown otherwise, made by the app and undone;
// selected text, entries in its menu; HTML, lists and notes; and the rarer parts of a style.
#pragma once

#include "../Check.h"

#include "kiln/test/ComposeUiTest.h"
#include "kiln/text/Paragraph.h"

#include <string>
#include <vector>

inline void CheckTextScreen(void (*content)()) {
    using std::string;
    kiln::test::ComposeUiTest rule;
    rule.SetContent([content] { content(); });
    rule.WaitForIdle();
    const auto config = [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().config; };
    const auto says = [&](const char* tag) {
        const auto t = config(tag).text;
        return t.empty() ? string() : string(t.front());
    };
    const auto click = [&](const char* tag) { rule.OnNodeWithTag(tag).PerformClick(); rule.WaitForIdle(); };
    const auto type = [&](const char* tag, const char* text) { rule.OnNodeWithTag(tag).PerformTextInput(text); rule.WaitForIdle(); };

    // Capitals, no digits, six letters at most.
    type("code", "ab");
    CHECK_EQ(says("code is"), string("AB, cursor 2 2"));
    type("code", "7");
    CHECK_EQ(says("code is"), string("AB, cursor 2 2"));
    type("code", "cdefgh");
    CHECK_EQ(says("code is"), string("ABCDEF, cursor 6 6"));
    // By value: the dashes go.
    type("plain", "1-2");
    CHECK_EQ(says("plain is"), string("12"));
    // Spaces that only show.
    type("card", "12345678");
    CHECK_EQ(says("card is"), string("12345678, 9 shown"));
    // The app's own edit, then back and forth.
    click("edit");
    CHECK_EQ(says("edited"), string("<ABDEF>! was ABCDEF, 3 changes, 1st 0 1"));
    CHECK_EQ(says("code is"), string("<ABDEF>!, cursor 1 3"));
    CHECK_EQ(says("selected in code"), string("AB"));
    click("undo");
    CHECK_EQ(says("code is").substr(0, 6), string("ABCDEF"));
    CHECK_EQ(says("can"), string("undo true, redo true"));     // the typing is still there to undo
    click("redo");
    CHECK_EQ(says("code is").substr(0, 8), string("<ABDEF>!"));
    CHECK_EQ(says("can"), string("undo true, redo false"));
    click("forget");
    CHECK_EQ(says("code is"), string(", cursor 0 0"));
    CHECK_EQ(says("can"), string("undo false, redo false"));

    // Selecting, and the menu over it.
    click("select");
    CHECK_EQ(says("selection"), string("One two/Three"));
    click("unselect");
    CHECK_EQ(says("selection"), string());
    rule.OnNodeWithText("One two").PerformTouchInput([](auto& t) { t.LongClick(kiln::ui::Offset{ 4, 4 }); });
    rule.WaitForIdle();
    CHECK_EQ(says("selection"), string("One"));
    CHECK(rule.Owner().TextToolbarShown());
    const auto entries = rule.Owner().TextToolbarEntries();
    CHECK_EQ(int(entries.size()), 2);       // Select all is filtered out
    if (entries.size() == 2) {
        CHECK(entries[0].id == kiln::ui::TextToolbarItemId::Copy);
        CHECK_EQ(entries[1].label, string("Shout One"));
        rule.Owner().OnTextToolbarItem(1);
        rule.WaitForIdle();
        CHECK(!rule.Owner().TextToolbarShown());
    }
    CHECK_EQ(says("shouted"), string("ONE"));

    CHECK_EQ(says("html"), string("Read this now"));
    rule.OnNodeWithTag("html").PerformFirstLinkClick();
    rule.WaitForIdle();
    CHECK_EQ(says("went"), string("https://a.example"));
    CHECK_EQ(says("noted"), string("7 none, 10 long"));
    const auto style = [&](const char* tag) {
        const auto of = config(tag).getTextLayoutResult;
        const auto l = of ? of() : nullptr;
        return l ? std::optional(l->LayoutInput()) : std::nullopt;
    };
    namespace kt = kiln::text;
    if (const auto listed = style("list"); listed) {
        const auto& p = listed->text.ParagraphStyles();
        CHECK_EQ(int(p.size()), 4);             // the last one within the third
        if (p.size() == 4) {
            CHECK(p[0].item.textAlign == kt::TextAlign::Center);
            CHECK(p[1].item.textIndent && p[3].item.textIndent);
            if (p[1].item.textIndent && p[3].item.textIndent)
                CHECK_EQ(p[3].item.textIndent->firstLine.value, 2 * p[1].item.textIndent->firstLine.value);
        }
    } else CHECK(false);
    if (const auto fancy = style("fancy"); fancy) {
        const auto& s = fancy->style;
        CHECK(s.span.fontFamily == kt::FontFamily::Serif());
        CHECK(s.span.brush && s.span.brush->colors.size() == 2);
        CHECK(s.span.shadow && s.span.shadow->blurRadius == 3);
        CHECK(s.span.fontFeatureSettings == string("tnum"));
        CHECK(s.span.baselineShift && s.span.baselineShift->multiplier == 0.5f);
        CHECK_EQ(s.span.fontSize.value, 18.0f);
        CHECK(s.paragraph.textIndent && s.paragraph.textIndent->firstLine.value == 20);
        CHECK(s.paragraph.hyphens == kt::Hyphens::Auto);
        CHECK(s.paragraph.lineBreak == kt::LineBreak::Paragraph());
    } else CHECK(false);
}
