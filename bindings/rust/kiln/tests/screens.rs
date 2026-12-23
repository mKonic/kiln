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
