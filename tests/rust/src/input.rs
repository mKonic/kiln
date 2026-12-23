//! The screen of capi/InputScreen.h in Rust.
use kiln::*;
use kiln::sys::{kiln_interaction_kind, kiln_interaction_phase, kiln_mutate_priority, kiln_offset, kiln_text_range};

const PRESS: kiln_interaction_kind = kiln_interaction_kind::KILN_INTERACTION_KIND_PRESS;

fn scrolling() {
    let taken = remember_state(0.0f32);
    let said = remember_state(String::new());
    let scroller = remember_nested_scroller();
    stack().nested_scroll(NestedScrolling::new().on_pre_scroll(move |available, _| {
        let y = available.y.max(-30.0 - taken.get());
        taken.set(taken.get() + y);
        kiln_offset { x: 0.0, y }
    })).content(move || {
        text("Scroll").test_tag("scroll").nested_scroll_by_scroller(NestedScrolling::new(), scroller).on_click(move || {
            let first = scroller.pre_scroll((0, -20));
            let second = scroller.pre_scroll((0, -20));
            scroller.post_scroll(second, (0.0, -20.0 - second.y));
            said.set(format!("parent {}, took {}", -first.y - second.y, second.y));
        });
    });
    text(said.get()).test_tag("scrolled");
}

fn receiving() {
    let said = remember_state(String::new());
    let add = move |more: &str| {
        let before = said.get();
        said.set(if before.is_empty() { more.to_string() } else { format!("{before} {more}") });
    };
    stack().receive_content(ContentReceiving::new().on_receive(move |c| {
        add(&format!("outer {} {}", c.count(), c.text(0).unwrap_or("nothing".into())));
    })).content(move || {
        spacer().size(60, 20).test_tag("receiver").receive_content(ContentReceiving::new()
            .on_drag_start(move || add("start")).on_drag_enter(move || add("enter")).on_drag_end(move || add("end"))
            .on_receive(move |c| {
                add(&format!("inner {}", c.count()));
                for i in 0..c.count() {
                    if let Some(uri) = c.uri(i) { add(&uri); c.take(i); }
                }
            }));
    });
    text(said.get()).test_tag("received");
}

fn interacting() {
    let source = remember_interaction_source();
    let press = remember_state(0u64);
    let drawn = remember_state(String::new());
    let heard = remember_state(String::new());
    on_interactions(source, move |_, phase, at| {
        heard.set(if phase == kiln_interaction_phase::KILN_INTERACTION_PHASE_START { format!("start {}", at.x) } else { heard.get() + " end" });
    });
    spacer().size(20, 20).indication(source, indication_of(move |d, s| {
        d.draw_content();
        if s.pressed { drawn.set(format!("pressed at {}", s.position.x)); }
    }));
    text("Press").test_tag("press").on_click(move || {
        if press.get() != 0 {
            interaction_source_end(source, PRESS, press.get());
            press.set(0);
        } else {
            press.set(interaction_source_start_with(source, PRESS, (3, 4)));
        }
    });
    text(if interaction_source_has(source, PRESS) { "down" } else { "up" }).test_tag("pressed");
    text(drawn.get()).test_tag("drawn");
    text(heard.get()).test_tag("heard");
}

fn appearing() {
    let on = remember_state(false);
    let said = remember_state(String::new());
    let add = move |more: &str| said.set(format!("{} {more}", said.get()).trim().to_string());
    if on.get() {
        text("First").test_tag("go first").on_click(move || add("first"));
        text("Second").test_tag("go second").on_click(move || add("second"));
    }
    text("Go").test_tag("go").on_click(move || { add("go"); on.set(!on.get()); });
    text(said.get()).test_tag("went where");
}

fn turns() {
    use kiln_mutate_priority::*;
    let turn = remember_turn();
    let said = remember_state(String::new());
    text("Turns").test_tag("turns").on_click(move || {
        turn.begin(KILN_MUTATE_PRIORITY_DEFAULT, move || said.set("interrupted".to_string()));
        let touch = turn.begin(KILN_MUTATE_PRIORITY_USER_INPUT, || {});
        if turn.begin(KILN_MUTATE_PRIORITY_DEFAULT, || {}) == 0 && turn.has(touch) { said.set(said.get() + ", refused"); }
        turn.end(touch);
        if !turn.is_taken() { said.set(said.get() + ", free"); }
    });
    text(said.get()).test_tag("turn");
}

fn pad() {
    let focus = remember_focus_requester();
    let events = remember_state(0);
    let said = remember_state(String::new());
    spacer().size(20, 20).focus_requester(focus)
        .on_indirect_pointer_events(move |_, pad| {
            if pad[0].pad_axis == TouchPadAxis::Y { events.set(events.get() + 1); }
            false
        })
        .detect_indirect_drags(IndirectDragGestures::new()
            .on_drag_start(move |_| said.set("start".to_string()))
            .on_drag_end(move |_| said.set(said.get() + " end")))
        .focusable();
    text("Focus").test_tag("focus").on_click(move || { focus.request(); });
    text(format!("{}, events {}", said.get(), events.get())).test_tag("padded");
}

// a goes right to c and not down, b is skipped, and what d is in lets the focus go back only to the left.
fn focus_goes() {
    let (a, c, d) = (remember_focus_requester(), remember_focus_requester(), remember_focus_requester());
    let at = remember_state("");
    let came = remember_state(0);
    let item = move |name: &'static str| spacer().size(10, 10).on_focus_changed(move |has| if has { at.set(name) });
    row().content(move || {
        item("a").focus_requester(a).focus_properties(move |p| {
            focus_properties_go(p, FocusDirection::Right, c);
            focus_properties_go(p, FocusDirection::Down, None);
        }).focusable();
        item("b").focus_properties(|p| focus_properties_can_focus(p, false)).focusable();
        item("c").focus_requester(c).focus_properties(move |p| focus_properties_go_start(p, d)).focusable();
    });
    row().focus_properties(move |p| {
        focus_properties_on_enter(p, move |_| { came.set(came.get() + 1); came.get() < 2 });
        focus_properties_on_exit(p, |to| to == FocusDirection::Left);
    }).focus_group().content(move || {
        item("d").focus_requester(d).focus_properties(move |p| { focus_properties_go_end(p, c); focus_properties_go(p, FocusDirection::Left, a); }).focusable();
    });
    text("To a").test_tag("to a").on_click(move || { a.request(); });
    text(at.get()).test_tag("focus at");
}

fn dragging() {
    let went = remember_state(0.0);
    let state = remember_draggable_state(move |by| went.set(went.get() + by));
    text("Drag").test_tag("drag").on_click(move || state.drag(|task| task.drag_by(5.0)));
    text(format!("{}", went.get())).test_tag("dragged by");
}

fn material() {
    let host = m3::remember_snackbar_host_state();
    text("Notify").test_tag("notify").on_click(move || {
        host.show_visuals(m3::SnackbarVisuals::new("Deleted").action_label("Undo").duration(m3::SnackbarDuration::Long), |_| ());
    });
    let shown = host.data().map(|d| d.visuals());
    text(shown.map_or("nothing".to_string(), |v| format!("{}, {}{}", v.message, v.action_label.unwrap_or_default(), if v.duration == m3::SnackbarDuration::Long { ", long" } else { "" }))).test_tag("notified");
    text(m3::date_picker_date_formatter().date(Some(1710460800000), "en-US").unwrap_or_default()).test_tag("day");
    text(format!("page {}", m3::remember_carousel_state(1, || 3).pager().current_page())).test_tag("page");
}

fn by_an_amount() {
    let scroll = remember_scroll_state();
    let animator = remember_scroll_animator();
    let went = remember_state(String::new());
    column().size(40, 40).background_in(argb(0xFFCCCCCC), Shape::cut_absolute(4, 0, 0, 4)).vertical_scroll(scroll).content(|| { spacer().size(40, 100); });
    text("By").test_tag("by").on_click(move || animator.scroll_by_with(scroll.scrollable(), 40, tween(100), move |moved: f32| went.set(format!("{}", moved.round()))));
    text(went.get()).test_tag("went");
}

fn about() {
    let said = remember_state(String::new());
    spacer().size(20, 20).semantics(SemanticsProperties::new()
        .test_tag("about")
        .progress(ProgressRange::new().current(3).start(0).end(9))
        .collection(ListSize::new().rows(4).columns(2))
        .collection_item(ListPlace::new().row(1).column(1))
        .vertical_scroll(ScrollRange::new().value(|| 12.0).max(|| 50.0))
        .content_types(&["username", "emailAddress"])
        .password(true).is_dialog(true).max_text_length(20).text_selection(kiln_text_range { start: 1, end: 3 })
        .values([NamedValue::new().name("mood").value("calm")])
        .on_set_progress(move |v| { said.set(format!("{v}")); true })
        .on_set_text(move |t| { said.set(format!("{} {t}", said.get())); true }));
    text(said.get()).test_tag("acted");
}

#[no_mangle]
pub extern "C" fn rust_input_screen() {
    column().content(|| {
        scrolling();
        appearing();
        receiving();
        interacting();
        turns();
        pad();
        focus_goes();
        dragging();
        material();
        by_an_amount();
        about();
    });
}
