// Content is given another state object than the one it had (a list per tab, a player per clip), and the one
// before is deleted. What it did with the first must not reach it again, and must work with the second.
#include "Check.h"

#include "kiln/foundation/AnchoredDraggable.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Lazy.h"
#include "kiln/foundation/Pager.h"
#include "kiln/foundation/Scroll.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/foundation/VideoSurface.h"
#include "kiln/foundation/text/BasicTextField.h"
#include "kiln/material3/Carousel.h"
#include "kiln/material3/DatePicker.h"
#include "kiln/material3/MaterialTheme.h"
#include "kiln/material3/NavigationDrawer.h"
#include "kiln/material3/Slider.h"
#include "kiln/material3/TimePicker.h"
#include "kiln/media/Player.h"
#include "kiln/test/ComposeUiTest.h"

#include <functional>

using namespace kiln;
using namespace kiln::foundation;

namespace {
    // `drive` changes what `read` gives.
    template<typename S>
    void SwapStates(std::function<std::shared_ptr<S>()> make, std::function<void(S&)> content, std::function<double(S&)> read,
                    std::function<void(kiln::test::ComposeUiTest&)> drive) {
        rt::State<int> version{ 0 };
        std::shared_ptr<S> now = make(), kept = make();
        kiln::test::ComposeUiTest rule({ .windowSize = { 400, 800 } });
        rule.SetContent([&] {
            (void)version.Get();
            material3::MaterialTheme([&] { Box(TestTag(FillMax({}, Axis::Both), "around"), ui::Alignment::TopStart(), false, [&] { content(*now); }); });
        });
        rule.WaitForIdle();
        const double start = read(*now);
        for (int i = 0; i < 3; ++i) {
            drive(rule);
            rule.WaitForIdle();
            CHECK(read(*now) != start);
            auto old = std::exchange(now, make());
            const double left = read(*old);
            version.Set(version.Peek() + 1);
            rule.WaitForIdle();
            CHECK_EQ(read(*now), start);
            CHECK_EQ(read(*old), left);
            old.reset();
            rule.WaitForIdle();
        }
        // Back and forth between two that both stay: one does not move the other.
        drive(rule);
        rule.WaitForIdle();
        const double first = read(*now);
        std::swap(now, kept);
        version.Set(version.Peek() + 1);
        rule.WaitForIdle();
        CHECK_EQ(read(*now), start);
        drive(rule);
        rule.WaitForIdle();
        CHECK(read(*now) != start);
        CHECK_EQ(read(*kept), first);
        std::swap(now, kept);
        version.Set(version.Peek() + 1);
        rule.WaitForIdle();
        CHECK_EQ(read(*now), first);
    }
    void Row_(int i) { Box(TestTag(SizeMod(Modifier{}, ui::Dp(180), ui::Dp(60)), "row" + std::to_string(i))); }
    const auto kUp = [](kiln::test::ComposeUiTest& r) { r.OnNodeWithTag("it").PerformTouchInput([](auto& s) { s.SwipeUp(); }); };
    const auto kLeft = [](kiln::test::ComposeUiTest& r) { r.OnNodeWithTag("it").PerformTouchInput([](auto& s) { s.SwipeLeft(); }); };
    Modifier It() { return TestTag(FillMax({}, Axis::Both), "it"); }
}

TEST(AListCanBeGivenAnotherState) {
    SwapStates<LazyListState>([] { return std::make_shared<LazyListState>(); },
        [](LazyListState& s) { LazyColumn(It(), s, [](LazyListScope& l) { l.Items(200, [](int i) { Row_(i); }); }); },
        [](LazyListState& s) { return s.FirstVisibleItemIndex() * 1000.0 + s.FirstVisibleItemScrollOffset(); }, kUp);
}
TEST(AGridCanBeGivenAnotherState) {
    SwapStates<LazyGridState>([] { return std::make_shared<LazyGridState>(); },
        [](LazyGridState& s) { LazyVerticalGrid(It(), GridCells::Fixed(2), s, [](LazyGridScope& l) { l.Items(200, [](int i) { Row_(i); }); }); },
        [](LazyGridState& s) { return s.FirstVisibleItemIndex() * 1000.0 + s.FirstVisibleItemScrollOffset(); }, kUp);
}
TEST(AStaggeredGridCanBeGivenAnotherState) {
    SwapStates<LazyStaggeredGridState>([] { return std::make_shared<LazyStaggeredGridState>(); },
        [](LazyStaggeredGridState& s) { LazyVerticalStaggeredGrid(It(), GridCells::Fixed(2), s, [](LazyStaggeredGridScope& l) { l.Items(200, [](int i) { Row_(i); }); }); },
        [](LazyStaggeredGridState& s) { return s.FirstVisibleItemIndex() * 1000.0 + s.FirstVisibleItemScrollOffset(); }, kUp);
}
TEST(APagerCanBeGivenAnotherState) {
    SwapStates<PagerState>([] { return std::make_shared<PagerState>(0, 0.0f, [] { return 9; }); },
        [](PagerState& s) { HorizontalPager(It(), s, [](int i) { Row_(i); }); },
        [](PagerState& s) { return s.CurrentPage() + double(s.CurrentPageOffsetFraction()); }, kLeft);
}
TEST(AScrollCanBeGivenAnotherState) {
    SwapStates<ScrollState>([] { return std::make_shared<ScrollState>(); },
        [](ScrollState& s) { Column(VerticalScroll(It(), s), [] { for (int i = 0; i < 60; ++i) Row_(i); }); },
        [](ScrollState& s) { return double(s.Value()); }, kUp);
}
TEST(ATextFieldCanBeGivenAnotherState) {
    SwapStates<TextFieldState>([] { return std::make_shared<TextFieldState>(); },
        [](TextFieldState& s) { BasicTextField(s, It()); },
        [](TextFieldState& s) { return double(s.Text().size()); },
        [](kiln::test::ComposeUiTest& r) { r.OnNodeWithTag("it").PerformClick(); r.OnNodeWithTag("it").PerformTextInput("ab"); });
}
TEST(ACarouselCanBeGivenAnotherState) {
    using material3::CarouselState;
    SwapStates<CarouselState>([] { return std::make_shared<CarouselState>(0, 0.0f, [] { return 9; }); },
        [](CarouselState& s) { material3::HorizontalMultiBrowseCarousel(s, ui::Dp(180), It(), [](const material3::CarouselItemScope&, int i) { Row_(i); }); },
        [](CarouselState& s) { return double(s.CurrentItem()); }, kLeft);
}
TEST(ASliderCanBeGivenAnotherState) {
    using material3::SliderState;
    SwapStates<SliderState>([] { return std::make_shared<SliderState>(); },
        [](SliderState& s) { material3::Slider(s, [&s](float v) { s.SetValue(v); }, TestTag(FillMax({}, Axis::Horizontal), "it")); },
        [](SliderState& s) { return double(s.Value()); },
        [](kiln::test::ComposeUiTest& r) { r.OnNodeWithTag("it").PerformTouchInput([](auto& s) { s.SwipeRight(); }); });
}
TEST(ADatePickerCanBeGivenAnotherState) {
    using material3::DatePickerState;
    constexpr std::int64_t kDay = 24LL * 3600 * 1000;
    SwapStates<DatePickerState>([] { return std::make_shared<DatePickerState>("en-US", 20000 * kDay); },
        [](DatePickerState& s) { material3::DatePicker(s); },
        [](DatePickerState& s) { return double(s.SelectedDateMillis().value_or(0)) + double(s.DisplayedMonthMillis()); },
        [](kiln::test::ComposeUiTest& r) { r.OnNode(kiln::test::HasContentDescription("next month", true)).PerformClick(); });
}
TEST(ATimePickerCanBeGivenAnotherState) {
    using material3::TimePickerState;
    SwapStates<TimePickerState>([] { return material3::MakeTimePickerState(3, 20, true); },
        [](TimePickerState& s) { material3::TimePicker(s); },
        [](TimePickerState& s) { return s.Hour() * 60.0 + s.Minute(); },
        [](kiln::test::ComposeUiTest& r) { r.OnNode(kiln::test::HasContentDescription("9 hours") && kiln::test::HasClickAction()).PerformClick(); });
}

// A drawer that has not been shown takes the places of its content from the first frame.
TEST(ADrawerCanBeGivenAnotherState) {
    using namespace material3;
    for (const bool modal : { true, false }) {
        std::array<std::shared_ptr<DrawerState>, 2> states{ std::make_shared<DrawerState>(DrawerValue::Closed), std::make_shared<DrawerState>(DrawerValue::Open) };
        rt::State<int> shown{ 0 };
        kiln::test::ComposeUiTest rule({ .windowSize = { 400, 800 } });
        rule.SetContent([&] {
            const auto& state = states[std::size_t(shown.Get())];
            const auto sheet = [] { Box(TestTag(SizeMod(Modifier{}, ui::Dp(300), ui::Dp(800)), "sheet")); };
            if (modal) ModalNavigationDrawer(sheet, {}, { .drawerState = state }, [] {});
            else DismissibleNavigationDrawer(sheet, {}, { .drawerState = state }, [] {});
        });
        rule.WaitForIdle();
        CHECK_EQ(states[0]->CurrentOffset(), -300.0f);
        shown.Set(1);
        rule.WaitForIdle();
        CHECK_EQ(states[1]->CurrentOffset(), 0.0f);
        rule.OnNodeWithTag("sheet").AssertIsDisplayed();
        shown.Set(0);
        rule.WaitForIdle();
        rule.OnNodeWithTag("sheet").AssertIsNotDisplayed();
    }
}

// The window goes to the player shown now, and the one before is done with it.
TEST(AVideoSurfaceCanBeGivenAnotherPlayer) {
    struct Engine final : media::PlayerEngine {
        void*& window;
        explicit Engine(void*& w) : window(w) {}
        void Load(media::EngineLoad) override {}
        void SetPlayWhenReady(bool) override {}
        void SeekTo(std::int64_t) override {}
        void SetRepeat(bool) override {}
        void SetVolume(float) override {}
        void SetSurface(ui::PlatformSurface s) override { window = s.nativeWindow; }
    };
    struct Reset { ~Reset() { media::SetPlayerEngineFactory({}); } } reset;
    std::array<void*, 3> windows{};
    int made = 0;
    media::SetPlayerEngineFactory([&]() -> std::unique_ptr<media::PlayerEngine> { return std::make_unique<Engine>(windows.at(made++)); });
    std::array<std::unique_ptr<media::Player>, 3> players;
    for (auto& p : players) p = std::make_unique<media::Player>();
    CHECK_EQ(made, 3);
    std::map<int, int> alive;   // a surface's id and the window it has
    int native[8]{}, next = 0;
    rt::State<int> shown{ 0 };
    kiln::test::ComposeUiTest rule({ .windowSize = { 400, 800 } });
    ui::ExternalSurfaceHost host;
    host.create = [&](int id, const ui::ExternalSurfaceConfig&) { alive[id] = -1; };
    host.update = [](int, const ui::ExternalSurfaceConfig&) {};
    host.release = [&](int id) { alive.erase(id); };
    rule.Owner().SetExternalSurfaceHost(host);
    rule.SetContent([&] { VideoSurface(FillMax({}, Axis::Both), *players[shown.Get()]); });
    for (int i = 0; i < 3; ++i) {
        shown.Set(i);
        rule.WaitForIdle();
        CHECK_EQ(alive.size(), std::size_t(1));
        for (auto& [id, window] : alive)
            if (window < 0) rule.Owner().DispatchExternalSurfaceCreated(id, ui::PlatformSurface{ &native[window = next++] }, 400, 300);
        rule.WaitForIdle();
        for (int p = 0; p < 3; ++p) CHECK((windows[p] != nullptr) == (p == i));
        if (i > 0) players[i - 1].reset();
    }
}
