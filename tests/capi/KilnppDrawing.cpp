// The screen of DrawingScreen.h in kiln++.
#include <kiln/kiln_platform.hpp>
#include <kiln/kilnpp.hpp>

#include <cmath>
#include <string>

namespace {
    std::string Whole(float v) { return std::to_string(int(std::lround(v))); }
}

void kpp_drawing_screen() {
    kpp::column().size(400, 900).content([] {
        kpp::spacer().size(10, 1).test_tag("ten");

        const auto corner = kpp::Path::from_svg("M0 0h30v40");
        kpp::PathMeasure measure(corner);
        const kiln_offset at = measure.position(30);
        kpp::Path moved = corner;
        moved.translate(10, 5);
        const kiln_rect m = moved.bounds();
        kpp::Path joined;
        joined.add_rect({ 0, 0, 20, 20 });
        kpp::Path other;
        other.add_rect({ 10, 0, 30, 20 });
        joined.combine(other, KILN_PATH_OPERATION_UNION);
        kpp::text(Whole(measure.length()) + " long, at " + Whole(at.x) + " " + Whole(at.y) + ", moved to " + Whole(m.left) + " " + Whole(m.top) + " "
                  + Whole(m.right) + " " + Whole(m.bottom) + ", joined " + Whole(joined.bounds().right - joined.bounds().left) + " wide").test_tag("paths");

        const auto measurer = kpp::remember_text_measurer();
        const kpp::TextLayout hi = kpp::measure_text(measurer, "Hi");
        kpp::text(std::to_string(hi.line_count()) + " line" + (hi.line_count() == 1 ? "" : "s")).test_tag("measured");

        const auto painter = kpp::remember_color_painter(KILN_ARGB(0xFF00FFFF));
        const auto gradient = kpp::remember_mesh_gradient(2, 2, [](kpp::MeshGradientScope s) {
            for (int r = 0; r < 2; ++r)
                for (int c = 0; c < 2; ++c) s.set_vertex(r, c, { float(c), float(r) }, KILN_ARGB(r ? 0xFF000000 : 0xFFFFFFFF));
        });
        const auto layer = kpp::remember_graphics_layer();
        kpp::canvas([=](kpp::DrawScope d) {
            const float px = d.density();
            kpp::paint_rect(d, { 0, 0 }, { 10 * px, 10 * px }, kpp::DrawPaint().color(KILN_ARGB(0xFFFF0000)));
            kpp::paint_circle(d, { 50 * px, 50 * px }, 10 * px, kpp::DrawPaint().color(KILN_ARGB(0xFF0000FF))
                .stroke(kpp::Stroke().width(2 * px).path_effect(kpp::path_effect_dash({ 4 * px, 2 * px }))));
            kpp::Path p = kpp::Path::from_svg("M0 0h30v40");
            p.transform(px, 0, 0, px, 0, 0);
            kpp::paint_path(d, p, kpp::DrawPaint().color(KILN_ARGB(0xFF00FF00)).blend_mode(KILN_BLEND_MODE_MULTIPLY));
            kpp::paint_together(d, kpp::DrawPaint().alpha(0.5f), [px](kpp::DrawScope g) {
                kpp::paint_rect(g, { 20 * px, 0 }, { 5 * px, 5 * px }, kpp::DrawPaint().color(KILN_ARGB(0xFFFFFF00)));
            });
            kpp::draw_text(d, hi, KILN_ARGB(0xFF000000), { 0, 60 * px }, 1);
            kpp::paint_mesh(d, kpp::PaintedMesh().positions({ { 0, 0 }, { 10 * px, 0 }, { 0, 10 * px } })
                .colors({ KILN_ARGB(0xFFFF0000), KILN_ARGB(0xFF00FF00), KILN_ARGB(0xFF0000FF) }), kpp::DrawPaint());
            kpp::paint_inset(d, 70 * px, 0, 0, 0, [=](kpp::DrawScope i) { kpp::paint_painter(i, painter, { 10 * px, 10 * px }); });
            kpp::paint_inset(d, 0, 80 * px, 0, 0, [=](kpp::DrawScope i) { kpp::paint_painter(i, gradient, { 20 * px, 20 * px }); });
            layer.record(d, [px](kpp::DrawScope l) { kpp::paint_rect(l, { 0, 0 }, { 5 * px, 5 * px }, kpp::DrawPaint().color(KILN_ARGB(0xFFFF00FF))); });
            layer.draw(d);
        }).size(100, 100).test_tag("canvas");

        kpp::spacer().size(30, 20).test_tag("cached").draw_with_cache([](kpp::CachedDrawing c) {
            c.on_draw_behind([](kpp::DrawScope d) { kpp::paint_all(d, kpp::DrawPaint().color(KILN_ARGB(0xFF808080))); });
        });

        // A corner cut off: half the width at the top, nothing at the bottom.
        kpp::spacer().size(40, 20).test_tag("shaped").background(KILN_ARGB(0xFF123456), kpp::shapes::path([](kpp::Path& p, kiln_size s, bool rtl) {
            p.move_to(0, 0).line_to(rtl ? s.width : s.width / 2, 0).line_to(0, s.height).close();
        }));
        const auto words = kpp::TextBuilder().text("Read this part").build();
        kpp::text(kpp::highlighted_text(words, kpp::TextHighlight().color(KILN_ARGB(0xFF654321)).corner_radius(3), 5, 9)).test_tag("marked");
        kpp::text(kpp::drawn_text(words, [](kpp::DrawScope d, const kpp::TextLayout&, kiln_text_range r) {
            kpp::paint_rect(d, { 0, 0 }, { float(r.end - r.start), 2 }, kpp::DrawPaint().color(KILN_ARGB(0xFF765432)));
        }, true));
        kpp::platform::with_layout_direction(KILN_LAYOUT_DIRECTION_RTL).content([] {
            kpp::stack().size(50, 10).align_items(KILN_ALIGN_ABSOLUTE(-1, 0)).test_tag("around").content([] { kpp::spacer().size(10, 10).test_tag("at the left"); });
        });
        const auto meter = kpp::remember_velocity_meter();
        meter.reset();
        for (int t = 0; t <= 50; t += 10) meter.add_position(t, { 0, float(t) });
        kpp::text(Whole(meter.px_per_second().y) + " px/s").test_tag("speed");

        const auto particles = kpp::remember_particles(10);
        const auto atlas = kpp::remember_texture_atlas([](kpp::TextureAtlasScope s) {
            s.add_sprite({ 4, 4 }, [](kpp::DrawScope d) { kpp::paint_all(d, kpp::DrawPaint().color(KILN_ARGB(0xFFFFFFFF))); });
        });
        auto shown = kpp::remember_state(0);
        auto left = kpp::remember_state(0);
        kpp::spacer().size(50, 50).particles(particles, atlas, kpp::ParticleRules().on_update([=](const kiln_particle_moment* m, kiln_particle* p) {
            p->age += m->delta_seconds;
            if (p->age < 0.1f) return true;
            left.set(left.get() + 1);
            return false;
        }));
        kpp::text(std::to_string(shown.get()) + " of " + std::to_string(particles.max_particles())).test_tag("particles");
        kpp::text(std::to_string(left.get()) + " gone").test_tag("gone");
        kpp::text("Spawn").test_tag("spawn").on_click([=] {
            particles.spawn(3, [](const kiln_particle_moment*, kiln_particle* p) { p->center_x = 10; p->center_y = 10; p->width = 4; p->height = 4; });
            shown.set(particles.active_count());
        });
    });
}
