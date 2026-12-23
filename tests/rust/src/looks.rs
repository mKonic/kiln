//! The screen of capi/LooksScreen.h in Rust.
use kiln::*;
use std::sync::atomic::{AtomicUsize, Ordering::Relaxed};

fn size() -> *mut StyleProperty { style_float_property("looks/size") }
fn depth() -> *mut StyleProperty { style_float_property_with("looks/depth", 0, true) }
fn outline() -> *mut StyleProperty { style_shape_property("looks/outline") }
static RUNS: AtomicUsize = AtomicUsize::new(0);

#[no_mangle]
pub extern "C" fn rust_looks_screen() {
    RUNS.store(0, Relaxed);
    column().size(400, 600).content(|| {
        spacer().size(10, 1).test_tag("ten");
        spacer().size(100, 40).backdrop_blur_scoped(|now| {
            BackdropBlur::new().blur_radius_spec(blur_radius_spec_shader(if now.size_value.width == 100.0 { 12 } else { 3 }, |_, s| {
                brush_vertical_gradient(&[argb(0), argb(0xFF000000)], 0, s.height)
            }))
        });

        let lamp = remember_light_anchor();
        spacer().size(20, 20).offset(70, 0).test_tag("lamp").light_anchor(lamp);
        spacer().size(200, 60).test_tag("wall").illuminate_scoped(move |_| {
            Illumination::new().lights([point_light(argb(0xFFFFFFFF), light_position_anchored(lamp, (5, 5)), 30, 120, 0.5).into()])
                .surface_material(SurfaceMaterial::new().specular_shininess(7))
        });

        stack().width(100).basic_marquee_with(MarqueeOptions::new().spacing(marquee_spacing_of(-30)).initial_delay_ms(0)).content(|| {
            spacer().size(110, 20).background(argb(0xFF102030));
        });

        let outer = remember_resolved_style(style_of(|s| {
            s.float(depth(), 25);
            s.provide_nested("title", style_of(|n| n.float(size(), 40)));
        }));
        column().styled_by(outer).content(|| {
            let own = remember_resolved_style(style_of(|s| s.apply_nested("title")));
            let said = remember_state(String::from("nothing"));
            text(said.get()).styled_by(own).test_tag("nested").on_placed(move |_| said.set(format!("{} and {}", own.float(size()), own.float(depth()))));
        });

        column().content(|| {
            let own = remember_resolved_style(style_of(|s| s.shape(outline(), Shape::rounded(8.0))));
            spacer().size(10, 10).styled_by(own);
            let shown = remember_state(false);
            if shown.get() { own.shape(outline()); }
            text("x".repeat(RUNS.fetch_add(1, Relaxed) + 1)).test_tag("runs").on_placed(move |_| shown.set(true));
        });

        let list = remember_lazy_list_state();
        let snap = remember_state(String::new());
        lazy_column(|s| s.items(5, |i| i as i64, |_| { spacer().size(10, 20); })).state(list).size(20, 60);
        text(format!("Snap {}", snap.get())).test_tag("snap").on_click(move || {
            let to = snap_layout_provider_of_with(list, snap_position_custom(|i| if i.index == 2 && i.count == 5 { i.item_size * 2 - 10 } else { 100000 }));
            snap.set(to.target_offset(0).to_string());
        });
    });
}
