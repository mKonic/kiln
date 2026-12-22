//! The screen of capi/StyleScreen.h in Rust.
use kiln::*;

type Property = *mut StyleProperty;
fn inset() -> Property { style_number_property("chip/inset") }
fn top() -> Property { style_number_property("chip/top") }
fn width() -> Property { style_breadth_property("chip/width") }
fn fill() -> Property { style_fill_property("chip/fill") }
fn tint() -> Property { style_color_property_with("tint", argb(0xFF000000), true) }
fn shadows() -> Property { style_shadows_property("chip/shadows") }
fn words() -> Property { style_text_property("chip/words") }
fn flag() -> Property { style_flag_property("chip/flag") }
fn unset() -> Property { style_number_property_with("chip/unset", -1, false) }

fn chip_style() -> *mut Style {
    style_then(
        style_of(|s| {
            s.number(inset(), 8);
            s.color(tint(), argb(0xFF00FF00));
            s.fill(fill(), argb(0xFF999999));
            s.breadth(width(), 100);
            s.shadows(shadows(), [Shadow::new().radius(3), Shadow::new().radius(6)]);
            s.text(words(), TextStyle::new().font_size(18));
            s.provide_nested("label", style_of(|n| {
                n.number(inset(), 5);
                n.breadth(width(), StyleBreadth::new().fraction(0.5));
            }));
        }),
        style_of(|s| {
            s.fill(fill(), argb(0xFFFF0000));
            s.flag(flag(), true);
            s.selected(move || s.fill(fill(), StyleFill::new().color(argb(0xFF0000FF))));
            s.animate_with(move || s.selected(move || s.number(inset(), 108)), tween_with(100, 0, Easing::Linear));
            s.hovered(move || s.breadth(width(), 120));
            s.layer(move || s.on("loud", move || s.breadth(width(), 140)));
            s.number(top(), s.state_number("level") * 10.0);
        }),
    )
}

fn placed(p: *mut BoundsScope, style: *mut ResolvedStyle) {
    p.left(style.number(inset()));
    if style.has(top()) { p.top(style.number(top())); }
    p.width(style.breadth(width()));
}

#[no_mangle]
pub extern "C" fn rust_style_screen() {
    column().size(400, 600).content(|| {
        spacer().size(10, 1).test_tag("ten");
        let source = remember_interaction_source();
        let state = remember_style_state_with(source);
        let style = remember_resolved_style_with_state(chip_style(), state);
        stack().test_tag("top").size(400, 100).content(move || {
            stack().styled_by(style).placement(move |p| placed(p, style)).test_tag("chip").height(40).hoverable(source)
                .appearance(move |a| {
                    a.background(style.fill(fill()));
                    a.drop_shadows(style, shadows());
                    a.border(1, argb(0xFF123456));
                })
                .content(|| {
                    let own = remember_resolved_style(style_of(|s| s.apply_nested("label")));
                    spacer().styled_by(own).placement(move |p| placed(p, own)).test_tag("label").height(10)
                        .appearance(move |a| a.background(own.color(tint())));
                });
        });

        let said = remember_state(String::new());
        text("Read").test_tag("read").on_click(move || said.set(format!(
            "inset {}, {} shadows of {} and {}, flag {}, unset {} {}, {}",
            style.number(inset()), style.shadow_count(shadows()), style.shadow_with(shadows(), 0).radius, style.shadow_with(shadows(), 1).radius,
            style.flag(flag()), style.number(unset()), style.has(unset()), inset().name(),
        )));
        if said.get().is_empty() { text("Nothing").test_tag("said"); } else { text(said.get()).style(style.text(words())).test_tag("said"); }
        text("Select").test_tag("select").on_click(move || state.set_selected(!state.is_selected()));
        text("Loud").test_tag("loud").on_click(move || state.set_on("loud", true));
        text("Level").test_tag("level").on_click(move || state.set_number("level", 3));
    });
}
