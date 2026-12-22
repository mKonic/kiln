// The screen of WindowScreen.h in kiln++.
#include <kiln/kiln_platform.hpp>

#include <string>
#include <thread>

namespace platform = kpp::platform;

namespace {
    platform::WorkRun g_Waiting;       // one run that waits for a click

    std::string number(double v) { std::string s = std::to_string(v); s.erase(s.find_last_not_of('0') + 1); if (s.back() == '.') s.pop_back(); return s; }
    std::string joined(const std::vector<std::string>& all) { std::string s; for (const auto& a : all) s += (s.empty() ? "" : " ") + a; return s; }
    std::string state(const platform::WorkList& w, int i) {
        switch (w.state(i)) {
            case KILN_WORK_INFO_STATE_ENQUEUED: return "enqueued";
            case KILN_WORK_INFO_STATE_RUNNING: return "running at " + std::to_string(w.progress(i).number("percent"));
            case KILN_WORK_INFO_STATE_SUCCEEDED: return "succeeded with " + w.output(i).text("file").value_or("nothing");
            case KILN_WORK_INFO_STATE_BLOCKED: return "blocked";
            default: return "ended";
        }
    }
}

void kpp_window_screen() {
    const auto said = kpp::remember_state(std::string());
    const auto say = [=](std::string s) { said.set(std::move(s)); };
    const auto button = [](const char* name, auto on_click) { kpp::text(name, kpp::Key(name)).test_tag(name).on_click(on_click); };
    kpp::text(said.get()).test_tag("said");

    kpp::column().content([=] {
        const auto d = platform::current_device();
        kpp::text(number(d.font_scale()) + " " + std::to_string(d.density_dpi()) + " " + std::to_string(d.width_dp()) + "x" + std::to_string(d.height_dp()) +
                  (d.is_landscape() ? " landscape" : " portrait") + (d.is_dark() ? " dark" : " light")).test_tag("device");
        const std::string outside = joined(platform::current_locales());
        platform::with_locales({ "ja-JP" }).content([=] { kpp::text(outside + ", then " + joined(platform::current_locales())).test_tag("languages"); });
        platform::with_density().density(kpp::Density().density(3)).content([] {
            platform::with_layout_direction(KILN_LAYOUT_DIRECTION_RTL).content([] {
                platform::with_touch_settings().settings(platform::ViewConfiguration().touch_slop(40)).content([] {
                    kpp::text(number(platform::current_density().density) + " px, " + (platform::current_layout_direction() == KILN_LAYOUT_DIRECTION_RTL ? "right to left" : "left to right") +
                              ", " + number(platform::current_touch_settings().touch_slop) + " px to drag, " +
                              (platform::current_surroundings().window_width() > 100 && platform::is_window_focused() && platform::window_size().width > 0 ? "wide" : "narrow") + (platform::keys_held().has_ctrl() ? ", ctrl" : "")).test_tag("inside");
                });
            });
        });
    });

    kpp::column().content([=] {
        const auto screen = platform::remember_screen();
        button("copy", [=] {
            screen.copy("hello", "a note");
            const auto clip = screen.paste();
            say(clip.text().value_or("") + ", " + clip.label() + (screen.can_paste() && clip.has("text/plain") ? ", plain" : ""));
        });
        button("copy html", [=] { screen.copy_html("<b>hello</b>", "hello"); say(screen.paste().html().value_or("") + ", " + screen.paste().text().value_or("")); });
        button("clear", [=] { screen.clear_clipboard(); say(screen.paste() || screen.can_paste() ? "something" : "nothing"); });
        button("feel", [=] { screen.feel(KILN_HAPTIC_FEEDBACK_TYPE_LONG_PRESS); });
        button("hide bars", [=] { screen.hide_system_bars(); });
        button("show bars", [=] { screen.show_system_bars(); });
        button("icons", [=] {
            screen.set_system_bar_icons(true, false);
            const auto dark = [] { return platform::SystemBarStyle().mode(KILN_SYSTEM_BAR_STYLE_MODE_DARK); };
            screen.style_system_bars(dark(), dark());
        });
    });
    kpp::column().content([=] {
        platform::with_links_opened_by([=](const char* uri) { say(std::string("opened ") + uri); }).content([=] {
            const auto screen = platform::remember_screen();
            button("link", [=] { screen.open_uri("https://example.com"); });
        });
        const auto secure = kpp::remember_state(false);
        platform::secure_window(secure.get());
        button("secure", [=] { secure.toggle(); });
        const auto ready = kpp::remember_state(false);
        platform::report_drawn_when([=] { return ready.get(); });
        button("ready", [=] { ready.set(true); });
        platform::on_trim_memory([=](int32_t level) { say("trim " + std::to_string(level)); });

        const auto typed = kpp::remember_state(std::string());
        const auto typing = platform::remember_typed_input(platform::TypedInputOptions().keyboard(KILN_KEYBOARD_TYPE_URI).action(KILN_IME_ACTION_GO)
            .on_text([=](const char* text, int32_t) { typed.set(typed.get() + text); })
            .on_delete([=](int32_t before, int32_t after) { say("less " + std::to_string(before) + " " + std::to_string(after)); })
            .on_action([=](kiln_ime_action a) { say(a == KILN_IME_ACTION_GO ? "go" : "other"); }));
        typing.set_text(typed.get(), 4, 4);
        kpp::text(typed.get()).test_tag("typed");
        button("type", [=] { typing.is_active() ? typing.stop() : typing.start(); });

        const auto back = platform::remember_back_gesture(platform::BackGestureOptions().on_back([=] { say("went back"); }).on_cancelled([=] { say("stayed"); })
            .current(platform::Place().title("Note")).before({ platform::Place().title("Notes") }));
        kpp::text(back.in_progress() ? number(back.progress()) + (back.edge() == KILN_SWIPE_EDGE_RIGHT ? " from the right at " : " from the left at ") + number(back.touch().x) : "still").test_tag("back");
    });

    kpp::column().content([=] {
        const auto saved = kpp::remember_state(false);
        const auto settings = platform::open_settings("window-kpp");
        std::string s = std::to_string(settings.names().size()) + " names";
        if (settings.has("tags")) {
            s += ", " + joined(settings.texts("tags")) + ",";
            for (const uint8_t b : settings.bytes("bytes")) s += " " + std::to_string(b);
            if (saved.get()) s += ", saved";
            s += ", " + std::to_string(kpp::Preferences("window-kpp").get("count", 0));
        }
        kpp::text(settings.is_loaded() ? s : "not read").test_tag("settings");
        button("edit", [=] {
            settings.edit([](platform::SettingsChanges c) {
                c.set_texts("tags", { "b", "a", "b" });
                c.set_bytes("bytes", { 7, 8 });
                c.set_number("count", c.number("count", 1) + 1);
                c.set_text("name", c.text("name").value_or("Ada"));
                c.set_flag("gone", true);
                c.remove("gone");
            }, [=](bool ok) { saved.set(ok); });
        });
        const auto file = platform::open_stored_text("window-kpp.json", "[]");
        kpp::text(file.text()).test_tag("file").on_click([=] { file.update([](const char* now) { const std::string t = now; return t.substr(0, t.size() - 1) + "x]"; }); });
        button("key", [=] {
            std::string k = platform::make_key("notes", platform::KeyGenSpec().algorithm(KILN_KEY_GEN_SPEC_ALGORITHM_EC)) ? "made" : "refused";
            k += platform::has_key("notes") ? ", there," : ", not there,";
            for (const uint8_t b : platform::public_key("notes")) k += " " + std::to_string(b);
            platform::delete_key("notes");
            say(k + (platform::has_key("notes") ? ", there" : ", gone"));
        });
    });

    kpp::column().content([=] {
        const auto works = kpp::remember_state(std::string());
        platform::on_work(platform::WorkFilter().tags({ "sync" }), [=](platform::WorkList w) {
            std::string s = std::to_string(w.count()) + ":";
            for (int i = 0; i < w.count(); ++i) s += " " + state(w, i);
            works.set(s);
        });
        kpp::text(works.get()).test_tag("works");
        button("work", [=] {
            platform::register_work("window fetch", [=](platform::WorkRun run) {
                run.set_progress({ platform::Extra().name("percent").number(50) });
                g_Waiting = run;
            });
            platform::register_work("window show", [](platform::WorkRun run) {
                run.finish(KILN_RESULT_KIND_SUCCESS, { platform::Extra().name("file").text("got " + run.input().text("file").value_or("nothing")) });
            });
            platform::begin_work({ platform::Work().worker("window fetch").tags({ "sync" }).input({ platform::Extra().name("what").text("cat"), platform::Extra().name("times").number(3) }) }, "window")
                .then({ platform::Work().worker("window show").tags({ "sync" }) }).enqueue();
        });
        button("finish", [=] {
            const auto run = g_Waiting;
            say("attempt " + std::to_string(run.attempt()) + ", " + run.input().text("what").value_or("") + ", " + std::to_string(run.input().number("times")) + ", " + joined(run.tags()));
            if (run.attempt() == 0) std::thread([=] { run.finish(KILN_RESULT_KIND_RETRY); }).join();      // from any thread
            else run.finish(KILN_RESULT_KIND_SUCCESS, { platform::Extra().name("file").text("cat.png") });
        });
        button("periodic", [=] {
            const std::string id = platform::start_work(platform::Work().worker("window show").repeat_interval_millis(3'600'000), "window hourly");
            const auto find = [&] { return platform::find_work(platform::WorkFilter().ids({ id })); };
            std::string s = find().state(0) == KILN_WORK_INFO_STATE_ENQUEUED ? "enqueued" : "not there";
            s += platform::update_work(id, platform::Work().worker("window fetch").repeat_interval_millis(7'200'000)) == KILN_UPDATE_RESULT_APPLIED_IMMEDIATELY ? ", updated" : ", not updated";
            platform::cancel_work_by_id(id);
            say(s + (find().state(0) == KILN_WORK_INFO_STATE_CANCELLED ? ", cancelled" : ", still there"));
        });
        const auto alarms = platform::pending_alarms();
        kpp::text(std::to_string(alarms.count()) + ": " + alarms.name(0) + " " + std::to_string(alarms.time_millis(0)) + " " + alarms.payload(0) + (alarms.is_exact(0) ? " exact" : "")).test_tag("alarms");
    });
}
