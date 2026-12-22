// One screen, written in kiln++ (KilnppWindow.cpp) and in Rust (rust/src/window.rs), that must do the same in
// both: what the screen is like and does, and what is stored and runs in the background, with stand-ins for
// Android's side.
#pragma once

#include "StateScreen.h"
#include "kiln/security/KeyStore.h"
#include "kiln/ui/ActivityCallbacks.h"
#include "kiln/ui/AppDirectories.h"
#include "kiln/ui/Back.h"
#include "kiln/ui/Configuration.h"
#include "kiln/ui/FullyDrawn.h"
#include "kiln/work/Alarm.h"
#include "kiln/work/Work.h"

#include <chrono>
#include <map>
#include <thread>

inline void CheckWindowScreen(void (*content)()) {
    using std::string;
    using namespace kiln;
    struct TestWindow final : ui::Window {
        bool secure = false;
        bool IsFlagSecure() const override { return secure; }
        void SetFlagSecure(bool s) override { secure = s; }
    } window;
    struct TestWindowInfo final : ui::WindowInfo {
        bool IsWindowFocused() const override { return true; }
        ui::IntSize ContainerSize() const override { return { 800, 400 }; }
    } windowInfo;
    struct Haptics final : ui::HapticFeedback {
        std::vector<ui::HapticFeedbackType> felt;
        void PerformHapticFeedback(ui::HapticFeedbackType type) override { felt.push_back(type); }
    };
    const auto haptics = std::make_shared<Haptics>();
    const string folder = test::MakeTempDir("kiln-window-");
    ui::SetAppDirectories(folder, folder, folder);
    std::map<string, security::KeyGenSpec> keys;
    security::SetKeyStoreHost({ .generate = [&](const string& a, const security::KeyGenSpec& s) { keys[a] = s; return true; },
                                .remove = [&](const string& a) { return keys.erase(a) > 0; }, .contains = [&](const string& a) { return keys.contains(a); },
                                .publicKey = [](const string&) { return std::optional(std::vector<std::uint8_t>{ 4, 5 }); } });
    std::map<int, string> jobs;
    std::int64_t clock = 1'000'000;
    work::SetWorkHost({ .schedule = [&](const work::WorkSpec& s, std::int64_t) { jobs[work::JobId(s.id)] = s.id; }, .cancel = [&](int id) { jobs.erase(id); }, .finished = [](int, bool) {}, .now = [&] { return clock; } });
    alarm::SetAlarmHost({ .pending = [] { return std::vector<alarm::Alarm>{ { .name = "tea", .triggerAtMillis = 5000, .payload = "green" } }; } });
    {
        // Like an activity's, it outlives the content.
        int drawn = 0;
        ui::FullyDrawnReporter reporter([](auto f) { f(); }, [&] { ++drawn; });
        kiln::test::ComposeUiTest rule;
        auto& owner = rule.Owner();
        std::vector<std::pair<std::uint32_t, bool>> bars;
        std::optional<std::pair<bool, bool>> icons;
        std::optional<ui::SystemBarStyle> style;
        owner.SetInsetsVisibilityHost({ .setVisible = [&](std::uint32_t t, bool show) { bars.emplace_back(t, show); }, .setBehavior = [](int) {} });
        owner.SetSystemBarsAppearanceHost([&](bool s, bool n) { icons = { s, n }; });
        owner.SetEdgeToEdgeHost([&](const ui::SystemBarStyle& s, const ui::SystemBarStyle&) { style = s; });
        ui::Configuration device;
        device.fontScale = 1.5f;
        device.densityDpi = 420;
        device.screenWidthDp = 800;
        device.screenHeightDp = 400;
        device.orientation = ui::Configuration::kOrientationLandscape;
        device.locales = { "fr-CA", "en-US" };
        rt::State<ui::Configuration> now{ device };
        rule.SetContent([&] {
            auto& c = *rt::Composition::Current();
            c.Provide(ui::LocalOwner, &owner, [&] {
            c.Provide(ui::LocalWindowInfo, static_cast<const ui::WindowInfo*>(&windowInfo), [&] {
            c.Provide(ui::LocalHapticFeedback, std::static_pointer_cast<ui::HapticFeedback>(haptics), [&] {
            c.Provide(ui::LocalWindow, static_cast<ui::Window*>(&window), [&] {
            c.Provide(ui::LocalFullyDrawnReporter, &reporter, [&] {
            c.Provide(ui::LocalConfiguration, now.Get(), [&] { foundation::Column({}, [&] { content(); }); });
            });
            });
            });
            });
            });
        });
        rule.WaitForIdle();
        const auto click = [&](const char* tag) { rule.OnNodeWithTag(tag).PerformClick(); rule.WaitForIdle(); };
        const auto text = [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().config.text.front(); };
        // Files are read and written on other threads.
        const auto becomes = [&](const char* tag, const string& want) {
            for (int i = 0; i < 2000 && text(tag) != want; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                rule.WaitForIdle();
            }
            CHECK_EQ(text(tag), want);
        };

        // What it is like.
        CHECK_EQ(text("device"), string("1.5 420 800x400 landscape light"));
        CHECK_EQ(text("languages"), string("fr-CA en-US, then ja-JP"));
        device.uiMode = ui::Configuration::kUiModeNightYes;
        device.locales = { "de-DE" };
        now.Set(device);
        rule.WaitForIdle();
        CHECK_EQ(text("device"), string("1.5 420 800x400 landscape dark"));
        CHECK_EQ(text("languages"), string("de-DE, then ja-JP"));
        CHECK_EQ(text("inside"), string("3 px, right to left, 40 px to drag, wide"));
        ui::GlobalKeyboardModifiers().Set({ 0x1000 });
        rule.WaitForIdle();
        CHECK_EQ(text("inside"), string("3 px, right to left, 40 px to drag, wide, ctrl"));
        ui::GlobalKeyboardModifiers().Set({});

        // The clipboard.
        click("copy");
        CHECK_EQ(text("said"), string("hello, a note, plain"));
        click("copy html");
        CHECK_EQ(text("said"), string("<b>hello</b>, hello"));
        click("clear");
        CHECK_EQ(text("said"), string("nothing"));

        // The window's services.
        click("feel");
        CHECK(haptics->felt == std::vector{ ui::HapticFeedbackType::LongPress });
        click("hide bars");
        CHECK(bars.size() == 1 && bars[0].first == ui::Owner::SystemBarsTypes() && !bars[0].second);
        click("show bars");
        CHECK(bars.size() == 2 && bars[1].second);
        click("icons");
        CHECK(icons && icons->first && !icons->second);
        CHECK(style && style->mode == ui::SystemBarStyle::Mode::Dark);
        click("link");
        CHECK_EQ(text("said"), string("opened https://example.com"));
        CHECK(!window.secure);
        click("secure");
        CHECK(window.secure);
        click("secure");
        CHECK(!window.secure);
        CHECK_EQ(drawn, 0);
        click("ready");
        CHECK_EQ(drawn, 1);
        ui::DispatchTrimMemory(40);
        rule.WaitForIdle();
        CHECK_EQ(text("said"), string("trim 40"));

        // The back gesture.
        auto& back = ui::BackDispatcher::Main();
        CHECK_EQ(text("back"), string("still"));
        CHECK(back.Started({ .touchX = 1, .touchY = 2, .progress = 0, .swipeEdge = ui::SwipeEdge::Right }));
        back.Progressed({ .touchX = 9, .touchY = 2, .progress = 0.5f, .swipeEdge = ui::SwipeEdge::Right });
        rule.WaitForIdle();
        CHECK_EQ(text("back"), string("0.5 from the right at 9"));
        back.Cancelled();
        rule.WaitForIdle();
        CHECK_EQ(text("back"), string("still"));
        CHECK_EQ(text("said"), string("stayed"));
        CHECK(back.Completed());
        rule.WaitForIdle();
        CHECK_EQ(text("said"), string("went back"));

        // What draws its own text.
        click("type");
        auto* typing = owner.ActiveTextInput();
        CHECK(typing && typing->Options().keyboardType == ui::KeyboardType::Uri && typing->Options().imeAction == ui::ImeAction::Go);
        if (typing) {
            CHECK(typing->Snapshot().selStart == 0 && typing->Snapshot().selEnd == 0);   // the screen says 4, past the end
            typing->CommitText(u"ab\U0001F600", 1, false);
            rule.WaitForIdle();
            CHECK_EQ(text("typed"), string("ab\U0001F600"));
            CHECK(typing->Snapshot().text == u"ab\U0001F600" && typing->Snapshot().selEnd == 4);
            typing->DeleteSurroundingTextInCodePoints(1, 0);     // the two units of the picture
            CHECK_EQ(text("said"), string("less 2 0"));
            typing->PerformImeAction(ui::ImeAction::Go);
            rule.WaitForIdle();
            CHECK_EQ(text("said"), string("go"));
        }
        click("type");
        CHECK(!owner.ActiveTextInput());

        // Settings: several changes at once; and a file of its own.
        becomes("settings", "0 names");
        click("edit");
        becomes("settings", "4 names, a b, 7 8, saved, 2");
        click("edit");
        becomes("settings", "4 names, a b, 7 8, saved, 3");
        becomes("file", "[]");
        click("file");
        click("file");
        becomes("file", "[xx]");

        // Keys.
        click("key");
        CHECK(keys.empty());
        CHECK_EQ(text("said"), string("made, there, 4 5, gone"));

        // Work: one that waits for its second run, then the one after it, with what the first one gave.
        click("work");
        CHECK_EQ(text("works"), string("2: enqueued blocked"));
        const auto start = [&] {
            CHECK_EQ(jobs.size(), std::size_t(1));
            if (jobs.empty()) return;
            const string id = jobs.begin()->second;
            jobs.clear();
            clock += 60'000;       // past the wait before a retry
            work::StartJob(id);
            rule.WaitForIdle();
        };
        start();
        CHECK_EQ(text("works"), string("2: running at 50 blocked"));
        click("finish");
        CHECK_EQ(text("works"), string("2: enqueued blocked"));
        start();
        click("finish");
        CHECK_EQ(text("works"), string("2: succeeded with cat.png enqueued"));
        CHECK_EQ(text("said"), string("attempt 1, cat, 3, sync"));
        start();
        CHECK_EQ(text("works"), string("2: succeeded with cat.png succeeded with got cat.png"));
        click("periodic");
        CHECK_EQ(text("said"), string("enqueued, updated, cancelled"));

        CHECK_EQ(text("alarms"), string("1: tea 5000 green exact"));
    }
    work::CancelAllWork();
    work::PruneWork();
    rt::Dispatcher::Main().RunPending();
    work::SetWorkHost({});
    alarm::SetAlarmHost({});
    security::SetKeyStoreHost({});
    ui::SetAppDirectories({}, {}, {});
}
