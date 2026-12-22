// One screen, written in kiln++ (KilnppSystem.cpp) and in Rust (rust/src/system.rs), that must do the same in
// both: works whose outputs are merged by the app, what a browser tells and can be told, a database made from
// bytes and opened at the second try, and screens that come and go by where from and where to.
#pragma once

#include "PlatformScreen.h"
#include "kiln/sqlite/Database.h"
#include "kiln/work/Work.h"

#include <fstream>

inline void CheckSystemScreen(void (*content)(const char* folder)) {
    using std::string;
    using namespace kiln;
    std::map<int, string> jobs;
    std::map<string, work::WorkRequest> asked;
    std::int64_t clock = 1'000'000;
    work::SetWorkHost({ .schedule = [&](const work::WorkSpec& s, std::int64_t) { jobs[work::JobId(s.id)] = s.id; asked[s.request.worker] = s.request; },
                        .cancel = [&](int id) { jobs.erase(id); }, .finished = [](int, bool) {}, .now = [&] { return clock; } });
    std::vector<std::pair<string, ui::Bundle>> calls;
    ui::SetCustomTabsHost({ .bind = [](const string&, bool) { return 9; }, .unbind = [](int) {},
                            .packageName = [](const auto& packages, bool ignoreDefault) { return std::optional<string>(ignoreDefault && !packages.empty() ? packages.front() : "com.browser"); },
                            .packageHasCategory = [](const string& p, const string&) { return p == "com.browser"; },
                            .warmup = [](int, std::int64_t) { return true; }, .newSession = [](int, std::optional<int>) { return 42; },
                            .extraCommand = [](int, const string& name, const ui::Bundle& b) -> std::optional<ui::Bundle> {
                                if (name != "count") return std::nullopt;
                                ui::Bundle inside, r;
                                inside.Put("word", *b.GetString("word"));
                                r.Put("letters", std::int32_t(b.GetString("word")->size()));
                                r.Put("of", ui::BundleNested{ std::make_shared<ui::Bundle>(inside) });
                                return r;
                            },
                            .sessionCall = [&](int, const string& method, const ui::Bundle& b) { calls.emplace_back(method, b); ui::Bundle r; r.Put("result", true); return r; } });

    const auto folder = std::filesystem::temp_directory_path() / ("kiln_system_" + std::to_string(getpid()));
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "later") << "a file where a folder has to be";
    {
        auto seed = sqlite::Database::Open({ .path = (folder / "seed.db").string(), .version = 1, .onCreate = [](sqlite::Connection& c) {
            c.Execute("CREATE TABLE word (text TEXT NOT NULL)");
            c.Execute("INSERT INTO word VALUES ('from bytes')");
        }, .journalMode = sqlite::JournalMode::Truncate });
        seed->WriteBlocking([](sqlite::Connection&) {});
    }
    {
        kiln::test::ComposeUiTest rule;
        const string at = folder.string();
        rule.SetContent([content, at] { content(at.c_str()); });
        rule.WaitForIdle();
        const auto text = [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().config.text.front(); };
        const auto click = [&](const char* tag) { rule.OnNodeWithTag(tag).PerformClick(); rule.WaitForIdle(); };
        const auto becomes = [&](const char* tag, const string& expected) {
            for (int i = 0; i < 400 && text(tag) != expected; ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(5)); rule.WaitForIdle(); }
            CHECK_EQ(text(tag), expected);
        };

        // Two chains that meet; the app adds up what they gave.
        click("work");
        CHECK_EQ(jobs.size(), std::size_t(2));
        CHECK(asked["one"].backoffForSystemInterruptions && asked["one"].constraints.contentTriggerUpdateDelayMillis == 5 && asked["one"].constraints.contentTriggerMaxDelayMillis == 50);
        CHECK(asked["one"].constraints.contentUriTriggers == (std::vector<work::Constraints::ContentUriTrigger>{ { "content://all", true }, { "content://only", false } }));
        for (int i = 0; i < 4 && !jobs.empty(); ++i) {
            const string id = jobs.begin()->second;
            jobs.erase(jobs.begin());
            work::StartJob(id, { { "content://only" }, { "only" } });
            rule.WaitForIdle();
        }
        CHECK_EQ(text("said"), string("sum 7 of 2, from only, worker add, once"));
        click("find work");
        CHECK_EQ(text("said"), string("3 done, 1 runs add, needs charging true"));
        click("next time");
        CHECK_EQ(text("said"), string("every 3600000, changed 1 times, cancelled never"));
        CHECK_EQ(asked["hourly"].nextScheduleTimeOverride.value_or(0), std::int64_t(9'000'000));

        // The browser.
        click("which browser");
        CHECK_EQ(text("said"), string("com.browser, else org.other; true true true, false"));
        ui::DispatchCustomTabsConnection(9, true);
        rule.WaitForIdle();
        const auto tell = [&](const char* name, ui::Bundle b) { ui::DispatchCustomTabsCallback(42, name, b); rule.WaitForIdle(); };
        tell("onWarmupCompleted", {});
        CHECK_EQ(text("said"), string("warm"));
        ui::Bundle place;
        for (const auto& [k, v] : { std::pair{ "left", 1 }, { "top", 2 }, { "right", 3 }, { "bottom", 4 }, { "state", 5 } }) place.Put(k, std::int32_t(v));
        tell("onActivityLayout", place);
        CHECK_EQ(text("said"), string("at 1 2 3 4, 5"));
        ui::Bundle own, args;
        own.Put("speed", std::int32_t(9));
        args.Put("name", string("fast"));
        args.Put("extras", ui::BundleNested{ std::make_shared<ui::Bundle>(own) });
        tell("extraCallback", args);
        CHECK_EQ(text("said"), string("fast: speed 9"));
        click("tell browser");
        CHECK_EQ(text("said"), string("5 letters of hello in com.browser"));
        CHECK(calls.size() == 4);

        // The database.
        click("database");
        becomes("words", "from bytes prepared, opened at the second try");

        // The screens.
        CHECK_EQ(text("way"), string(""));
        click("note");
        CHECK_EQ(text("way"), string("in home>note/{id};"));
        CHECK_EQ(text("where"), string("note 7"));
        click("back");
        CHECK_EQ(text("way"), string("in home>note/{id};out note/{id}>home;"));
        click("link");
        CHECK_EQ(text("where"), string("shared"));
    }
    work::CancelAllWork();
    work::PruneWork();
    rt::Dispatcher::Main().RunPending();
    work::SetWorkHost({});
    ui::SetCustomTabsHost({});
    std::filesystem::remove_all(folder);
}
