//! The screen of capi/MotionScreen.h in Rust.
use kiln::*;

fn straight(millis: i32) -> AnimSpec { tween_with(millis, 0, Easing::Linear) }

#[no_mangle]
pub extern "C" fn rust_motion_screen() {
    column().size(400, 800).content(|| {
        spacer().size(10, 1).test_tag("ten");
        text(format!("{:.0} of 10, {} ms, back {:.0}", anim_value_at(straight(100), 50, 0, 10),
            anim_duration_millis(anim_eased_with(200, easing_of(sys::kiln_easing_curve::KILN_EASING_CURVE_EASE_OUT_BOUNCE), 50), 0, 1),
            anim_value_at(anim_repeated_with(0, straight(100), true, 0), 150, 0, 10))).test_tag("curves");

        let page = remember_state(0i64);
        let t = remember_transition(page.get());
        text(format!("{} to {}{}", t.current_state(), t.target_state(), if t.is_running() { ", moving" } else { "" })).test_tag("state");
        let width = transition_dp_with(t, |s| if s == 1 { 60.0 } else { 20.0 }, |_, _| anim_keyframes(300, [AnimKeyframe::new().at_millis(150).x(100)]));
        spacer().size(width, 5).test_tag("wide");
        transition_visibility(t, |s| s == 1).content(|| spacer().size(5, 5).test_tag("only one"));
        transition_content(t).content(|s| text(format!("Page {s}")))
            .transition_spec(|_| together_with(fade_in_with(straight(300), 0), fade_out_with(straight(300), 0)));
        transition_content(t).width(100).content(|s| spacer().size(100, 5).test_tag(if s == 1 { "slid" } else { "from" }))
            .transition_spec(|s| {
                use sys::kiln_animated_content_transition_scope_slide_direction::*;
                let to = if s.target_state().value == 1 { KILN_ANIMATED_CONTENT_TRANSITION_SCOPE_SLIDE_DIRECTION_LEFT } else { KILN_ANIMATED_CONTENT_TRANSITION_SCOPE_SLIDE_DIRECTION_RIGHT };
                together_with(s.slide_into_container_with(to, straight(160), |all| all), s.slide_out_of_container_with(to, straight(160), |all| all))
            });
        transition_crossfade(t).content(|s| text(format!("Faded {s}")));
        shared_transition_area().content(move |area| {
            transition_content(t).content(move |s| {
                spacer().shared_element_with(area, "box", SharedElementOptions::new().bounds_transform(|_, _| straight(200)))
                    .size(if s == 1 { 40 } else { 10 }, 10).test_tag("shared")
            })
        });
        text("Go").test_tag("go").on_click(move || page.set(1));

        let states = remember_seekable_states(0);
        let sought = remember_seekable_transition(states);
        let at = transition_float_with(sought, |s| if s == 1 { 100.0 } else { 0.0 }, |_, _| straight(200));
        text(format!("{at:.0} at {:.0}", states.fraction() * 100.0)).test_tag("sought");
        text("Half").test_tag("half").on_click(move || states.seek_to(0.5, 1));
        text("Rest").test_tag("rest").on_click(move || states.animate_to(1));

        let run = remember_float_animatable(0);
        let how = remember_state(String::new());
        text(format!("{:.0}{}", run.value(), how.get())).test_tag("ran");
        text("Run").test_tag("run").on_click(move || {
            run.set_bounds(f32::NEG_INFINITY, 30);
            run.fling_with(100, 400, straight(100), move |e| how.set(if e == sys::kiln_animation_end::KILN_ANIMATION_END_BOUND_REACHED { ", reached its bound" } else { ", ended" }.into()));
        });

        let later = remember_deferred_states(0);
        let waiting = remember_deferred_transition(later);
        let next = later.pending_target_state();
        text(format!("{}{}", later.target_state(), if next.set { format!(", then {}", next.value) } else { String::new() })).test_tag("pending");
        deferred_transition_content(waiting).content(|s| text(format!("Later {s}")))
            .leaving(TransformByHand::new().block(|s, _| s.set_alpha(0.5)));
        text("Defer").test_tag("defer").on_click(move || later.defer(1));
        text("Release").test_tag("release").on_click(move || later.animate_to(1));

        let spins = remember_state(false);
        text("Spin").test_tag("spin").on_click(move || spins.set(true));
        if spins.get() {
            let endless = remember_infinite_transition();
            text(format!("{:.0}", endless.number(0, 1000, anim_repeated(0, straight(1000))))).test_tag("turned");
        }
    });
}
