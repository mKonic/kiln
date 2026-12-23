//! The screen of capi/ExtrasScreen.h in Rust.
use kiln::*;
use std::cell::{Cell, RefCell};
use std::rc::Rc;
use sys::{kiln_haptic_feedback_type::KILN_HAPTIC_FEEDBACK_TYPE_CONFIRM, kiln_text_toolbar_entry::*, kiln_sensor_type::KILN_SENSOR_TYPE_ACCELEROMETER};

fn words() {
    let went = remember_state(String::new());
    let plain = |s: &str| TextBuilder::new().text(s).build();
    let more = annotated_string_linked(&plain("more"), TextLink::new().target("more").style(TextStyle::new().bold()).focused(TextStyle::new().italic())
        .hovered(TextStyle::new().color(argb(0xFF0000FF))).pressed(TextStyle::new().color(argb(0xFFFF0000))).on_click(move |target: &str| went.set(format!("went to {target}"))));
    let item = annotated_string_bulleted(&plain("item"), TextBullet::new().shape(Shape::rounded(1.0)).width(em(0.5)).height(4).padding(em(0.5)).indentation(em(2)));
    let own = Rc::new(Cell::new(false));
    let seen = own.clone();
    annotated_string_each_style(&item, move |_, of_paragraph, r| seen.set(of_paragraph && r.end == 4));
    let found = Rc::new(RefCell::new(String::new()));
    let link = found.clone();
    annotated_string_each_link(&more, move |target, is_url, _| *link.borrow_mut() = format!("{target} is {}", if is_url { "an address" } else { "a link" }));
    text(if went.get().is_empty() { format!("{}, the item is a paragraph of its own: {}", found.borrow(), own.get()) } else { went.get() }).test_tag("links");
    annotated_text(&more).test_tag("more");
    annotated_text(&item);

    let line = "as wide as it is";
    text(line).test_tag("half way").style(text_style_mix(TextStyle::new().font_size(10), TextStyle::new().font_size(20), 0.5));
    text(line).test_tag("fifteen").style(TextStyle::new().font_size(15));
    // The size around it is the default one, 14 sp.
    text(line).test_tag("in em").style(text_style_add_details(TextStyle::new(), TextStyleDetails::new().font_size(em(15.0 / 14.0)).letter_spacing(em(0.1)).line_height(em(1.5))));
}

fn told() {
    let heard = remember_state(String::new());
    let add = move |s: String| { let so_far = heard.get(); heard.set(if so_far.is_empty() { s } else { format!("{so_far}, {s}") }); true };
    spacer().size(10, 10).test_tag("told").semantics(SemanticsProperties::new().class_name("android.widget.Button").test_tags_as_resource_id(true).password_hidden(false).is_key(true)
        .ime_action(3).input_text("typed").text_composition(sys::kiln_text_range { start: 1, end: 2 }).background_color(argb(0xFF00FF00)).shape(Shape::rounded(2.0))
        .substitution("Hallo").substitution_shown(false).fill_value(FillValue::new().kind(FillKind::Date).date_ms(86_400_000))
        .on_set_substitution(move |s| add(format!("set {s}"))).on_show_substitution(move |show| add(format!("shown {show}")))
        .on_clear_substitution(move || add("cleared".into())).on_fill(move |v| FillKind::from(v.kind) == FillKind::List && add(format!("filled {}", v.index))));
    text(heard.get()).test_tag("heard");
    text(content_kept_uris().iter().map(|uri| format!("{uri} ")).collect::<String>()).test_tag("documents");
}

fn kept() {
    // The name is taken for good, so each screen has its own.
    let made = remember(|| image_store_set_up_with("small rust", ImageStore::new().memory_bytes(1000).keep_in_memory(true).find_shown(false)));
    let again = image_store_set_up("small rust");
    text(format!("made {made}, again {again}, room {}, without a name: {}", image_store_sizes_with("small rust").max_memory_bytes,
        if image_store_sizes().max_memory_bytes == 1000 { "the same" } else { "other" })).test_tag("kept");
}

fn services() {
    let log = remember(|| Rc::new(RefCell::new(Vec::<String>::new())));
    let copied = remember(|| Rc::new(RefCell::new(String::new())));
    let add = { let log = log.clone(); move |s: String| log.borrow_mut().push(s) };
    let outside = preview_is_active();
    with_preview(true).content(move || { text(format!("{}, outside {outside}", preview_is_active())).test_tag("preview"); });
    with_cursor_blinking(false).content(move || {
        let (add, log, copied) = (add.clone(), log.clone(), copied.clone());
        let felt = add.clone();
        with_feedback_by(move |kind| if kind == KILN_HAPTIC_FEEDBACK_TYPE_CONFIRM { felt("felt".into()) }).content(move || {
            let (add, log, copied) = (add.clone(), log.clone(), copied.clone());
            let clicked = add.clone();
            with_click_sound_by(move || clicked("clicked".into())).content(move || {
                let (add, log, to, from) = (add.clone(), log.clone(), copied.clone(), copied.clone());
                let copy = add.clone();
                with_clipboard_by(move |s| { *to.borrow_mut() = s.into(); copy(format!("copied {s}")) }, move || Some(from.borrow().clone())).content(move || {
                    let (add, log) = (add.clone(), log.clone());
                    let (menu_shown, hidden) = (add.clone(), add.clone());
                    with_text_toolbar_by(move |at, menu| {
                        menu_shown(format!("menu at {} {} can copy {} cut {}", at.left, at.top, menu.has(KILN_TEXT_TOOLBAR_ENTRY_COPY), menu.has(KILN_TEXT_TOOLBAR_ENTRY_CUT)));
                        menu.choose(KILN_TEXT_TOOLBAR_ENTRY_COPY);
                    }, move || hidden("hidden".into())).content(move || {
                        let (add, log) = (add.clone(), log.clone());
                        let screen = remember_screen();
                        let said = remember_state("use".to_string());
                        spacer().size(20, 20).test_tag("use").semantics(SemanticsProperties::new().text(said.get())).on_click(move || {
                            screen.feel(KILN_HAPTIC_FEEDBACK_TYPE_CONFIRM);
                            screen.play_click_sound();
                            screen.copy("hello");
                            add(format!("{} {}", if screen.can_paste() { "has" } else { "no" }, screen.paste().and_then(|c| c.text()).unwrap_or("nothing".into())));
                            let done = add.clone();
                            screen.show_text_toolbar((1, 2, 3, 4), TextToolbarEntries::new().on_copy(move || done("did copy".into())));
                            screen.hide_text_toolbar();
                            said.set(log.borrow().join(", "));
                        });
                    });
                });
            });
        });
    });
}

fn arrives() {
    let (felt, streamed, refused) = (remember_state("feel".to_string()), remember_state("stream".to_string()), remember_state("refused".to_string()));
    text(felt.get()).test_tag("feel").on_click(move || {
        let id = Rc::new(Cell::new(0));
        let own = id.clone();
        id.set(sensor_start(KILN_SENSOR_TYPE_ACCELEROMETER, 1000, move |r| {
            let values = r.values();
            felt.set(format!("{} values, last {}, accuracy {} at {}", values.len(), values[values.len() - 1], r.accuracy(), r.time_ns()));
            sensor_stop(own.get());
        }));
    });
    text(streamed.get()).test_tag("stream").on_click(move || {
        let bytes = Rc::new(RefCell::new(String::new()));
        let all = bytes.clone();
        http_stream(HttpRequest::new().url("https://pieces"), move |p| p.bytes().iter().for_each(|b| *bytes.borrow_mut() += &format!("{b} ")),
            move |a| streamed.set(format!("{}| {} {}, body {}", all.borrow(), a.status(), a.header_names().join(" "), a.body_bytes().len())));
    });
    text(refused.get()).test_tag("refused").on_click(move || {
        http_stream(HttpRequest::new().url("https://refused"), |_| {}, move |a| refused.set(format!("{}: {}", a.problem(), a.error())));
    });
    let own = remember_state("own".to_string());
    text(own.get()).test_tag("own").on_click(move || {
        http_set_engine(|x| match x.url().as_str() {
            "https://own/old" => { x.add_header("Location", "/new"); x.respond(302) }
            "https://own/new" if x.method() == "GET" && x.header_names() == ["Accept"] && x.header_values() == ["one"] => {
                x.respond_with(200, "Fine");
                if x.write_body(&[b'a', 0]) { x.write_body(b"c"); }
            }
            _ => x.fail("Tls", "bad"),
        });
        http_start(HttpRequest::new().url("https://own/old").headers([HttpField::new().name("Accept").value("one")]), move |a| {
            let got = format!("{} {}, {} bytes of {}", a.status(), a.status_text(), a.body_bytes().len(), a.url());
            http_start(HttpRequest::new().url("https://bad"), move |b| {
                let both = format!("{got}, {}: {}", b.problem(), b.error());
                http_reset_engine();
                http_start(HttpRequest::new().url("https://refused"), move |c| own.set(format!("{both}, {}: {}", c.problem(), c.error())));
            });
        });
    });
}

#[no_mangle]
pub extern "C" fn rust_extras_screen() {
    column().content(|| {
        words();
        told();
        kept();
        services();
        arrives();
    });
}
