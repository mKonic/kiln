//! kiln::test, as an app's own tests use it.
use kiln::db::{self, Database};
use kiln::test::{run, run_in, Window};
use kiln::*;

fn counter() {
    column().content(|| {
        let count = remember_state(0);
        text(format!("Pressed {}", count.get())).test_tag("count");
        m3::button().label("Add").on_click(move || count.set(count.get() + 1));
    });
}

#[test]
fn clicks_and_reads() {
    run(|t| {
        t.show(counter);
        t.tag("count").assert_content("Pressed 0");
        t.text("Add").click().click();
        t.text("Pressed 2").assert_exists();
        t.text("Pressed 0").assert_gone();
        assert!(t.text("Add").is_enabled() && t.text_part("Press").is_shown());
    });
}

#[test]
#[should_panic(expected = "Nowhere")]
fn a_click_on_nothing_fails_the_test() {
    run(|t| {
        t.show(counter);
        t.text("Nowhere").click();
    });
}

fn names() {
    let db = remember(|| Database::open(db::Options::new().path(":memory:").version(1)
        .on_create(|c| c.execute_script("create table name (name text); insert into name values ('Ada')"))));
    let names = db::remember_query(&db, &["name"], |c| c.query("select name from name order by name", &[], |r| r.get::<String>(0)));
    let typed = remember_text_field_state("");
    column().content(move || {
        m3::text_field(typed).test_tag("new");
        let db = db.clone();
        m3::button().label("Save").on_click(move || {
            let name = typed.text();
            db.write(move |c| c.execute("insert into name values (?)", &[&name]), |done| done.unwrap());
        });
        for name in names.get().iter().flat_map(|n| n.iter()) { text(name.clone()); }
    });
}

#[test]
fn waits_for_a_database() {
    run_in(Window { size: (900.0, 600.0), ..Window::default() }, |t| {
        t.show(names);
        t.text("Ada").wait();
        t.tag("new").type_text("Grace");
        t.text("Save").click();
        t.text("Grace").at(1).wait();
    });
}

#[test]
fn answers_for_the_web() {
    run(|t| {
        t.answer("https://example.com/*", 200, "Hello from the web");
        t.show(|| {
            let page = remember_state(String::new());
            launched_effect(&[], move |_| { http_start(HttpRequest::new().url("https://example.com/hello"), move |r| page.set(r.body())); });
            text(page.get());
        });
        t.text("Hello from the web").wait();
    });
}

#[test]
fn a_slider_and_a_date_picker() {
    run(|t| {
        t.show(|| {
            let minutes = m3::remember_slider_state_with(15, 0, 0..=60);
            let day = m3::remember_date_picker_state();
            column().content(move || {
                m3::slider(minutes).test_tag("minutes");
                text(format!("{} {:?}", minutes.value(), day.date_ms())).test_tag("values");
                m3::button().label("Set").on_click(move || { minutes.set_value(45); day.set_date_ms(Some(86_400_000)); });
                m3::button().label("Clear").on_click(move || day.set_date_ms(None));
            });
        });
        t.tag("values").assert_content("15 None");
        t.text("Set").click();
        t.tag("values").assert_content("45 Some(86400000)");
        t.text("Clear").click();
        t.tag("values").assert_content("45 None");
    });
}

static LOADED: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);
kiln::on_load!(|| LOADED.store(true, std::sync::atomic::Ordering::Relaxed));

#[test]
fn runs_what_is_for_loading() { assert!(LOADED.load(std::sync::atomic::Ordering::Relaxed)); }

/// Dialogs and sheets are in the test's window, as they are on the desktop.
#[test]
fn shows_dialogs() {
    fn done(open: State<bool>) { m3::text("Done").size(200, 200).on_click(move || open.set(false)); }
    for kind in 0..3 {
        run(move |t| {
            t.show(move || {
                let open = remember_state(false);
                m3::text("Open").on_click(move || open.set(true));
                if !open.get() { return; }
                match kind {
                    0 => { dialog().on_dismiss_request(move || open.set(false)).content(move || done(open)); }
                    1 => { m3::alert_dialog(move || done(open)).on_dismiss_request(move || open.set(false)); }
                    _ => { m3::modal_bottom_sheet().on_dismiss_request(move || open.set(false)).content(move || done(open)); }
                }
            });
            t.text("Open").click();
            assert!(t.text("Done").is_shown());
            t.text("Done").click();
            assert!(!t.text("Done").exists());
        });
    }
}

/// Kiln's own decorator around a plain text field, one of the app's, and one inside the other.
#[test]
fn decorates_text_fields() {
    run(|t| {
        t.show(|| {
            column().content(|| {
                let source = remember_interaction_source();
                let a = remember_text_field_state("one");
                let b = remember_text_field_state("two");
                let c = remember_text_field_state("three");
                drop(m3::text_field_decorator(a, source));   // one that nothing uses
                let size = m3::toggle_fab_container_size_between_with(80, 56);
                assert_eq!((size.of(0.0), size.of(1.0)), (80.0, 56.0));
                text_field(a).test_tag("a").interaction_source(source).decorator(m3::text_field_decorator(a, source));
                text_field(b).test_tag("b").decorator(|inner| stack().test_tag("around").padding(20).content(inner));
                let material = m3::outlined_text_field_decorator(c, source);
                text_field(c).test_tag("c").decorator(move |inner| { material.show(inner) });
            });
        });
        for (tag, first, then) in [("a", "one", "1"), ("b", "two", "2"), ("c", "three", "3")] {
            assert!(t.text(first).is_shown());
            t.tag(tag).set_text(then);
            assert!(t.text(then).is_shown());
        }
        assert!(t.tag("around").exists());
    });
}

/// A screen's entry in handlers, and in work that began before the content last ran.
#[cfg(feature = "navigation")]
#[test]
fn keeps_a_screens_entry() {
    use kiln::nav::*;
    run(|t| {
        t.show(|| {
            let nav = remember_controller();
            host(nav, "home", move |screens| {
                screens.composable("home", move |e| {
                    let late = remember_state(false);
                    launched_effect(&[], move |task| task.delay(5000, move |_| { e.clear_result("late"); late.set(true); }));
                    column().content(move || {
                        text("Choose").on_click(move || { nav.navigate("choices"); });
                        text(format!("now {}", e.result("now").unwrap_or("none".into()))).on_click(move || e.clear_result("now"));
                        text(format!("late {}", e.result("late").unwrap_or("none".into())));
                        if late.get() { text("Done"); }
                    });
                });
                screens.composable("choices", move |_| text("Confirm").on_click(move || {
                    nav.set_result("now", "yes");
                    nav.set_result("late", "yes");
                    nav.pop_back_stack();
                }));
            });
        });
        t.text("Choose").click();
        t.text("Confirm").click();
        assert!(t.text("now yes").is_shown() && t.text("late yes").is_shown());
        t.text("now yes").click();
        assert!(t.text("now none").is_shown());
        t.advance(6000);
        assert!(t.text("Done").is_shown() && t.text("late none").is_shown());
    });
}

/// A time that was chosen stays, also after the content has run again.
#[test]
fn keeps_a_chosen_time() {
    use kiln::m3::*;
    run(|t| {
        t.show(|| {
            let time = m3::remember_time_picker_state_at(9, 35, false, TimePickerSelectionMode::Hour);
            let runs = remember_state(0);
            column().content(move || {
                text(format!("{}:{} after {}", time.hour(), time.minute(), runs.get()));
                text("Evening").on_click(move || { time.set_hour(23); time.set_minute(59); });
                text("Again").on_click(move || runs.set(runs.get() + 1));
                m3::time_input(time);
            });
            text(format!("Outer {}", runs.get()));
        });
        assert!(t.text("9:35 after 0").is_shown());
        t.text("Evening").click();
        t.text("Again").click();
        assert!(t.text("23:59 after 1").is_shown());
    });
}

fn ears() {
    let said = remember_state(String::new());
    let focus = remember_focus_requester();
    spacer().size(100, 100).test_tag("ears").focus_requester(focus)
        .on_key_event(move |e: &sys::kiln_key_event| { if e.type_ == KeyEventType::KeyDown { said.set(format!("key {} {}", e.key_code, e.meta_state & 0x1000 != 0)); } true })
        .on_rotary_scroll_event(move |e: &sys::kiln_rotary_scroll_event| { said.set(format!("dial {}", e.vertical_scroll_pixels)); true })
        .receive_content(ContentReceiving::new().on_receive(move |c| { said.set(c.text(0).or(c.uri(0)).unwrap_or_default()); c.take(0); }))
        .on_indirect_pointer_events(move |_, pad| { if pad[0].position.y > 200.0 { said.set("pad".into()); } true })
        .focusable();
    text("Listen").on_click(move || { focus.request(); });
    text(said.get()).test_tag("said");
}

#[test]
fn keys_dials_drops_and_pads() {
    run(|t| {
        t.show(|| { column().content(ears); });
        t.text("Listen").click();
        let (ears, said) = (t.tag("ears"), t.tag("said"));
        ears.press_key(31);
        said.assert_content("key 31 false");
        ears.press_key_with(31, 0x1000);
        said.assert_content("key 31 true");
        ears.rotate(0.0, 30.0);
        said.assert_content("dial 30");
        ears.drop_text("words");
        said.assert_content("words");
        ears.drop_uri("image/png", "content://picture");
        said.assert_content("content://picture");
        t.swipe_pad(TouchPadAxis::Y, (400, 250), (100.0, 40.0), (100.0, 220.0));
        said.assert_content("pad");
    });
}

#[test]
fn content_calls_in_a_click_are_refused() {
    run(|t| {
        t.show(|| {
            column().content(|| {
                let said = remember_state(String::new());
                text("Ask").on_click(move || {
                    let _ = (recommended_timeout_ms(4000), current_network(), m3::colors(), remember_interaction_source());
                    *remember(|| 5) += 1;
                    let own = remember_state(vec![1, 2]);
                    own.set(vec![3]);
                    let count = remember_state(5);
                    count.set(count.get() + 1);
                    let _ = (remember_lazy_list_state(), remember_text_field_state(""));
                    text("Nowhere");
                    said.set("still here".into());
                });
                text(said.get()).test_tag("said");
            });
        });
        t.text("Ask").click();
        t.tag("said").assert_content("still here");
        t.text("Nowhere").assert_gone();
    });
}
