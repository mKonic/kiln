//! The screen of capi/DetailScreen.h in Rust.
use kiln::*;
use kiln::sys::{kiln_named_color_space, kiln_orientation, kiln_pointer_event_type, kiln_text_range, kiln_text_unit, kiln_text_unit_type};
use std::cell::{Cell, RefCell};
use std::rc::Rc;

fn hex(c: sys::kiln_color) -> String { format!("{:08x}", c as u32) }
fn at(r: kiln_text_range) -> String { format!("{}-{}", r.start, r.end) }

fn colours() {
    let p3 = color_profile_of(kiln_named_color_space::KILN_NAMED_COLOR_SPACE_DISPLAY_P3);
    let red = p3.parts(argb(0xFFFF0000));
    text(format!("{}: {:.0} {:.0} {:.0}, back {}", p3.name(), red.first * 1000.0, red.second * 1000.0, red.third * 1000.0, hex(p3.color(red)))).test_tag("p3");
    let roots = rgb_color_profile("roots", RgbProfile::new().encode(|v: f64| v.sqrt()).decode(|v: f64| v * v));
    let grey = roots.parts(argb(0xFF808080));
    text(format!("{:.0} {:.0} {:.0}", grey.first * 1000.0, grey.second * 1000.0, grey.third * 1000.0)).test_tag("roots");
    let lab = color_profile_of(kiln_named_color_space::KILN_NAMED_COLOR_SPACE_CIE_LAB);
    text(format!("{:.0}, {:.0} to {:.0}", lab.parts(argb(0xFFFFFFFF)).first, lab.min_value(0), lab.max_value(0))).test_tag("lab");
    text(hex(color_mix(argb(0xFF000000), argb(0xFFFFFFFF), 0.5))).test_tag("half");
}

fn words() {
    let all = "Hello wide world";
    let layout = text_measurer_measure(remember_text_measurer(), all);
    let word = text_layout_result_word_at(&layout, 7);
    text(format!("{}, {} to {}", &all[word.start as usize..word.end as usize], word.start, word.end)).test_tag("word");
    let mut outline = Path::new();
    path_add_text(&layout, word, &mut outline);
    let lines = text_layout_result_line_boxes(&layout, word);
    let drawn = outline.bounds();
    text(format!("{} line, {} letters, {} selected, outline as wide: {}", lines.len(), text_layout_result_character_boxes(&layout, word).len(), text_layout_result_selection_rects(&layout, word).len(),
        ((drawn.right - drawn.left) - (lines[0].right - lines[0].left)).abs() < 1.5)).test_tag("boxes");
    let held = text_layout_result_range_in(&layout, (0, 0, 1000, 1000));
    text(format!("{} to {}, right to left: {} {}", held.start, held.end, text_layout_result_is_rtl_at(&layout, 2), text_layout_result_is_paragraph_rtl(&layout, 2))).test_tag("held");

    let styled = TextBuilder::new().text("On ").annotated("user", "7", |b| b.styled(TextStyle::new().bold(), |c| c.text("someone"))).text(" go ")
        .link("https://a.example", "this").build();
    let found = Rc::new(RefCell::new(Vec::<String>::new()));
    let (notes, links, styles) = (found.clone(), found.clone(), found.clone());
    annotated_string_each_note(&styled, move |tag, value, r| notes.borrow_mut().push(format!("{tag}={value} at {}", at(r))));
    annotated_string_each_link(&styled, move |target, _, r| links.borrow_mut().push(format!("{target} at {}", at(r))));
    annotated_string_each_style(&styled, move |_, _, r| styles.borrow_mut().push(format!("bold at {}", at(r))));
    text(found.take().join("; ")).test_tag("notes");
    let part = annotated_string_part(&styled, (3, 10));
    let notes = found.clone();
    annotated_string_each_note(&part, move |tag, value, r| notes.borrow_mut().push(format!("{tag}={value} at {}", at(r))));
    text(format!("{}: {}", part.text(), found.take().join("; "))).test_tag("part");

    let said = remember_state("?".to_string());
    let tried = remember(|| Rc::new(Cell::new((0, 0.0f32))));
    let tries = tried.clone();
    text("As large as fits").width(60).max_lines(1).auto_size(text_auto_size_by(move |scope, within, words| {
        let (mut count, mut size) = (1, 40.0f32);
        while size > 5.0 && scope.perform(within, words, size).has_visual_overflow() { size /= 2.0; count += 1; }
        tries.set((count, size));
        kiln_text_unit { value: size, type_: kiln_text_unit_type::KILN_TEXT_UNIT_SP }
    }));
    text(said.get()).test_tag("chosen").on_click(move || said.set(format!("smaller than 40: {}, tried more than one: {}", tried.get().1 < 40.0, tried.get().0 > 1)));
}

fn focus_requester_capture() {
    let (group, first, second, other) = (remember_focus_requester(), remember_focus_requester(), remember_focus_requester(), remember_focus_requester());
    let (held, back) = (remember_state("hold".to_string()), remember_state("give back".to_string()));
    let has = remember_state(false);
    row().focus_requester(group).focus_group().content(move || {
        spacer().size(10, 10).focus_requester(first).focusable();
        spacer().size(10, 10).focus_requester(second).on_focus_changed(move |f| has.set(f)).focusable();
    });
    spacer().size(10, 10).focus_requester(other).focusable();
    text(held.get()).test_tag("hold").on_click(move || {
        first.request();
        held.set(format!("held {}, other {}, freed {}, other {}", kiln::focus_requester_capture(first), other.request(), focus_requester_let_go(first), other.request()));
    });
    text(back.get()).test_tag("give back").on_click(move || {
        second.request();
        let (saved, moved, given) = (focus_requester_save_child(group), other.request(), focus_requester_restore_child(group));
        back.set(format!("saved {saved}, moved {moved}, back {given}, second has it: {}", has.get()));
    });
}

fn pixels() {
    let picture = ImageBitmap::from_pixels(2, 2, &[0xFFFF0000, 0xFF00FF00, 0xFF0000FF, 0xFFFFFFFF]).unwrap();
    let (top, left) = (image_bitmap_pixels_with(&picture, 0, 0, 2, 1), image_bitmap_pixels_with(&picture, 0, 1, 1, 1));
    let larger = image_bitmap_scaled(&picture, 4, 6).unwrap();
    text(format!("{} {} | {} | {} x {}", hex(top[0]), hex(top[1]), hex(left[0]), larger.width(), larger.height())).test_tag("pixels");
}

fn dragged() {
    let sheet = remember_anchored_drag_state_with(0, |to: i32| to != 2);
    sheet.set_anchors([DragAnchor::new().value(0).position(0), DragAnchor::new().value(1).position(40), DragAnchor::new().value(2).position(80)]);
    text(format!("at {} of {:.0} to {:.0}, near 30: {}, half: {:.0}", sheet.settled_value(), sheet.min_position(), sheet.max_position(), sheet.closest_to(30),
        sheet.position_of(2) / sheet.max_position() * 50.0)).test_tag("sheet");
    stack().size(40, 40).test_tag("dragged").anchored_draggable_with(sheet, kiln_orientation::KILN_ORIENTATION_VERTICAL, AnchoredDragOptions::new().positional_threshold(|d: f32| d / 4.0));
}

fn input() {
    let said = remember_state("?".to_string());
    stack().size(40, 20).test_tag("pad").on_pointer_events(move |kind, pointers| {
        if kind != kiln_pointer_event_type::KILN_POINTER_EVENT_TYPE_MOVE { return false; }
        let p = &pointers[0];
        said.set(p.history().iter().map(|h| h.position.x).chain([p.position.x]).map(|x| format!("{x:.0}")).collect::<Vec<_>>().join(" then "));
        true
    });
    text(said.get()).test_tag("history");
    let devices = remember_attached_devices();
    let each = (0..devices.count()).map(|i| format!(": {} {}", if devices.is_keyboard(i) { "keyboard" } else { "other" }, devices.id(i))).collect::<String>();
    text(format!("{}{each}", devices.count())).test_tag("devices");
}

#[no_mangle]
pub extern "C" fn rust_detail_screen() {
    column().content(|| {
        colours();
        words();
        focus_requester_capture();
        pixels();
        dragged();
        input();
    });
}
