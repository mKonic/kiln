// The screen of StyleScreen.h in kiln++.
#include <kiln/kilnpp.hpp>

#include <cmath>
#include <string>

namespace {
    kpp::StyleProperty inset() { return kpp::style_number_property("chip/inset"); }
    kpp::StyleProperty top() { return kpp::style_number_property("chip/top"); }
    kpp::StyleProperty width() { return kpp::style_breadth_property("chip/width"); }
    kpp::StyleProperty fill() { return kpp::style_fill_property("chip/fill"); }
    kpp::StyleProperty tint() { return kpp::style_color_property("tint", KILN_ARGB(0xFF000000), true); }
    kpp::StyleProperty shadows() { return kpp::style_shadows_property("chip/shadows"); }
    kpp::StyleProperty words() { return kpp::style_text_property("chip/words"); }
    kpp::StyleProperty flag() { return kpp::style_flag_property("chip/flag"); }
    kpp::StyleProperty unset() { return kpp::style_number_property("chip/unset", -1); }

    kpp::Kept<kiln_style> chip_style() {
        return kpp::Kept<kiln_style>(kpp::style_then(
            kpp::style_of([](kpp::StyleScope s) {
                s.number(inset(), 8);
                s.color(tint(), KILN_ARGB(0xFF00FF00));
                s.fill(fill(), KILN_ARGB(0xFF999999));
                s.breadth(width(), 100);
                s.shadows(shadows(), { kpp::Shadow().radius(3), kpp::Shadow().radius(6) });
                s.text(words(), kpp::TextStyle().font_size(18));
                s.provide_nested("label", kpp::style_of([](kpp::StyleScope n) {
                    n.number(inset(), 5);
                    n.breadth(width(), kpp::StyleBreadth().fraction(0.5f));
                }));
            }),
            kpp::style_of([](kpp::StyleScope s) {
                s.fill(fill(), KILN_ARGB(0xFFFF0000));
                s.flag(flag(), true);
                s.selected([=] { s.fill(fill(), kpp::StyleFill().color(KILN_ARGB(0xFF0000FF))); });
                s.animate([=] { s.selected([=] { s.number(inset(), 108); }); }, kpp::tween(100, 0, KILN_EASING_LINEAR));
                s.hovered([=] { s.breadth(width(), 120); });
                s.layer([=] { s.on("loud", [=] { s.breadth(width(), 140); }); });
                s.number(top(), s.state_number("level") * 10);
            })));
    }

    void placed(kpp::BoundsScope p, kpp::ResolvedStyle style) {
        p.left(style.number(inset()));
        if (style.has(top())) p.top(style.number(top()));
        p.width(style.breadth(width()));
    }
}

void kpp_style_screen() {
    kpp::column().size(400, 600).content([] {
        kpp::spacer().size(10, 1).test_tag("ten");
        const auto source = kpp::remember_interaction_source();
        const auto state = kpp::remember_style_state(source);
        const auto style = kpp::remember_resolved_style_with_state(chip_style(), state);
        kpp::stack().test_tag("top").size(400, 100).content([=] {
            kpp::stack().styled_by(style).placement([=](kpp::BoundsScope p) { placed(p, style); }).test_tag("chip").height(40).hoverable(source)
                .appearance([=](kpp::AppearanceScope a) {
                    a.background(style.fill(fill()));
                    a.drop_shadows(style, shadows());
                    a.border(1, KILN_ARGB(0xFF123456));
                })
                .content([] {
                    const auto own = kpp::remember_resolved_style(kpp::style_of([](kpp::StyleScope s) { s.apply_nested("label"); }));
                    kpp::spacer().styled_by(own).placement([=](kpp::BoundsScope p) { placed(p, own); }).test_tag("label").height(10)
                        .appearance([=](kpp::AppearanceScope a) { a.background(own.color(tint())); });
                });
        });

        const auto said = kpp::remember_state(std::string());
        kpp::text("Read").test_tag("read").on_click([=] {
            const auto whole = [](float v) { return std::to_string(int(std::lround(v))); };
            said.set("inset " + whole(style.number(inset())) + ", "
                     + std::to_string(style.shadow_count(shadows())) + " shadows of " + whole(style.shadow(shadows(), 0).radius) + " and "
                     + whole(style.shadow(shadows(), 1).radius) + ", flag " + (style.flag(flag()) ? "true" : "false") + ", unset "
                     + whole(style.number(unset())) + " " + (style.has(unset()) ? "true" : "false") + ", " + inset().name());
        });
        if (said.get().empty()) kpp::text("Nothing").test_tag("said");
        else kpp::text(said.get()).style(style.text(words())).test_tag("said");
        kpp::text("Select").test_tag("select").on_click([=] { state.set_selected(!state.is_selected()); });
        kpp::text("Loud").test_tag("loud").on_click([=] { state.set_on("loud", true); });
        kpp::text("Level").test_tag("level").on_click([=] { state.set_number("level", 3); });
    });
}
