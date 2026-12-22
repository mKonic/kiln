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
        // Never smaller than what it holds, and never larger.
        c.constrain("b", [](constraint::Item i) { i.width(constraint::Size().kind(KILN_CONSTRAINT_SIZE_KIND_PERCENT).value(0.1f).min_wrap_content(true)); });
        c.constrain("c", [](constraint::Item i) {
            i.center_horizontally("parent");
            i.width(constraint::Size().kind(KILN_CONSTRAINT_SIZE_KIND_FILL_TO_CONSTRAINTS).max_wrap_content(true));
        });
    }, kpp::Key(0));
    kpp::column().content([=] {
        constraint::layout(set).size(100).content([] {
            for (const char* id : { "a", "b", "c" }) kpp::spacer().layout_id(id).size(20).test_tag(std::string("kc") + id);
        });
    });
}
void kpp_parts_navigate(const char* route) { kpp_nav.navigate(route); }
void kpp_parts_back(const char* result) { kpp_nav.set_result("picked", result); kpp_nav.pop_back_stack(); }
void kpp_parts_close() { kpp_db.close(); }

// The screen of LanguageScreen.h.
void kpp_language_screen() {
    kpp::column().size(300, 700).content([] {
        kpp::spacer().size(10, 1).test_tag("ten");
        auto layout = kpp::remember_state("");
        const auto rich = kpp::TextBuilder().text("Read the ").link("https://example.com", "guide").text(", ")
            .styled(kpp::TextStyle().bold().text_background(0x1FFFFFF00), [](kpp::TextBuilder& b) { b.text("now"); })
            .text(" ").inline_content("star", "*").build();
        kpp::text(rich).font_size(12).single_line().test_tag("rich")
            .inline_content("star", 12, 12, [](const char*) { kpp::spacer().size(12, 12).test_tag("star"); })
            .on_text_layout([=](kpp::TextLayout l) { layout.set(std::to_string(l.line_count()) + " line, " + std::to_string(l.line_end(0)) + " long"); });
        kpp::text(layout.get()).test_tag("lines");

        const uint32_t pixels[] = { 0xFFFF0000, 0xFF00FF00 };
        const auto picture = kpp::images::from_pixels(2, 1, pixels);
        kpp::image(picture).size(30, 15).scale_to(KILN_CONTENT_SCALE_FILL_BOUNDS).test_tag("picture");
        const kiln_int_size size = kpp::images::size(picture);
        kpp::text(std::to_string(size.width) + "x" + std::to_string(size.height)).test_tag("picture size");

        const auto insets = kpp::insets::fixed(10, 0, 5, 0);
        kpp::spacer().test_tag("inset").window_insets_padding(insets);
        kpp::spacer().test_tag("cut").window_insets_padding(kpp::insets::exclude(insets, kpp::insets::only(insets, KILN_SIDES_LEFT)));

        auto drawn = kpp::remember_state("");
        kpp::canvas([=](kpp::DrawScope d) {
            const kiln_size s = d.size();
            drawn.set(std::to_string(int(s.width / d.density())) + "x" + std::to_string(int(s.height / d.density())));
            d.draw_image(picture, 1, 1, 0.5f);
            kpp::Path p;
            p.arc_to({ 0, 0, 10, 10 }, 0, 90, true).add_round_rect({ 0, 0, 9, 9 }, 2);
            d.draw_path(p, 0x1FF0000FF, kpp::stroke(2));
        }).size(40, 20).clip(kpp::shapes::cut(1, 2, 3, 4));
        kpp::text(drawn.get()).test_tag("drawn");

        // Twice as wide as what is in it.
        auto asked = kpp::remember_state("");
        kpp::layout([=](kpp::MeasureScope s, kiln_measurable* const* children, size_t, kiln_int_constraints c) {
            const kpp::Measurable child = children[0];
            asked.set("asked " + std::to_string(int(float(child.max_intrinsic_width(c.max_height)) / s.density())));
            const kpp::Placeable p = child.measure(c);
            return s.layout(p.width() * 2, p.height(), [=](kpp::PlacementScope at) { at.place_relative(p, 0, 0); });
        }).test_tag("own layout").content([] { kpp::spacer().size(10, 4).test_tag("in it"); });
        kpp::text(asked.get()).test_tag("intrinsic");

        const auto list = kpp::remember_lazy_list_state(50);
        const auto pages = kpp::remember_pager_state(1, [] { return 3; });
        kpp::lazy_column([](kpp::LazyScope s) { s.items(1000, [](int32_t i) { kpp::text("Row " + std::to_string(i)).height(20); }); }).state(list).size(100, 60);
        const auto bar = kpp::Scrollable(list).indicator();
        kpp::text(bar && bar->scroll_offset() > 0 && bar->viewport_size() > 0 ? "scrolled" : "not").test_tag("bar");
        kpp::horizontal_pager(pages, [](int32_t i) { kpp::text("Page " + std::to_string(i)); }).size(100, 20).gap(4);
        kpp::lazy_grid(kpp::Cells::fixed(2), [](kpp::LazyGridScope s) {
            s.sticky_header("top", [](int32_t) { kpp::text("Stays"); });
            s.item("one", [] { kpp::text("One"); });
        }).state(kpp::remember_lazy_grid_state()).size(100, 40);
        kpp::text("list " + std::to_string(list.first_visible_item_index()) + ", page " + std::to_string(pages.current_page())).test_tag("at");

        auto wide = kpp::remember_state(false);
        kpp::spacer().size(kpp::animate_dp(wide.get() ? 40.f : 20.f, kpp::tween(100)), 5).test_tag("grows");
        kpp::text("Go").test_tag("go").on_click([=] {
            list.scroll_to_item(500);
            pages.animate_scroll_to_page(2);
            wide.set(true);
        });
    });
}
