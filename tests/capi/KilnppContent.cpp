// Content written with kiln++ (kilnpp.hpp, kiln_m3.hpp) over the C ABI only: CApiTests.cpp
// composes and checks it.
#include "kiln_res_c.h"
#include <kiln/kiln_icons.h>
#include <kiln/kiln_glass.hpp>
#include <kiln/kiln_m3.hpp>

#include <string>

int kpp_effect_runs = 0;
int kpp_disposals = 0;
std::string kpp_field_text;

void kpp_content() {
    auto clicks = kpp::remember_state<int64_t>(0);
    auto field = kpp::remember_text_field_state("hello");
    kpp_field_text = field.text();
    kpp::m3::material_theme(nullptr, [=] {
        kpp::column(kpp::Modifier().padding(8), [=] {
            kpp::m3::button([=] { clicks.set(clicks.get() + 1); }, kpp::Modifier().test_tag("kpp-button"), nullptr,
                            [=] { kpp::m3::text("Taps " + std::to_string(clicks.get())); });
            kpp::icon(KILN_ICON_SEARCH, "Search", kpp::Modifier().test_tag("kpp-icon"));
            kpp::icon(R_icon_logo);
            if (clicks.get() == 1) {
                kpp::disposable_effect({}, [] {
                    ++kpp_effect_runs;
                    return [] { ++kpp_disposals; };
                });
            }
            kpp::lazy_column(kpp::Modifier().height(100), [](kpp::LazyScope s) {
                s.items(50, [](int32_t i) { kpp::basic_text("row " + std::to_string(i), kpp::Modifier().height(20).test_tag(("row " + std::to_string(i)).c_str())); },
                        [](int32_t i) { return i; });
            });
            kpp::lazy_vertical_staggered_grid(kpp::Modifier().height(40), kpp::grid_cells::fixed(2), [](kpp::LazyStaggeredGridScope s) {
                s.items(5, [](int32_t i) { kpp::basic_text("tile " + std::to_string(i), kpp::Modifier().height(20).test_tag(("tile " + std::to_string(i)).c_str())); },
                        [](int32_t i) { return i; }, [](int32_t i) { return i == 2; });
            }, kpp::remember_lazy_staggered_grid_state());
            kpp::m3::outlined_text_field(field, kpp::Modifier().test_tag("kpp-field"));
        }, { kpp::spaced_by(4) });
    });
}

// Glass through kiln++: a tab bar from a list, and text in the colour its glass wants.
int kpp_glass_selected = -1;
void kpp_glass_content() {
    kiln_glass_tab tabs[3];
    for (auto& t : tabs) kiln_glass_tab_init(&t);
    tabs[0].label = "One", tabs[1].label = "Two", tabs[2].label = "Three";
    kpp::glass::tab_bar(1, [](int32_t i) { kpp_glass_selected = i; }, tabs, kpp::Modifier().test_tag("kpp-tabs"));
}

// A Volition registration through kiln++ (CApiTests.cpp checks `where` and `go`).
kpp::VolitionRegistration kpp_volition_register() {
    return kpp::volition_register({
        [](kpp::VolitionFields& f) { f.string("screen", "kpp"); f.strings("stack", { "a", "b" }); },
        [] { return std::vector<std::string>{ "detail:<id>  a detail" }; },
        [](const std::string& name, const std::optional<std::string>& arg) -> std::optional<std::string> {
            if (name != "detail") return std::nullopt;
            return "ok: detail " + arg.value_or("?");
        },
    });
}
