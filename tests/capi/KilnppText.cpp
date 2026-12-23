// The screen of TextScreen.h in kiln++.
#include <kiln/kilnpp.hpp>

#include <algorithm>
#include <cctype>
#include <string>

namespace {
    std::string Both(kiln_text_range r) { return std::to_string(r.start) + " " + std::to_string(r.end); }
}

void kpp_text_screen() {
    kpp::column().width(400).content([] {
        const auto code = kpp::remember_text_field_state();
        kpp::text_field(code).single_line().test_tag("code").input_transformation(
            kpp::input_transformation_then(kpp::input_all_caps(), kpp::input_transformation_then(kpp::input_by([](kpp::TextEdit e) {
                const std::string t = e.text();
                if (std::any_of(t.begin(), t.end(), [](unsigned char c) { return std::isdigit(c); })) e.revert();
            }), kpp::input_max_length(6))));
        kpp::text(code.text() + ", cursor " + Both(code.selection())).test_tag("code is");
        kpp::text(code.selected_text()).test_tag("selected in code");
        kpp::text(std::string("undo ") + (code.can_undo() ? "true" : "false") + ", redo " + (code.can_redo() ? "true" : "false")).test_tag("can");

        const auto plain = kpp::remember_text_field_state();
        kpp::text_field(plain).test_tag("plain").input_transformation(kpp::input_by_value([](const char*, const char* proposed) {
            std::string t = proposed;
            t.erase(std::remove(t.begin(), t.end(), '-'), t.end());
            return t;
        }));
        kpp::text(plain.text()).test_tag("plain is");
        // A style of one's own is kept until the text shows.
        kpp::text("Merged").style(kpp::merge(kpp::TextStyle().font_size(20).build(), kpp::TextStyle().bold().build()));
        kpp::text("Built").style(kpp::TextStyle().italic().build());

        const auto card = kpp::remember_text_field_state();
        const auto shown = kpp::remember_state<int64_t>(0);
        kpp::text_field(card).test_tag("card").line_limits(kpp::text_field_line_limits_multi_line(1, 2))
            .output_transformation(kpp::output_by([](kpp::TextEdit e) { if (e.length() > 4) e.insert(4, " "); }))
            .on_text_layout([=](kpp::TextLayout l) { shown.set(l.line_end(0)); });
        kpp::text(card.text() + ", " + std::to_string(shown.get()) + " shown").test_tag("card is");

        const auto edited = kpp::remember_state(std::string());
        kpp::text("Edit").test_tag("edit").on_click([=] {
            code.edit([=](kpp::TextEdit e) {
                e.insert(0, "<");
                e.append(">!");
                e.remove({ 3, 4 });
                e.select({ 1, 3 });
                edited.set(e.text() + " was " + e.original_text() + ", " + std::to_string(e.change_count()) + " changes, 1st " + Both(e.change_at(0)));
            });
        });
        kpp::text(edited.get()).test_tag("edited");
        kpp::text("Undo").test_tag("undo").on_click([=] { code.undo(); });
        kpp::text("Redo").test_tag("redo").on_click([=] { code.redo(); });
        kpp::text("Forget").test_tag("forget").on_click([=] { code.clear(); code.clear_undo_history(); });

        const auto selection = kpp::remember_selection_state();
        const auto shouted = kpp::remember_state(std::string());
        kpp::selection_container_by_state(selection).content([] {
            kpp::column().content([] {
                kpp::text("One two");
                kpp::disable_selection().content([] { kpp::text("Not this"); });
                kpp::text("Three");
            });
        }).text_menu_items([=](kpp::TextMenu menu) {
            std::string t = menu.selected_text().value_or("");
            menu.item("Shout " + t, [=] {
                std::string up = t;
                for (char& c : up) c = char(std::toupper(static_cast<unsigned char>(c)));
                shouted.set(up);
            });
        }).filter_text_menu([](kiln_text_menu_item_kind kind, const char*) { return kind != KILN_TEXT_MENU_ITEM_KIND_SELECT_ALL; });
        std::string all = selection.selected_text();
        std::replace(all.begin(), all.end(), '\n', '/');
        kpp::text(all).test_tag("selection");
        kpp::text("Select").test_tag("select").on_click([=] { selection.select_all(); });
        kpp::text("Unselect").test_tag("unselect").on_click([=] { selection.clear(); });
        kpp::text(shouted.get()).test_tag("shouted");

        const auto went = kpp::remember_state(std::string());
        kpp::text(kpp::AnnotatedString::from_html("Read <a href=\"https://a.example\">this</a> <b>now</b>", kpp::TextStyle().decoration(KILN_TEXT_DECORATION_UNDERLINE),
                                                  [=](const char* address) { went.set(address); })).test_tag("html");
        kpp::text(went.get()).test_tag("went");

        const auto noted = kpp::TextBuilder().text("On ").annotated("user", "7", [](kpp::TextBuilder& b) { b.text("someone"); }).build();
        kpp::text(noted.annotation("user", 4).value_or("none") + " " + noted.annotation("user", 0).value_or("none") + ", "
                  + std::to_string(noted.length()) + " long").test_tag("noted");
        kpp::text(kpp::TextBuilder().paragraph(kpp::TextStyle().text_align(KILN_TEXT_ALIGN_CENTER), [](kpp::TextBuilder& b) { b.text("Buy"); })
            .bullet([](kpp::TextBuilder& b) { b.append(kpp::TextBuilder().text("fruit").build()); })
            .bullet([](kpp::TextBuilder& b) { b.bullet([](kpp::TextBuilder& c) { c.text("apples"); }); }).build()).test_tag("list");

        kpp::text("Fancy").test_tag("fancy").font_size(18).font_family(kpp::font_family_serif())
            .text_brush(kpp::brush_linear_gradient({ KILN_ARGB(0xFFFF0000), KILN_ARGB(0xFF0000FF) }, { 0, 0 }, { 100, 0 }))
            .text_shadow(kpp::TextShadow().blur_radius(3))
            .details(kpp::TextStyleDetails().font_features("tnum").baseline_shift(0.5f).hyphens(KILN_HYPHENS_AUTO)
                .line_break(kpp::line_break_paragraph()).indent(kpp::TextIndent().first_line(20)));
    });
}
