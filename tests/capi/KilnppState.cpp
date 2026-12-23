// The screen of StateScreen.h in kiln++.
#include <kiln/kilnpp.hpp>

#include <string>
#include <thread>
#include <vector>

namespace {
    struct Theme {
        std::string name;
        int size;
        bool operator==(const Theme&) const = default;
    };
    struct Point {
        int x, y;
        bool operator==(const Point&) const = default;
    };
    const kpp::Local<Theme> theme(Theme{ "plain", 1 });

    // How often the content around it ran.
    int runs(kpp::Key key = {}) { return ++kpp::remember<int>([] { return 0; }, {}, key); }
}

void kpp_state_screen() {
    static const auto app = kpp::state_for_app(0);
    const auto list = kpp::remember_state(std::vector<int>{});
    const auto heard = kpp::remember_state(std::string());
    const auto style = kpp::remember_state(Theme{ "fancy", 2 });
    const auto second = kpp::remember_state(false);
    const auto tab = kpp::remember_state(false);
    const auto many = kpp::remember_derived([=] { return std::string(list.get().size() > 2 ? "many" : "few"); });
    kpp::on_change([=] { return list.get().size(); }, [=](size_t n) { heard.set(heard.get() + (heard.get().empty() ? "" : " ") + std::to_string(n)); });
    kpp::column().content([=] {
        kpp::row().content([=] {
            std::string all = std::to_string(list.get().size()) + ":";
            for (const int i : list.get()) all += " " + std::to_string(i);
            kpp::text(all).test_tag("list");
        });
        kpp::row().content([=] { kpp::text(many.get() + ", run " + std::to_string(runs())).test_tag("many"); });
        kpp::row().content([=] { kpp::text(heard.get()).test_tag("heard"); });
        kpp::text("add").test_tag("add").on_click([=] { list.update([](auto& l) { l.push_back(int(l.size()) + 1); }); });

        kpp::text(theme.current().name + " " + std::to_string(theme.current().size)).test_tag("outside");
        kpp::text("same theme").test_tag("same theme").on_click([=] { style.update([](Theme&) {}); });
        kpp::text("other theme").test_tag("other theme").on_click([=] { style.set({ "fancy", 3 }); });
    });
    kpp::row().content([=] {
        theme.provide(style.get(), [] {
            kpp::row().content([] {
                const Theme& t = theme.current();
                kpp::text(t.name + " " + std::to_string(t.size)).test_tag("inside");
            });
        });
    });

    const auto shown = kpp::remember_state(false);
    kpp::column().content([=] {
        kpp::text("show").test_tag("show").on_click([=] { shown.toggle(); });
        kpp::text("made " + std::to_string(runs())).test_tag("settings");
        const auto styled = kpp::Modifier().test_tag("styled").width(37).clip(kpp::shapes::rounded(4));
        kpp::row().content([=] { if (shown.get()) kpp::stack().modifier(styled).content([] { kpp::text("styled"); }); });
    });

    const auto movable = kpp::remember_movable_content([=] {
        const auto count = kpp::remember_state(0);
        kpp::text(std::to_string(count.get()) + (second.get() ? " in the second" : " in the first")).test_tag("moved").on_click([=] { count.set(count.get() + 1); });
    });
    kpp::text("move").test_tag("move").on_click([=] { second.toggle(); });
    kpp::row().content([=] { if (!second.get()) movable.show(); });
    kpp::column().content([=] { if (second.get()) movable.show(); });

    const auto tabs = kpp::remember_saved_sections();
    kpp::text("tab").test_tag("tab").on_click([=] { tab.toggle(); });
    const std::string name = tab.get() ? "b" : "a";
    tabs.section(name, [=] {
        const auto count = kpp::remember_saveable(0);
        kpp::text(name + " " + std::to_string(count.get())).test_tag("count").on_click([=] { count.set(count.get() + 1); });
    });

    const auto point = kpp::remember_saveable(Point{ 1, 2 }, [](const Point& p) { return std::to_string(p.x) + " " + std::to_string(p.y); },
        [](const std::string& s) { return std::optional(Point{ std::stoi(s), std::stoi(s.substr(s.find(' '))) }); });
    kpp::text(std::to_string(point.get().x) + ", " + std::to_string(point.get().y)).test_tag("point").on_click([=] { point.update([](Point& p) { p.x = 4; }); });
    kpp::text(std::to_string(app.get())).test_tag("app").on_click([=] { app.set(app.get() + 1); });

    const auto worked = kpp::remember_state(std::string("nothing"));
    kpp::row().content([=] { kpp::text("at first " + kpp::untracked([=] { return worked.get(); })).test_tag("at first"); });
    kpp::row().content([=] { kpp::text(worked.get()).test_tag("worked"); });
    kpp::text("work").test_tag("work").on_click([=] {
        const auto main = std::this_thread::get_id();
        kpp::background_stop(kpp::background_start([] { return 1; }, [=](int) { worked.set("stopped"); }));
        kpp::background_start([main] { return std::string(std::this_thread::get_id() == main ? "6 here" : "6 elsewhere"); },
            [=](const std::string& w) { worked.set(w + (std::this_thread::get_id() == main ? ", then here" : ", then elsewhere")); });
    });
}
