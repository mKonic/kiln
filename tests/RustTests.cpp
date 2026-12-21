// Content written in Rust with the kiln crate (tests/rust), shown and touched here.
#include "Check.h"

#include "kiln/test/ComposeUiTest.h"

using namespace kiln;
using namespace kiln::test;

extern "C" {
    int rust_clicks();
    int rust_dropped();
    void rust_elements();
    void rust_replaced_callback();
    void rust_material();
    void rust_lists();
    void rust_glass();
    void rust_icons();
}

TEST(RustElementsShowInOrderWithTheirSettings) {
    ComposeUiTest rule;
    rule.SetContent([] { rust_elements(); });
    rule.WaitForIdle();
    const auto bounds = [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().boundsInRoot; };
    const float px = bounds("bar0").Width() / 10;
    CHECK_EQ(bounds("column").Width(), 200 * px);
    CHECK_EQ(bounds("bar2").Width(), 30 * px);
    CHECK_EQ(bounds("bar0").right, 190 * px);   // at the end, inside the padding
    CHECK_EQ(bounds("bar1").top - bounds("bar0").bottom, 6 * px);
    CHECK(bounds("count").top == 10 * px && bounds("add").top > bounds("bar2").bottom);
    rule.OnNodeWithText("Count 0").AssertExists();
    rule.OnNodeWithTag("add").PerformClick();
    rule.WaitForIdle();
    rule.OnNodeWithTag("add").PerformClick();
    rule.WaitForIdle();
    rule.OnNodeWithText("Count 2").AssertExists();
    rule.OnNodeWithText("More than none").AssertExists();
}

TEST(RustCallbackSetTwiceReleasesTheFirst) {
    rust_clicks();
    rust_dropped();
    {
        ComposeUiTest rule;
        rule.SetContent([] { rust_replaced_callback(); });
        rule.WaitForIdle();
        rule.OnNodeWithText("New").AssertExists();
        rule.OnNodeWithText("Old").AssertDoesNotExist();
        rule.OnNodeWithTag("button").PerformClick();
        rule.WaitForIdle();
        CHECK_EQ(rust_clicks(), 1);
    }
    CHECK_EQ(rust_dropped(), 1);
}

TEST(RustMaterialControlsTakeChainedSettings) {
    ComposeUiTest rule;
    rule.SetContent([] { rust_material(); });
    rule.WaitForIdle();
    for (const char* text : { "Title", "Coloured", "off" }) rule.OnNodeWithText(text).AssertExists();
    rule.OnNodeWithTag("coloured").PerformClick();
    rule.WaitForIdle();
    rule.OnNodeWithTag("check").AssertIsOn();
    rule.OnNodeWithTag("check").PerformClick();
    rule.WaitForIdle();
    rule.OnNodeWithText("off").AssertExists();
}

TEST(RustLazyListsShowWhatIsInView) {
    ComposeUiTest rule;
    rule.SetContent([] { rust_lists(); });
    rule.WaitForIdle();
    for (const char* text : { "Head", "Row 0", "Grid", "Cell 1" }) rule.OnNodeWithText(text).AssertExists();
    rule.OnNodeWithText("Row 500").AssertDoesNotExist();
}

TEST(RustGlassMenuAndTabs) {
    rust_clicks();
    ComposeUiTest rule;
    rule.SetContent([] { rust_glass(); });
    rule.WaitForIdle();
    rule.OnNodeWithText("Two").PerformClick();
    rule.WaitForIdle();
    rule.OnNodeWithText("Tab 1").AssertExists();
    rule.OnNodeWithText("More").PerformClick();
    rule.WaitForIdle();
    rule.OnNodeWithText("Share").PerformClick();
    rule.WaitForIdle();
    CHECK_EQ(rust_clicks(), 1);
}

TEST(RustIconsOfTheSetAndOfAnSvgFile) {
    rust_clicks();
    ComposeUiTest rule;
    rule.SetContent([] { rust_icons(); });
    rule.WaitForIdle();
    const auto width = [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().boundsInRoot.Width(); };
    const float px = width("search") / 24;
    CHECK_EQ(width("large"), 48 * px);
    CHECK_EQ(width("logo"), 40 * px);
    for (const char* says : { "Search", "Back" }) rule.OnNodeWithContentDescription(says).AssertExists();
    rule.OnNodeWithTag("close").PerformClick();
    rule.OnNodeWithContentDescription("Add").PerformClick();
    rule.WaitForIdle();
    CHECK_EQ(rust_clicks(), 11);
}
