// Content written in Rust with the kiln crate (tests/rust), shown and touched here.
#include "Check.h"
#include "capi/LooksScreen.h"
#include "capi/LanguageScreen.h"
#include "capi/SystemScreen.h"
#include "capi/ExtrasScreen.h"
#include "capi/MotionScreen.h"
#include "capi/DrawingScreen.h"
#include "capi/TextScreen.h"
#include "capi/CameraScreen.h"

#include "kiln/test/ComposeUiTest.h"

#include <chrono>
#include <thread>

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
    int rust_live();
    void rust_navigation();
    void rust_database();
    void rust_close_database();
    void rust_paging();
    void rust_constraint();
    void rust_language_screen();
    void rust_motion_screen();
    void rust_drawing_screen();
    void rust_text_screen();
    void rust_style_screen();
    void rust_looks_screen();
    void rust_layout_screen();
    void rust_scroll_screen();
    void rust_detail_screen();
    void rust_extras_screen();
    void rust_system_screen(const char* folder);
    void rust_input_screen();
    void rust_platform_screen(const char* folder);
    void rust_state_screen();
    void rust_window_screen();
    void rust_words_screen();
    void rust_adaptive_screens(int part);
    void rust_media_screens(int part);
    void rust_camera_screens(int part);
    void rust_widgets();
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

TEST(RustNavigatesBetweenScreensAndKeepsTheirModels) {
    const int live = rust_live();
    ComposeUiTest rule;
    rule.SetContent([] { rust_navigation(); });
    rule.WaitForIdle();
    rule.OnNodeWithText("Picked nothing").AssertExists();
    rule.OnNodeWithTag("open").PerformClick();
    rule.WaitForIdle();
    rule.OnNodeWithText("Note 7 of 30").AssertExists();
    CHECK_EQ(rust_live(), live + 1);
    rule.OnNodeWithTag("back").PerformClick();
    rule.WaitForIdle();
    rule.OnNodeWithText("Picked blue").AssertExists();
    CHECK_EQ(rust_live(), live);
}

namespace {
    // Until the node says `text`: work on another thread takes as long as it takes.
    bool Says(ComposeUiTest& rule, const char* tag, const char* text) {
        for (int i = 0; i < 2000; ++i) {
            rule.WaitForIdle();
            const auto& c = rule.OnNodeWithTag(tag).FetchSemanticsNode().config;
            if (!c.text.empty() && c.text.front() == text) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
}
TEST(RustWritesToADatabaseAndSeesTheChanges) {
    {
        ComposeUiTest rule;
        rule.SetContent([] { rust_database(); });
        CHECK(Says(rule, "titles", "[]"));
        rule.OnNodeWithTag("add").PerformClick();
        CHECK(Says(rule, "titles", "[Milk None]"));
        CHECK(Says(rule, "said", "Ok(1)"));
        rule.OnNodeWithTag("fail").PerformClick();
        CHECK(Says(rule, "said", "Error code: 1, message: no such table: nowhere"));
        rule.OnNodeWithTag("add").PerformClick();
        CHECK(Says(rule, "titles", "[Milk None, Milk None]"));   // without what failed
    }
    rust_close_database();
}

TEST(RustLoadsPagesFromAnotherThread) {
    const int live = rust_live();
    {
        ComposeUiTest rule;
        rule.SetContent([] { rust_paging(); });
        rule.WaitUntilAtLeastOneExists(HasText("Word 0"));
        // Seeing the last word of a page starts the next load; it does not mean
        // that the new rows are already available to ScrollToIndex.
        for (int index : { 9, 19, 29, 39, 40 }) {
            rule.WaitUntil([&] {
                const auto rows = rule.OnNodeWithTag("words").FetchSemanticsNode().config.collectionInfo;
                return rows && rows->first > index;
            }, 2000, "page added to the list");
            rule.OnNodeWithTag("words").PerformScrollToIndex(index);
            rule.WaitUntilAtLeastOneExists(HasText(index == 40 ? "The end" : "Word " + std::to_string(index)));
        }
        CHECK_EQ(rust_live(), live + 40);
    }
    ComposeUiTest after;
    after.SetContent([] {});
    after.WaitForIdle();
    CHECK_EQ(rust_live(), live);
}

TEST(RustPlacesByConstraints) {
    ComposeUiTest rule;
    rule.SetContent([] { rust_constraint(); });
    rule.WaitForIdle();
    const auto bounds = [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().boundsInRoot; };
    const float px = bounds("body").Width() / 10;
    CHECK_EQ(bounds("title").left, 20 * px);
    CHECK_EQ(bounds("body").left, 70 * px);
    CHECK_EQ(bounds("body").top, 30 * px);
    CHECK_EQ(bounds("least").Width(), 30 * px);
    CHECK_EQ(bounds("most").Width(), 30 * px);
}

TEST(RustTextPicturesStatesAndDrawing) { CheckLanguageScreen([] { rust_language_screen(); }); }
TEST(RustAnimation) { CheckMotionScreen([] { rust_motion_screen(); }); }
TEST(RustDrawing) { CheckDrawingScreen([] { rust_drawing_screen(); }); }

TEST(RustEditingAndStylingText) { CheckTextScreen([] { rust_text_screen(); }); }

TEST(RustStyles) { CheckStyleScreen([] { rust_style_screen(); }); }
TEST(RustLooks) { CheckLooksScreen([] { rust_looks_screen(); }); }

TEST(RustLayouts) { CheckLayoutScreen([] { rust_layout_screen(); }); }
TEST(RustScrolling) { CheckScrollScreen([] { rust_scroll_screen(); }); }
TEST(RustSystem) { CheckSystemScreen([](const char* folder) { rust_system_screen(folder); }); }
TEST(RustDetails) { CheckDetailScreen([] { rust_detail_screen(); }); }
TEST(RustExtras) { CheckExtrasScreen([] { rust_extras_screen(); }); }

TEST(RustInput) { CheckInputScreen([] { rust_input_screen(); }); }

TEST(RustPlatform) { CheckPlatformScreen([](const char* folder) { rust_platform_screen(folder); }); }

TEST(RustState) { CheckStateScreen(rust_state_screen); }

TEST(RustWindow) { CheckWindowScreen(rust_window_screen); }

TEST(RustWords) { CheckWordsScreen(rust_words_screen); }

TEST(RustWidgets) { CheckWidgets(rust_widgets); }

TEST(RustAdaptive) { CheckAdaptiveScreens(rust_adaptive_screens); }

TEST(RustMedia) { CheckMediaScreens(rust_media_screens); }
TEST(RustCamera) { CheckCameraScreens(rust_camera_screens); }
