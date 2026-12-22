// The widgets of WidgetsScreen.h in kiln++.
#include <kiln/kiln_widget.hpp>

#include <cstdio>
#include <memory>
#include <string>

namespace widget = kpp::widget;

namespace {
    std::string number(double v) { char b[32]; std::snprintf(b, sizeof b, "%g", v); return b; }

    void notes() {
        widget::scaffold().title_bar([] {
            widget::title_bar("ic_note", "Notes").icon_color(KILN_WIDGET_ROLE_PRIMARY).color(KILN_WIDGET_ROLE_ON_SURFACE).font("serif").content([] {
                widget::circle_icon_button("ic_add").description("Add").tap("add").no_background(true);
            });
        }).content([] {
            widget::column().fill_width(true).background(KILN_WIDGET_ROLE_SURFACE).align(KILN_ALIGN_CENTER).content([] {
                widget::text(widget::name() + " " + std::to_string(widget::id()) + " " + number(widget::width()) + "x" + number(widget::height()) + " " + widget::state_text("note").value_or("none") + " " +
                             std::to_string(widget::state_number("count").value_or(0)) + " of " + std::to_string(widget::launcher_number("columns").value_or(0)))
                    .color(KILN_WIDGET_ROLE_PRIMARY).font_size(18).font_weight(KILN_WIDGET_FONT_WEIGHT_BOLD).italic(true).text_align(KILN_WIDGET_TEXT_SIDE_CENTER).underline(true).font("monospace").max_lines(1);
                widget::row().fill_width(true).height(48).padding_x(12).padding_y(8).background(std::pair{ KILN_ARGB(0xffffffff), KILN_ARGB(0xff000000) }).corner_radius(16).align(KILN_ALIGN_CENTER_START).content([] {
                    widget::text("plain").expand(true);
                    widget::button("Bump").click_key("bump").on_click([] {
                        widget::change_state(widget::name(), widget::id(), [s = widget::name() + " " + std::to_string(widget::id()) + " " + number(widget::width())](widget::Stored p) { p.set_text("bumped", s); });
                    });
                    widget::button("Off").tap(widget::Tap().link("app://notes").values({ widget::TapValue().name("from").text("widget"), widget::TapValue().name("n").number(7) }))
                        .enabled(false).background(widget::Paint().resource("my_color")).max_lines(1);
                });
                widget::image(widget::Picture().bytes({ 1, 2, 3 })).description("a picture").width(40).tap(widget::Tap().service("app.Sync").foreground_service(true)).ripple("my_ripple")
                    .scale(KILN_WIDGET_PICTURE_SCALE_CROP).tint(KILN_ARGB(0xff00ff00)).alpha(0.5f);
                widget::linear_progress().progress(0.25f).color(KILN_ARGB(0xff112233));
                widget::circular_progress();
                widget::check_box(true).label("check").tap(widget::Tap().action("add").values({ widget::TapValue().name("fast").flag(true), widget::TapValue().name("by").real(1.5f) }));
                widget::switch_(false).label("switch").click_key("switch").checked_color(KILN_ARGB(0xff010101)).on_change([](bool on) {
                    widget::change_state(widget::name(), widget::id(), [on](widget::Stored p) { p.set_text("bumped", on ? "switch on" : "switch off"); });
                });
                widget::column().radio_group(true).content([] {
                    widget::radio_button(true).label("one").tap(widget::Tap().broadcast("app.PICK").receiver("app.Receiver"));
                });
                widget::theme().primary(KILN_ARGB(0xffaa0000)).content([] {
                    widget::filled_button("Go").tap(widget::Tap().open_app(true)).icon("ic_go").max_lines(2);
                    widget::outline_button("Out").tap("add");
                    widget::square_icon_button("ic_go").description("Go").tap("add");
                });
                widget::layout("my_layout").container("my_view").content([] { widget::spacer().width(8).height(8); });
                widget::lazy_column().fill_height(true).align(KILN_ALIGN_TOP_END).enter_animation("slide").content([](widget::List list) {
                    list.item([] { widget::text("first"); });
                    list.item_with_id(5, [] { widget::text("fifth"); });
                    list.items_with_ids(2, [](int i) { return int64_t(100 + i); }, [](int i) { widget::text("item " + std::to_string(i)); });
                });
                widget::lazy_grid(3).content([](widget::List list) { list.items(2, [](int i) { widget::text(std::to_string(i)); }); });
                widget::adaptive_grid(80).content([](widget::List list) { list.items(1, [](int) { widget::text("z"); }); });
            });
        });
    }
}

void kpp_widgets() {
    widget::register_widget("notes", notes, widget::Definition().sizes(KILN_WIDGET_SIZES_RESPONSIVE).responsive_sizes({ { 100, 100 }, { 250, 100 } }).immediate(true).error_layout("my_error")
        .on_load([](widget::Loading l) {
            widget::change_state("loads", 90, [s = l.name() + " " + std::to_string(l.id())](widget::Stored p) { p.set_text("loaded", s); }, [l](bool) { l.ready(); });
        })
        .on_delete([](int id) { widget::change_state("notes", 90, [id](widget::Stored p) { p.set_text("gone", std::to_string(id)); }); })
        .preview([](int category) { widget::text("Notes, in category " + std::to_string(category)); }));
    widget::register_widget("broken", [] { widget::lazy_grid(6).content([](widget::List) {}); }, widget::Definition().on_error([](const char* why) {
        widget::change_state("broken", 90, [why = std::string(why)](widget::Stored p) { p.set_text("why", why); });
    }));
    widget::register_widget("failing", [] { widget::text("some"); widget::fail("no notes"); }, widget::Definition().stateless(true));
    widget::register_action("add", [](widget::ActionRun run) {
        const auto checked = run.is_checked();
        const std::string s = run.widget() + " " + std::to_string(run.id()) + (run.flag("fast").value_or(false) ? " fast " : " ") + number(run.real("by").value_or(0)) +
            (checked ? *checked ? " checked" : " unchecked" : " neither") + (run.number("n") ? " a number" : " no number");
        run.change_state([s](widget::Stored p) { p.set_text("note", s); p.set_number("count", p.number("count") + 1); });
    });
    widget::register_action("ask", [](widget::ActionRun run) {
        std::string all;
        for (int id : widget::ids(run.widget())) all += (all.empty() ? "" : " ") + std::to_string(id);
        all += ",";
        widget::each_size(1, [&all](float w, float h) { all += " " + number(w) + "x" + number(h); });
        run.finish_later();
        widget::request_pin(run.widget(), widget::PinOptions().preview({ 100, 50 }).link("app://placed"), [run, all](bool ok) {
            run.change_state([s = all + (ok ? ", placed" : ", not placed")](widget::Stored p) { p.set_text("asked", s); });
            run.finish();
        });
    });
    widget::register_action("refresh", [](widget::ActionRun run) {
        widget::update_all(run.widget());
        widget::update_if(run.widget(), [](widget::Stored p) { return p.number("count") == 9; });
        widget::show_previews(run.widget(), { 1 }, [w = run.widget(), id = run.id()](bool ok) {
            widget::change_state(w, id, [ok](widget::Stored p) { p.set_text("shown", ok ? "shown" : "refused"); });
        });
    });
}
