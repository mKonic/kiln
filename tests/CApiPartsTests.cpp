// Navigation, the database, paging, constraint layouts and view models from C (capi/CApiParts.c)
// and kiln++ (capi/KilnppParts.cpp).
#include "Check.h"
#include "capi/LooksScreen.h"
#include "capi/LanguageScreen.h"
#include "capi/SystemScreen.h"
#include "capi/ExtrasScreen.h"
#include "capi/MotionScreen.h"
#include "capi/DrawingScreen.h"
#include "capi/TextScreen.h"
#include "capi/CameraScreen.h"

#include <kiln/kiln_db.h>
#include <kiln/kiln_nav.h>
#include <kiln/kiln_paging.h>

#include "kiln/foundation/Compose.h"
#include "kiln/lifecycle/ViewModelCompose.h"
#include "kiln/ui/Semantics.h"

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

using namespace kiln;

const char* kpp_missing_texts_are_empty();
const char* kpp_settings_are_reused();   // capi/KilnppPlatform.cpp
extern "C" {
    extern char parts_log[1024];
    extern kiln_nav_controller* parts_nav;
    void parts_navigation(void*);
    extern kiln_db_database* parts_db;
    void parts_open_database(void);
    void parts_insert(const char* title, bool fail);
    void parts_observe(void*);
    int parts_live_works(void);
    extern kiln_paging_items* parts_items;
    extern int parts_live_items;
    extern kiln_lazy_list_state* parts_list;
    void parts_paging(void*);
    void parts_constraint(void*);
}
extern std::string kpp_db_log;
int kpp_live_counters();
void kpp_parts_navigation();
void kpp_parts_navigate(const char* route);
void kpp_parts_back(const char* result);
void kpp_parts_open();
void kpp_parts_close();
void kpp_parts_insert(const std::string& title, bool fail);
void kpp_parts_query();
void kpp_parts_paging();
void kpp_parts_constraint();
void kpp_language_screen();
void kpp_motion_screen();
void kpp_drawing_screen();
void kpp_text_screen();
void kpp_style_screen();
void kpp_looks_screen();
void kpp_layout_screen();
void kpp_scroll_screen();
void kpp_detail_screen();
void kpp_extras_screen();
void kpp_system_screen(const char* folder);
void kpp_input_screen();
void kpp_platform_screen(const char* folder);
void kpp_state_screen();
void kpp_window_screen();
void kpp_words_screen();
void kpp_adaptive_screens(int part);
void kpp_media_screens(int part);
void kpp_camera_screens(int part);
void kpp_widgets();

namespace {
    struct Screen {
        ui::Owner owner;
        rt::Composition composition{ owner.Root(), rt::Dispatcher::Main() };
        std::int64_t nanos = 0;
        struct Models final : lifecycle::ViewModelStoreOwner {
            lifecycle::ViewModelStore store;
            lifecycle::ViewModelStore& GetViewModelStore() override { return store; }
        };
        std::shared_ptr<Models> models = std::make_shared<Models>();
        explicit Screen(kiln::Function<void()> content) {
            owner.SetDensity({ 1, 1 });
            composition.SetContent([this, content = std::move(content)] {   // as a window has it
                rt::Composition::Current()->Provide(lifecycle::LocalViewModelStoreOwner, lifecycle::ViewModelStoreOwnerPtr(models), content);
            });
            Frames(2);
        }
        ~Screen() { Clear(); }
        void Clear() { composition.SetContent([] {}); Frames(2); }
        void Frames(int n) {
            auto& d = rt::Dispatcher::Main();
            for (int i = 0; i < n; ++i) {
                d.AdvanceTimeBy(std::chrono::milliseconds(16));
                nanos += 16'000'000;
                d.RunPending();
                d.RunFrame(nanos);
                rt::Composition::RecomposeAll();
                owner.MeasureAndLayout({ 200, 400 });
            }
        }
        // Work on another thread takes as long as it takes: until `done`, or it failed.
        template<typename P> bool Until(P done) {
            for (int i = 0; i < 2000; ++i) {
                Frames(1);
                if (done()) return true;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            return false;
        }
        const ui::LayoutNode* Find(const std::string& tag) { return Find(owner.Root(), tag); }
        static const ui::LayoutNode* Find(const ui::LayoutNode& n, const std::string& tag) {
            if (!n.IsPlaced() && n.Parent()) return nullptr;
            ui::SemanticsConfiguration c;
            if (ui::CalculateSemanticsConfiguration(const_cast<ui::LayoutNode&>(n), c) && c.testTag == tag) return &n;
            for (const auto* child : n.Children())
                if (const auto* r = Find(*child, tag)) return r;
            return nullptr;
        }
    };
    struct Log { Log() { parts_log[0] = 0; } bool operator==(const char* s) const { return std::string(parts_log) == s; } };
}

TEST(CApiNavigationGoesBetweenScreensAndKeepsTheirModels) {
    Log log;
    Screen s([] { parts_navigation(nullptr); });
    CHECK(s.Find("home -"));
    CHECK_EQ(std::string(kiln_nav_controller_route(parts_nav)), std::string("home"));
    kiln_nav_controller_navigate(parts_nav, "note/42", nullptr);
    s.Frames(60);
    CHECK(s.Find("note 42 text 7"));   // the default of what the route leaves out
    CHECK(!s.Find("home -"));
    CHECK(log == "made;");
    CHECK_EQ(kiln_nav_controller_back_stack_size(parts_nav), 2);
    CHECK(kiln_nav_controller_is_in(parts_nav, "note/{id}?tab={tab}"));
    CHECK_EQ(std::string(kiln_nav_controller_previous_route(parts_nav)), std::string("home"));

    kiln_nav_controller_set_result(parts_nav, "picked", "blue");   // for the screen before
    CHECK(kiln_nav_controller_pop_back_stack(parts_nav));
    s.Frames(60);
    CHECK(s.Find("home blue"));
    CHECK(log == "made;cleared;");
    CHECK(!kiln_nav_controller_previous_route(parts_nav));

    CHECK(kiln_nav_controller_handle_deep_link(parts_nav, "https://example.com/note/9"));
    CHECK(!kiln_nav_controller_handle_deep_link(parts_nav, "https://example.com/other"));
    s.Frames(60);
    CHECK(s.Find("note 9 text 7"));
}

TEST(CApiDatabaseWritesAndObserves) {
    Log log;
    const int before = parts_live_works();
    parts_open_database();
    {
        Screen s([] { parts_observe(nullptr); });
        CHECK(s.Until([&] { return log == ";"; }));   // the empty table
        parts_insert("Milk", false);
        CHECK(s.Until([&] { return std::string(parts_log).find("Milk,;") != std::string::npos && std::string(parts_log).find("wrote;") != std::string::npos; }));
        parts_log[0] = 0;
        parts_insert("Eggs", true);   // rolled back
        CHECK(s.Until([&] { return std::string(parts_log).find("failed;") != std::string::npos; }));
        parts_insert("Bread", false);
        CHECK(s.Until([&] { return std::string(parts_log).find("Milk,Bread,;") != std::string::npos; }));
        CHECK(std::string(parts_log).find("Eggs") == std::string::npos);
    }
    kiln_db_database_close(parts_db);
    Screen after([] {});
    CHECK(after.Until([&] { return parts_live_works() == before; }));   // every callback was dropped
}

TEST(CApiPagingLoadsAsItScrollsAndRetries) {
    Log log;
    {
        Screen s([] { parts_paging(nullptr); });
        s.Frames(5);
        CHECK(s.Find("row 1") && s.Find("row 5"));
        kiln_lazy_list_state_scroll_to_item(parts_list, kiln_paging_items_count(parts_items) - 1, 0, {});
        s.Frames(10);
        CHECK_EQ(kiln_paging_items_count(parts_items), 20);
        CHECK(log == "page 2 failed once;");
        CHECK(kiln_paging_items_status_of(parts_items, KILN_LOAD_TYPE_APPEND) == KILN_PAGING_STATUS_FAILED);
        CHECK_EQ(std::string(kiln_paging_items_error(parts_items, KILN_LOAD_TYPE_APPEND)), std::string("no network"));
        kiln_paging_items_retry(parts_items);
        s.Frames(5);
        CHECK(log == "page 2 failed once;page 2 failed once;");
        CHECK_EQ(parts_live_items, 20);
    }
    Screen after([] {});
    after.Frames(3);
    CHECK_EQ(parts_live_items, 0);
}

TEST(CApiConstraintLayoutPlacesByNames) {
    Screen s([] { parts_constraint(nullptr); });
    const auto* a = s.Find("ca");
    const auto* b = s.Find("cb");
    CHECK(a && b);
    if (!a || !b) return;
    CHECK(a->PositionInRoot() == (ui::Offset{ 20, 10 }));
    CHECK(b->PositionInRoot() == (ui::Offset{ 65, 40 }));   // past the barrier, below a
    CHECK_EQ(b->Size().width, 135);
}

TEST(KilnppCallbacksGetAnEmptyTextForNone) {
    const char* wrong = kpp_missing_texts_are_empty();
    if (wrong) std::printf("  %s\n", wrong);
    CHECK(!wrong);
}

// kiln owns a callback from the call that takes it: settings give each call one of its own.
TEST(KilnppSettingsArePassedOnManyTimes) {
    const char* wrong = kpp_settings_are_reused();
    if (wrong) std::printf("  %s\n", wrong);
    CHECK(!wrong);
}

TEST(KilnppNavigationAndViewModels) {
    Screen s([] { kpp_parts_navigation(); });
    CHECK(s.Find("khome -"));
    kpp_parts_navigate("note/3");
    s.Frames(60);
    CHECK(s.Find("knote 3 5"));
    CHECK_EQ(kpp_live_counters(), 1);
    kpp_parts_back("red");
    s.Frames(60);
    CHECK(s.Find("khome red"));
    CHECK_EQ(kpp_live_counters(), 0);
}

TEST(KilnppDatabasePagingAndConstraints) {
    kpp_db_log.clear();
    kpp_parts_open();
    {
        Screen s([] { kpp_parts_query(); });
        kpp_parts_insert("Milk", false);
        CHECK(s.Until([&] { return s.Find("ktitles Milk") != nullptr; }));
        kpp_parts_insert("Eggs", true);
        CHECK(s.Until([&] { return kpp_db_log.ends_with("failed;"); }));     // writes started together have no order
        kpp_parts_insert("Bread", false);
        CHECK(s.Until([&] { return s.Find("ktitles Milk Bread") != nullptr && kpp_db_log.ends_with("row 2;"); }));
        CHECK_EQ(kpp_db_log, std::string("row 1;failed;row 2;"));
    }
    kpp_parts_close();
    Screen p([] { kpp_parts_paging(); });
    p.Frames(20);
    CHECK(p.Find("kwords w0 w1 w2 w3 w4 w5 w6 w7 w8"));
    CHECK(p.Find("kend"));
    Screen c([] { kpp_parts_constraint(); });
    const auto* a = c.Find("kca");
    CHECK(a != nullptr);
    if (a) CHECK_EQ(a->PositionInRoot().x, 40.0f);
    if (a) CHECK_EQ(a->PositionInRoot().y, 40.0f);
    for (const char* tag : { "kcb", "kcc" }) {
        const auto* sized = c.Find(tag);
        CHECK(sized && sized->Size().width == 20.0f);
    }
}

TEST(KilnppTextPicturesStatesAndDrawing) { CheckLanguageScreen(kpp_language_screen); }
TEST(KilnppAnimation) { CheckMotionScreen(kpp_motion_screen); }
TEST(KilnppDrawing) { CheckDrawingScreen(kpp_drawing_screen); }

TEST(KilnppEditingAndStylingText) { CheckTextScreen(kpp_text_screen); }

TEST(KilnppStyles) { CheckStyleScreen(kpp_style_screen); }
TEST(KilnppLooks) { CheckLooksScreen(kpp_looks_screen); }

TEST(KilnppLayouts) { CheckLayoutScreen(kpp_layout_screen); }
TEST(KilnppScrolling) { CheckScrollScreen(kpp_scroll_screen); }
TEST(KilnppSystem) { CheckSystemScreen(kpp_system_screen); }
TEST(KilnppDetails) { CheckDetailScreen(kpp_detail_screen); }
TEST(KilnppExtras) { CheckExtrasScreen(kpp_extras_screen); }

TEST(KilnppInput) { CheckInputScreen(kpp_input_screen); }

TEST(KilnppPlatform) { CheckPlatformScreen(kpp_platform_screen); }

TEST(KilnppState) { CheckStateScreen(kpp_state_screen); }

TEST(KilnppWindow) { CheckWindowScreen(kpp_window_screen); }

TEST(KilnppWords) { CheckWordsScreen(kpp_words_screen); }

TEST(KilnppWidgets) { CheckWidgets(kpp_widgets); }

TEST(KilnppAdaptive) { CheckAdaptiveScreens(kpp_adaptive_screens); }

TEST(KilnppMedia) { CheckMediaScreens(kpp_media_screens); }
TEST(KilnppCamera) { CheckCameraScreens(kpp_camera_screens); }
