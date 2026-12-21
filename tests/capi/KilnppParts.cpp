// Navigation, the database, paging, constraint layouts and view models in kiln++
// (CApiPartsTests.cpp composes and checks them).
#include <kiln/kiln_constraint.hpp>
#include <kiln/kiln_nav.hpp>
#include <kiln/kilnpp_db.hpp>
#include <kiln/kilnpp_paging.hpp>

#include <string>
#include <vector>

namespace nav = kpp::nav;
namespace db = kpp::db;
namespace paging = kpp::paging;
namespace constraint = kpp::constraint;

namespace {
    void Tagged(const std::string& tag) { kpp::spacer().size(10).test_tag(tag); }
    struct Counter {
        explicit Counter(int at) : value(at) { ++live; }
        Counter(Counter&& o) noexcept : value(o.value) { ++live; }
        ~Counter() { --live; }
        int value;
        static inline int live = 0;
    };
}

nav::Controller kpp_nav;
int kpp_live_counters() { return Counter::live; }
void kpp_parts_navigation() {
    kpp_nav = nav::remember_controller();
    nav::host(kpp_nav, "home", [](nav::Graph g) {
        g.composable("home", [](nav::Entry e) { Tagged("khome " + e.result("picked").value_or("-")); });
        g.composable("note/{id}", [](nav::Entry e) {
            auto counter = kpp::view_model<Counter>("counter", [](kpp::SavedTexts) { return Counter(5); });
            Tagged("knote " + std::to_string(e.get_long("id")) + " " + std::to_string(counter->value));
        }, nav::DestinationOptions().arguments({ nav::Argument().name("id").type(KILN_NAV_TYPE_LONG) }));
    });
}

db::Database kpp_db;
std::string kpp_db_log;
void kpp_parts_open() {
    kpp_db = db::open(db::Options().on_create([](db::Connection c) { c.execute("CREATE TABLE note (id INTEGER PRIMARY KEY, title TEXT, stars REAL)"); }));
}
void kpp_parts_insert(const std::string& title, bool fail) {
    db::write(kpp_db, [=](db::Connection c) {
        db::prepare(c, "INSERT INTO note (title, stars) VALUES (?, ?)", title, 4.5).step();
        if (fail) c.execute("INSERT INTO nowhere VALUES (1)");
        return c.last_insert_row_id();
    }, [](db::Result<int64_t> r) { kpp_db_log += r ? "row " + std::to_string(*r) + ";" : "failed;"; });
}
void kpp_parts_query() {
    auto titles = db::remember_query<std::vector<std::string>>(kpp_db, { "note" }, [](db::Connection c) {
        return db::rows(db::prepare(c, "SELECT title FROM note WHERE stars > ? ORDER BY id", 1), [](db::Statement row) { return row.get_text(0); });
    });
    std::string all = "ktitles";
    if (titles) for (const auto& t : *titles) all += " " + t;
    Tagged(all);
}

void kpp_parts_paging() {
    auto words = paging::remember_list<std::string>(paging::Config().page_size(3).initial_load_size(3), [](paging::Page<std::string> page) {
        const int n = page.key() ? std::stoi(*page.key()) : 0;
        std::vector<std::string> items;
        for (int i = 0; i < 3; i++) items.push_back("w" + std::to_string(n * 3 + i));
        page.finish(std::move(items), {}, n < 2 ? std::optional(std::to_string(n + 1)) : std::nullopt);
    });
    std::string all = "kwords";
    for (int i = 0; i < words.count(); i++)
        if (auto w = words.get(i)) all += " " + *w;
    Tagged(all);
    if (words.status(KILN_LOAD_TYPE_APPEND) == KILN_PAGING_STATUS_ENDED) Tagged("kend");
}

void kpp_parts_constraint() {
    auto set = constraint::remember_set([](constraint::Scope c) {
        c.constrain("a", [](constraint::Item i) { i.center_in("parent"); });
    }, kpp::Key(0));
    kpp::column().content([=] {
        constraint::layout(set).size(100).content([] { kpp::spacer().layout_id("a").size(20).test_tag("kca"); });
    });
}
void kpp_parts_navigate(const char* route) { kpp_nav.navigate(route); }
void kpp_parts_back(const char* result) { kpp_nav.set_result("picked", result); kpp_nav.pop_back_stack(); }
void kpp_parts_close() { kpp_db.close(); }
