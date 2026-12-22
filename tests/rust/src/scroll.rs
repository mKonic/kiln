//! The screen of capi/ScrollScreen.h in Rust.
use kiln::*;
use kiln::sys::{kiln_int_constraints, kiln_int_offset, kiln_layout_direction};
use std::cell::Cell;
use std::rc::Rc;

fn arranged() {
    row().size(200, 10).arrange(Arrange::by(0, |_, sizes, _, positions| {
        let mut at = 0;
        for (i, size) in sizes.iter().enumerate() { positions[i] = at; at += size + (i as i32 + 1) * 10; }
    })).content(|| for i in 0..3 { spacer().size(10, 10).test_tag(&format!("step {i}")); });
    platform_api::with_layout_direction(kiln_layout_direction::KILN_LAYOUT_DIRECTION_RTL).content(|| {
        row().size(200, 10).arrange(Arrange::Absolute(AbsoluteArrange::Left)).test_tag("from the right").content(|| { spacer().size(10, 10).test_tag("left"); });
    });
}

fn flung() {
    let said = remember_state("not yet".to_string());
    let ends = remember_state("none".to_string());
    with_overscroll_factory(overscroll_factory_by(move || { ends.set("made one".into()); stretch_overscroll() }))
        .content(|| { lazy_column(|s| s.item(|| { spacer().size(10, 10); })).size(100, 10); });
    text(ends.get()).test_tag("ends");
    let list = remember_lazy_list_state();
    lazy_column(|s| {
        s.content_type(|i| i % 2);
        s.items(100, |i| i as i64, |_| { spacer().size(100, 20); });
    }).state(list).size(100, 100).test_tag("fling list").no_overscroll()
        .fling_behavior(fling_by(move |f| {
            if f.elapsed_ms() < 100.0 { return f.scroll_by(5) == 5.0; }
            said.set(if f.start_velocity() > 0.0 { "went on, up" } else { "went on, down" }.into());
            false
        }));
    text(said.get()).test_tag("flung");
}

fn ready() {
    let list = remember_lazy_list_state();
    let said = remember_state("?".to_string());
    let composed = remember(|| Rc::new(Cell::new(0)));
    let most = composed.clone();
    lazy_column(move |s| {
        let most = most.clone();
        s.items(10, |i| i as i64, move |i| { most.set(most.get().max(i)); spacer().size(100, 20); });
    }).state(list).size(100, 40).cache_window(lazy_cache_window(80));
    text(said.get()).test_tag("ready").on_click(move || said.set(if composed.get() > 3 { "more than shown".into() } else { format!("up to {}", composed.get()) }));
    text(format!("at {} {}", list.first_visible_index(), list.first_visible_offset())).test_tag("jump")
        .on_click(move || lazy_list_state_request_scroll_to_item_with(list, 7, 5));
}

fn pages() {
    let pager = remember_pager_state_at(0, 0.25, || 5);
    horizontal_pager(pager, |_| { spacer().size(100, 20); }).size(100, 20).test_tag("pager").fling(pager_fling_by(pager, |_| 3));
    text(format!("{} and {:.0}, 2 is {:.0} away", pager.current_page(), pager.current_page_offset_fraction() * 100.0, pager_distance_to(pager, 2) * 100.0))
        .test_tag("pages").on_click(move || pager_state_scroll_to_page_part(pager, 1, 0.5));
}

fn popped() {
    stack().size(50, 10).test_tag("anchor").content(|| {
        popup_at(popup_position_by(|place| kiln_int_offset { x: place.anchor.right as i32 + 5, y: place.anchor.bottom as i32 + 3 }))
            .content(|| { spacer().size(10, 10).test_tag("popped"); });
    });
}

fn seen() {
    let frame = remember_viewport();
    let scroll = remember_scroll_state();
    let visible = remember_state(false);
    column().size(100, 30).stands_for(frame).vertical_scroll(scroll).content(move || {
        spacer().size(100, 40);
        spacer().size(100, 20).on_visible_within_with(frame, move |v| visible.set(v), 0, 0.5);
    });
    text(if visible.get() { "visible" } else { "hidden" }).test_tag("seen").on_click(move || scroll.scroll_to(30));
    text(frame.in_window().map_or("nowhere".into(), |at| format!("{} x {}", at.right - at.left, at.bottom - at.top))).test_tag("frame");

    let asks = remember_bring_into_view_requester();
    let brought = remember_state("nothing".to_string());
    column().size(100, 30).brings_into_view(move |r| brought.set(format!("{} to {}", r.top, r.bottom))).content(move || {
        spacer().offset(0, 60).size(10, 10).bring_into_view_requester(asks);
    });
    text(brought.get()).test_tag("brought");
    text("Show it").test_tag("show it").on_click(move || asks.request());

    let place = remember_state("?".to_string());
    column().size(200, 10).content(move || {
        spacer().size(10, 10).on_globally_positioned(move |c| {
            let there = layout_coordinates_to_window(c, (5, 0));
            place.set(format!("{} further, back {}, in {}", there.x - c.position_in_window().x, layout_coordinates_from_window(c, there).x - 5.0, layout_coordinates_parent_size(c).width));
        });
    });
    text(place.get()).test_tag("place");
}

fn grown() {
    let big = remember_state(false);
    let t = remember_transition(big.get() as i64);
    let width = remember_transition_value(t);
    spacer().measured_by(move |s, m, c| {
        let room = c.max_width as f32;
        let w = width.float_with(move |state| if state != 0 { room.min(250.0) } else { 50.0 }, |_, _| tween_with(200, 0, Easing::Linear)).round() as i32;
        let it = m.measure(kiln_int_constraints { min_width: w, max_width: w, min_height: 5, max_height: 5 });
        s.layout(w, 5, move |p| p.place(it, 0, 0))
    }).test_tag("grown");
    let one = remember_shared_content();
    shared_transition_area().content(move |area| {
        transition_content(t).content(move |s| {
            let mut options = SharedElementOptions::new().placeholder_size(|_, animated| animated);
            if s == 0 { options = options.content(one); }
            spacer().shared_element_with(area, "one", options).size(if s != 0 { 40 } else { 10 }, 10);
        });
        text(if one.is_match_found() { "a match" } else { "one alone" }).test_tag("match");
    });
    text("Grow").test_tag("grow").on_click(move || { one.start_at_velocity((10, 0)); big.set(true); });
}

fn stretch() {
    let edge = remember_edge_effect();
    edge.set_size(100, 100);
    let used = edge.on_pull_distance(0.2, 0.5, 0);
    edge.on_release(0);
    let mut now = 0;
    while edge.update(now) && now < 5000 { now += 16; }
    text(format!("pulled {:.0}{}", used * 100.0, if edge.is_finished() { ", then rests" } else { ", still moving" })).test_tag("stretch");
}

#[no_mangle]
pub extern "C" fn rust_scroll_screen() {
    column().fill().content(|| {
        arranged();
        flung();
        ready();
        pages();
        popped();
        seen();
        grown();
        stretch();
    });
}
