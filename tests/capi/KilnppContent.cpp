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
    kpp::m3::theme().content([=] {
        kpp::column().padding(8).gap(4).content([=] {
            kpp::m3::button().label("Taps " + std::to_string(clicks.get())).on_click([=] { clicks.set(clicks.get() + 1); }).test_tag("kpp-button");
            kpp::icon(KILN_ICON_SEARCH).describe("Search").test_tag("kpp-icon");
            kpp::icon(R_icon_logo);
            if (clicks.get() == 1) {
                kpp::disposable_effect({}, [] {
                    ++kpp_effect_runs;
                    return [] { ++kpp_disposals; };
                });
            }
            kpp::lazy_column([](kpp::LazyScope s) {
                s.items(50, [](int32_t i) { return i; }, [](int32_t i) { kpp::text("row " + std::to_string(i)).height(20).test_tag("row " + std::to_string(i)); });
            }).height(100);
            kpp::lazy_staggered_grid(kpp::Cells::fixed(2), [](kpp::LazyStaggeredGridScope s) {
                s.items(5, [](int32_t i) { return i; }, [](int32_t i) { return i == 2; },
                        [](int32_t i) { kpp::text("tile " + std::to_string(i)).height(20).test_tag("tile " + std::to_string(i)); });
            }).height(40);
            kpp::m3::outlined_text_field(field).test_tag("kpp-field");
        });
    });
}

// Settings made of values that are gone before the element shows, and the order they apply in.
void kpp_settings_content() {
    kpp::column().align_items(kpp::Align::Center).content([] {
        kpp::stack().padding(5).size(40, 20).test_tag(std::string("kpp-") + "stack").center().content([] {
            kpp::text(42).font_size(12).bold().test_tag("kpp-number");
        });
        kpp::text(0.5f).test_tag("kpp-half");
        kpp::m3::floating_action_button().icon(KILN_ICON_ADD).shape(kpp::shapes::rounded(4)).test_tag("kpp-fab");
        kpp::m3::text(std::string("a text long enough to be on the heap")).style(kpp::TextStyle().italic()).bold().test_tag("kpp-styled");
        const auto shared = kpp::Modifier().size(10);
        kpp::spacer().modifier(shared.padding_start(2)).test_tag("kpp-first");
        kpp::spacer().modifier(shared).test_tag("kpp-second");   // `shared` is as it was
        for (int32_t i = 0; i < 3; i++) kpp::spacer().size(1).test_tag("kpp-loop" + std::to_string(i));
        kpp::horizontal_pager(kpp::remember_pager_state(1, [] { return 3; }), [](int32_t page) { kpp::text("page " + std::to_string(page)); })
            .height(20).test_tag("kpp-pager");
        kpp::text("hidden").on_click([] {}).on_click([] {});
    });
}

// Glass through kiln++: a tab bar from a list, and text in the colour its glass wants.
int kpp_glass_selected = -1;
void kpp_glass_content() {
    kpp::glass::theme(kpp::glass::Look::frosted(false)).content([] {
        kpp::glass::tab_bar(1, { { "One", KILN_ICON_HOME }, { "Two", [](kiln_color c) { kpp::icon(R_icon_logo).tint(c); } }, { "Three" } })
            .on_select([](int32_t i) { kpp_glass_selected = i; }).tint(KILN_ARGB(0x400000FF)).test_tag("kpp-tabs");
        kpp::glass::button().label("Save " + std::to_string(1)).corners(12).test_tag("kpp-glass-button");
        kpp::stack().size(40).glass({ .interactive = true }, 20).test_tag("kpp-piece").content([] { kpp::glass::text("On it").bold(); });
    });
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

// The generated base layer: elements, settings, builders and brushes.
std::string kpp_base_log;
int kpp_base_page = 1;
void kpp_base_content() {
    kpp::column().content([] {
        kpp::flow_row().horizontal(kpp::Arrange::gap(5)).vertical(kpp::Arrange::gap(2)).content([] {
            for (int i = 0; i < 3; i++) kpp::spacer().size(40, 10).test_tag("kflow" + std::to_string(i));
        }).width(100);
        kpp::flex_box([](kpp::FlexBoxScope s) { s.gap(10); }).width(100).content([] {
            kpp::spacer().height(10).flex([](kpp::FlexScope s) { s.grow(1); }).test_tag("kflex-wide");
            kpp::spacer().size(30, 10).test_tag("kflex-fixed");
        });
        kpp::spacer().size(40).background_brush(kpp::brush_linear_gradient({ 0xffff0000, 0xff0000ff }, { 0, 0 }, { 40, 0 }), kpp::shapes::rounded(8))
            .drop_shadow(kpp::shapes::rounded(8), kpp::Shadow().radius(4)).blur(2)
            .detect_taps(kpp::TapGestures().on_tap([](kiln_offset at) { kpp_base_log += "tap " + std::to_string(int(at.x)) + ";"; })
                             .on_double_tap([](kiln_offset) { kpp_base_log += "double;"; }))
            .semantics(kpp::SemanticsProperties().heading(true).state_description("resting")).test_tag("kgesture").basic_marquee(kpp::MarqueeOptions().iterations(3));
        kpp::animated_content(kpp::Key(kpp_base_page)).content([](kiln_key k) { kpp::spacer().size(10).test_tag("kpage " + std::to_string(kiln_key_to_int(k))); });
        kpp::popup().alignment(kpp::Alignment::Center).clipping_enabled(true).content([] { kpp::spacer().size(20).test_tag("kpopup"); });
        kpp::animated_visibility_with(true).enter(kpp::fade_in()).content([] { kpp::spacer().size(10).test_tag("kvisible"); });
    });
}
