// The screen of SystemScreen.h in kiln++.
#include <kiln/kiln_nav.hpp>
#include <kiln/kiln_platform.hpp>
#include <kiln/kilnpp.hpp>
#include <kiln/kilnpp_db.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace platform = kpp::platform;
namespace nav = kpp::nav;
namespace db = kpp::db;

namespace {
    template<typename F> void button(const char* name, F on_click) { kpp::text(name, kpp::Key(name)).test_tag(name).on_click(on_click); }
    using Say = kpp::State<std::string>;
    platform::Extra number(const char* name, int64_t n) { return platform::Extra().name(name).long_number(n); }
    std::string yes(bool v) { return v ? "true" : "false"; }

    void works(Say said) {
        button("work", [=] {
            platform::register_work("one", [](platform::WorkRun run) { run.finish(KILN_RESULT_KIND_SUCCESS, { number("n", 3), platform::Extra().name("changed").text(run.changed_authorities().front()) }); });
            platform::register_work("two", [](platform::WorkRun run) { run.finish(KILN_RESULT_KIND_SUCCESS, { number("n", 4) }); });
            platform::register_work("add", [=](platform::WorkRun run) {
                const auto in = run.input();
                said.set("sum " + std::to_string(in.number("sum")) + " of " + std::to_string(in.number("inputs")) + ", from " + in.text("changed").value_or("nothing") + ", worker " + run.worker()
                         + (run.is_repeated() ? ", repeated" : ", once"));
                run.finish(KILN_RESULT_KIND_SUCCESS);
            });
            platform::register_work_merger("sum", [](platform::WorkInputs inputs) {
                int64_t sum = 0;
                std::string changed;
                for (int i = 0; i < inputs.count(); ++i) {
                    for (const auto n : inputs.at(i).numbers("n")) sum += n;
                    for (const auto& c : inputs.at(i).texts("changed")) changed = c;
                }
                inputs.give({ number("sum", sum), number("inputs", inputs.count()), platform::Extra().name("changed").text(changed) });
            });
            const auto one = platform::begin_work({ platform::Work().worker("one").tags({ "sum" }).content_uris({ "content://all" }).only_content_uris({ "content://only" })
                                                        .content_update_delay_millis(5).content_max_delay_millis(50).backoff_when_stopped(true) });
            one.with(platform::begin_work({ platform::Work().worker("two").tags({ "sum" }) }))
                .then({ platform::Work().worker("add").tags({ "sum" }).merger("sum").requires_charging(true) }).enqueue();
        });
        button("find work", [=] {
            const auto done = platform::find_work(platform::WorkFilter().tags({ "sum" }).states({ KILN_WORK_INFO_STATE_SUCCEEDED }));
            int adding = 0;
            bool charging = false;
            for (int i = 0; i < done.count(); ++i)
                if (done.worker(i) == "add") {
                    ++adding;
                    charging = done.requirements(i).requires_charging;
                }
            said.set(std::to_string(done.count()) + " done, " + std::to_string(adding) + " runs add, needs charging " + yes(charging));
        });
        button("next time", [=] {
            const auto hourly = platform::Work().worker("hourly").repeat_interval_millis(3'600'000);
            const auto id = platform::start_work(hourly, "system hourly");
            platform::update_work(id, platform::Work().worker("hourly").repeat_interval_millis(3'600'000).next_time_millis(9'000'000));
            const auto w = platform::find_work(platform::WorkFilter().ids({ id }));
            said.set("every " + std::to_string(w.repeat_interval_millis(0)) + ", changed " + std::to_string(w.generation(0)) + " times, cancelled "
                     + (platform::last_work_cancel_millis() ? "before" : "never"));
        });
    }

    void browser(Say said) {
        button("which browser", [=] {
            said.set(platform::browser_package().value_or("none") + ", else " + platform::browser_package({ "org.other" }, true).value_or("none") + "; " + yes(platform::browser_has_private_tabs("com.browser"))
                     + " " + yes(platform::browser_has_network_choice("com.browser")) + " " + yes(platform::browser_has_sign_in_tabs("com.browser")) + ", " + yes(platform::browser_has_sign_in_tabs("org.other")));
        });
        const auto session = platform::remember_browser_session(platform::BrowserEvents()
            .on_warmed_up([=] { said.set("warm"); })
            .on_placed([=](const kiln_platform_browser_tab_place* p) {
                said.set("at " + std::to_string(p->left) + " " + std::to_string(p->top) + " " + std::to_string(p->right) + " " + std::to_string(p->bottom) + ", " + std::to_string(p->state));
            })
            .on_other([=](const char* name, platform::ExtraValues values) {
                std::string s = std::string(name) + ":";
                for (const auto& n : values.names()) s += " " + n + " " + std::to_string(values.number(n));
                said.set(s);
            }));
        button("tell browser", [=] {
            session.may_open_one_of({ "https://a.example", "https://b.example" });
            session.set_toolbar_item(3, platform::CustomTabIcon().drawable("star"), "Star");
            session.set_swipe_up_link("app://more");
            session.give_file("content://picture");
            const auto answer = session.command("count", { platform::Extra().name("word").text("hello") });
            said.set(std::to_string(answer.number("letters")) + " letters of " + answer.inside("of").text("word").value_or("nothing") + " in " + session.package().value_or("none"));
        });
    }

    void database(const std::string& folder) {
        const auto words = kpp::remember_state(std::string());
        kpp::text(words.get()).test_tag("words");
        button("database", [=] {
            const auto log = std::make_shared<std::string>();
            const auto read = [=](const db::Options& options, auto then) {
                const auto opened = db::open(options);
                db::read(opened, [](db::Connection c) { return db::rows(db::prepare(c, "SELECT text FROM word"), [](db::Statement r) { return r.get_text(0); }); },
                         [=](db::Result<std::vector<std::string>> r) {
                             db::Database(opened).close();
                             then(r ? r->front() : r.error);
                         });
            };
            read(db::Options().path(folder + "/words.db")
                .create_from_bytes([=](db::FileBytes file) {
                    std::ifstream in(folder + "/seed.db", std::ios::binary);
                    file.append(std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {}));
                })
                .on_open_prepackaged([=](db::Connection) { *log = " prepared, "; }), [=](std::string first) {
                read(db::Options().path(folder + "/later/words.db")
                    .on_create([](db::Connection c) { c.execute("CREATE TABLE word (text TEXT)"); c.execute("INSERT INTO word VALUES ('opened')"); })
                    .on_open_failed([=](const char*) {
                        std::filesystem::remove(folder + "/later");
                        *log += "%at the second try";
                        return std::filesystem::create_directories(folder + "/later");
                    }), [=](std::string second) { words.set(first + log->substr(0, log->find('%')) + second + " " + log->substr(log->find('%') + 1)); });
            });
        });
    }

    void screens() {
        const auto way = kpp::remember_state(std::string());
        kpp::text(way.get()).test_tag("way");
        const auto c = nav::remember_controller();
        const auto told = [=](const char* what, const kiln_nav_change* change) {
            const auto one = std::string(what) + " " + change->from + ">" + change->to + ";";       // asked for more than once
            if (std::string_view(change->from) != change->to && !way.get().ends_with(one)) way.set(way.get() + one);
        };
        button("note", [=] { c.navigate("note/7"); });
        button("back", [=] { c.pop_back_stack(); });
        button("link", [=] { c.handle_link(nav::DeepLink().action("share").mime_type("image/png")); });
        nav::host(c, "home", [=](nav::Graph g) {
            g.composable("home", [](nav::Entry) { kpp::text("home").test_tag("where"); });
            g.composable("note/{id}", [](nav::Entry e) { kpp::text("note " + e.get_text("id")).test_tag("where"); }, nav::DestinationOptions()
                .choose_enter([=](const kiln_nav_change* change) { told("in", change); return kpp::fade_in(); })
                .choose_exit([=](const kiln_nav_change* change) { told("out", change); return kpp::fade_out(); }));
            g.composable("shared", [](nav::Entry) { kpp::text("shared").test_tag("where"); }, nav::DestinationOptions().links({ nav::DeepLink().action("share").mime_type("image/*") }));
        });
    }
}

void kpp_system_screen(const char* folder) {
    const auto said = kpp::remember_state(std::string());
    kpp::column().content([=, at = std::string(folder)] {
        kpp::text(said.get()).test_tag("said");
        works(said);
        browser(said);
        database(at);
        screens();
    });
}
