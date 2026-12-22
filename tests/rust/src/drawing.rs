//! The screen of capi/DrawingScreen.h in Rust.
use kiln::*;

#[no_mangle]
pub extern "C" fn rust_drawing_screen() {
    column().size(400, 900).content(|| {
        spacer().size(10, 1).test_tag("ten");

        let corner = Path::from_svg("M0 0h30v40");
        let measure = corner.measure(false);
        let at = measure.position(30.0);
        let mut moved = corner.clone();
        moved.translate(10.0, 5.0);
        let m = moved.bounds();
        let mut joined = Path::new();
        joined.add_rect(0.0, 0.0, 20.0, 20.0);
        let mut other = Path::new();
        other.add_rect(10.0, 0.0, 30.0, 20.0);
        joined.combine(&other, PathOperation::Union);
        let j = joined.bounds();
        text(format!("{:.0} long, at {:.0} {:.0}, moved to {:.0} {:.0} {:.0} {:.0}, joined {:.0} wide",
            measure.length(), at.x, at.y, m.left, m.top, m.right, m.bottom, j.right - j.left)).test_tag("paths");

        let measurer = remember_text_measurer();
        let hi = text_measurer_measure(measurer, "Hi");
        text(format!("{} line{}", hi.line_count(), if hi.line_count() == 1 { "" } else { "s" })).test_tag("measured");

        let painter = remember_color_painter(argb(0xFF00FFFF));
        let gradient = remember_mesh_gradient(2, 2, |s| {
            for r in 0..2 {
                for c in 0..2 { s.set_vertex(r, c, (c, r), argb(if r == 1 { 0xFF000000 } else { 0xFFFFFFFF })); }
            }
        });
        let layer = remember_graphics_layer();
        canvas(move |d| {
            let px = d.density();
            d.paint_rect((0, 0), (10.0 * px, 10.0 * px), DrawPaint::new().color(argb(0xFFFF0000)));
            d.paint_circle((50.0 * px, 50.0 * px), 10.0 * px, DrawPaint::new().color(argb(0xFF0000FF))
                .stroke(Stroke::new().width(2.0 * px).path_effect(path_effect_dash(&[4.0 * px, 2.0 * px]))));
            let mut p = Path::from_svg("M0 0h30v40");
            p.transform(px, 0.0, 0.0, px, 0.0, 0.0);
            d.paint_path(&p, DrawPaint::new().color(argb(0xFF00FF00)).blend_mode(sys::kiln_blend_mode::KILN_BLEND_MODE_MULTIPLY));
            d.paint_together(DrawPaint::new().alpha(0.5), move |g| {
                g.paint_rect((20.0 * px, 0), (5.0 * px, 5.0 * px), DrawPaint::new().color(argb(0xFFFFFF00)));
            });
            d.draw_text(&hi, argb(0xFF000000), (0, 60.0 * px), 1);
            d.paint_mesh(PaintedMesh::new().positions(&[(0, 0).coords(), (10.0 * px, 0).coords(), (0, 10.0 * px).coords()])
                .colors(&[argb(0xFFFF0000), argb(0xFF00FF00), argb(0xFF0000FF)]), DrawPaint::new());
            d.paint_inset(70.0 * px, 0, 0, 0, move |i| i.paint_painter(painter, (10.0 * px, 10.0 * px)));
            d.paint_inset(0, 80.0 * px, 0, 0, move |i| i.paint_painter(gradient, (20.0 * px, 20.0 * px)));
            layer.record(d, move |l| l.paint_rect((0, 0), (5.0 * px, 5.0 * px), DrawPaint::new().color(argb(0xFFFF00FF))));
            layer.draw(d);
        }).size(100, 100).test_tag("canvas");

        spacer().size(30, 20).test_tag("cached").draw_with_cache(|c| {
            c.on_draw_behind(|d| d.paint_all(DrawPaint::new().color(argb(0xFF808080))));
        });

        // A corner cut off: half the width at the top, nothing at the bottom.
        spacer().size(40, 20).test_tag("shaped").background_in(argb(0xFF123456), Shape::path(|p, s, rtl| {
            p.move_to(0.0, 0.0).line_to(if rtl { s.width } else { s.width / 2.0 }, 0.0).line_to(0.0, s.height).close();
        }));
        let words = TextBuilder::new().text("Read this part").build();
        annotated_text(&annotated_string_highlighted_with(&words, TextHighlight::new().color(argb(0xFF654321)).corner_radius(3), 5, 9)).test_tag("marked");
        annotated_text(&annotated_string_drawn_with(&words, |d, _, r| d.paint_rect((0, 0), (r.end - r.start, 2), DrawPaint::new().color(argb(0xFF765432))), true, 0, -1));
        kiln::with_layout_direction(sys::kiln_layout_direction::KILN_LAYOUT_DIRECTION_RTL).content(|| {
            stack().size(50, 10).align_items(Alignment::AtAbsolute(-1.0, 0.0)).test_tag("around").content(|| { spacer().size(10, 10).test_tag("at the left"); });
        });
        let meter = remember_velocity_meter();
        meter.reset();
        for t in 0..=5 { meter.add_position(t * 10, (0, t as i32 * 10)); }
        text(format!("{:.0} px/s", meter.px_per_second().y)).test_tag("speed");

        let particles = remember_particles(10);
        let atlas = remember_texture_atlas(|s| {
            s.add_sprite((4, 4), |d| d.paint_all(DrawPaint::new().color(argb(0xFFFFFFFF))));
        });
        let shown = remember_state(0i32);
        let left = remember_state(0i32);
        spacer().size(50, 50).particles(particles, atlas, ParticleRules::new().on_update(move |m, p| {
            p.age += m.delta_seconds;
            if p.age < 0.1 { return true; }
            left.set(left.get() + 1);
            false
        }));
        text(format!("{} of {}", shown.get(), particles.max_count())).test_tag("particles");
        text(format!("{} gone", left.get())).test_tag("gone");
        text("Spawn").test_tag("spawn").on_click(move || {
            particles.spawn(3, |_, p| { p.center_x = 10.0; p.center_y = 10.0; p.width = 4.0; p.height = 4.0; });
            shown.set(particles.active_count());
        });
    });
}
