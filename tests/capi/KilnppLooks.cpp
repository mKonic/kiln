// The screen of LooksScreen.h in kiln++.
#include <kiln/kilnpp.hpp>

#include <cmath>
#include <string>
#include <vector>

namespace {
    kpp::StyleProperty size() { return kpp::style_float_property("looks/size"); }
    kpp::StyleProperty depth() { return kpp::style_float_property("looks/depth", 0, true); }
    kpp::StyleProperty outline() { return kpp::style_shape_property("looks/outline"); }
    int runs;
}

void kpp_looks_screen() {
    runs = 0;
    kpp::column().size(400, 600).content([] {
        kpp::spacer().size(10, 1).test_tag("ten");
        kpp::spacer().size(100, 40).backdrop_blur_scoped([](kiln_backdrop_blur* now) {
            return kpp::BackdropBlur().blur_radius_spec(kpp::blur_radius_spec_shader(now->size_value.width == 100 ? 12 : 3, [](const kiln_density*, kiln_size s) {
                return kpp::brush_vertical_gradient({ KILN_ARGB(0), KILN_ARGB(0xFF000000) }, 0, s.height);
            }));
        });

        const auto lamp = kpp::remember_light_anchor();
        kpp::spacer().size(20, 20).offset(70, 0).test_tag("lamp").light_anchor(lamp);
        kpp::spacer().size(200, 60).test_tag("wall").illuminate_scoped([=] {
            return kpp::Illumination().lights({ kpp::point_light(KILN_ARGB(0xFFFFFFFF), kpp::light_position_anchored(lamp, { 5, 5 }), 30, 120, 0.5f) })
                .surface_material(kpp::SurfaceMaterial().specular_shininess(7));
        });

        kpp::stack().width(100).basic_marquee(kpp::MarqueeOptions().spacing(kpp::marquee_spacing_of(-30)).initial_delay_ms(0)).content([] {
            kpp::spacer().size(110, 20).background(KILN_ARGB(0xFF102030));
        });

        const auto outer = kpp::remember_resolved_style(kpp::style_of([](kpp::StyleScope s) {
            s.float_(depth(), 25);
            s.provide_nested("title", kpp::style_of([](kpp::StyleScope n) { n.float_(size(), 40); }));
        }));
        kpp::column().styled_by(outer).content([] {
            const auto own = kpp::remember_resolved_style(kpp::style_of([](kpp::StyleScope s) { s.apply_nested("title"); }));
            const auto said = kpp::remember_state(std::string("nothing"));
            kpp::text(said.get()).styled_by(own).test_tag("nested").on_placed([=](kpp::LayoutCoordinates) {
                said.set(std::to_string(int(own.float_(size()))) + " and " + std::to_string(int(own.float_(depth()))));
            });
        });

        kpp::column().content([] {
            const auto own = kpp::remember_resolved_style(kpp::style_of([](kpp::StyleScope s) { s.shape(outline(), kpp::shapes::rounded(8)); }));
            kpp::spacer().size(10, 10).styled_by(own);
            const auto shown = kpp::remember_state(false);
            if (shown.get()) (void)own.shape(outline());
            kpp::text(std::string(size_t(++runs), 'x')).test_tag("runs").on_placed([=](kpp::LayoutCoordinates) { shown.set(true); });
        });

        const auto list = kpp::remember_lazy_list_state();
        const auto snap = kpp::remember_state(std::string());
        kpp::lazy_column([](kpp::Lazy s) { s.items(5, [](int32_t) { kpp::spacer().size(10, 20); }); }).state(list).size(20, 60);
        kpp::text("Snap " + snap.get()).test_tag("snap").on_click([=] {
            // For content only: refused here, and nothing falls over.
            kpp::remember<int>([] { return 5; }) += 1;
            auto own = kpp::remember_state(std::vector<int>{ 1 });
            own.set({ 1, 2 });
            kpp::text("nowhere " + std::to_string(own.get().size()));
            const auto to = kpp::snap_layout_provider_of(list, kpp::snap_position_custom([](const kiln_snap_position_item* i) {
                return i->index == 2 && i->count == 5 ? i->item_size * 2 - 10 : 100000;
            }));
            snap.set(std::to_string(int(to.target_offset(0))));
        });
    });
}
