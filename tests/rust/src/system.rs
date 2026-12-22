//! The screen of capi/SystemScreen.h in Rust.
use kiln::db::{self, Database};
use kiln::nav::{self, *};
use kiln::platform::*;
use kiln::*;
use sys::{kiln_result_kind::*, kiln_work_info_state::*};
use std::sync::{Arc, Mutex};

#[track_caller]
fn button(name: &'static str, on_click: impl Fn() + Clone + 'static) { key(key_str(name), move || { text(name).test_tag(name).on_click(on_click.clone()); }); }
fn number(name: &str, n: i64) -> Extra { Extra::new().name(name).long_number(n) }

fn works(said: State<String>) {
    button("work", move || {
        register_work("one", |run| run.finish_with(KILN_RESULT_KIND_SUCCESS, [number("n", 3), Extra::new().name("changed").text(&run.changed_authorities()[0])]));
        register_work("two", |run| run.finish_with(KILN_RESULT_KIND_SUCCESS, [number("n", 4)]));
        register_work("add", move |run| {
            let given = run.input();
            said.set(format!("sum {} of {}, from {}, worker {}, {}", given.number("sum"), given.number("inputs"), given.text("changed").unwrap_or("nothing".into()), run.worker(),
                if run.is_repeated() { "repeated" } else { "once" }));
            run.finish(KILN_RESULT_KIND_SUCCESS);
        });
        register_work_merger("sum", |inputs| {
            let all = || (0..inputs.count()).map(|i| inputs.at(i));
            let changed = all().flat_map(|v| v.texts("changed")).next().unwrap_or_default();
            inputs.give([number("sum", all().flat_map(|v| v.numbers("n")).sum()), number("inputs", inputs.count() as i64), Extra::new().name("changed").text(changed)]);
        });
        let one = begin_work([Work::new().worker("one").tags(&["sum"]).content_uris(&["content://all"]).only_content_uris(&["content://only"])
            .content_update_delay_millis(5).content_max_delay_millis(50).backoff_when_stopped(true)]);
        one.with(begin_work([Work::new().worker("two").tags(&["sum"])]))
            .then([Work::new().worker("add").tags(&["sum"]).merger("sum").requires_charging(true)]).enqueue();
    });
    button("find work", move || {
        let done = find_work_with(WorkFilter::new().tags(&["sum"]).states(&[KILN_WORK_INFO_STATE_SUCCEEDED]));
        let adding: Vec<i32> = (0..done.count()).filter(|&i| done.worker(i) == "add").collect();
        said.set(format!("{} done, {} runs add, needs charging {}", done.count(), adding.len(), adding.iter().any(|&i| done.requirements(i).requires_charging)));
    });
    button("next time", move || {
        let hourly = || Work::new().worker("hourly").repeat_interval_millis(3_600_000);
        let id = start_work_with(hourly(), "system hourly", sys::kiln_existing_work_policy::KILN_EXISTING_WORK_POLICY_KEEP);
        update_work(&id, hourly().next_time_millis(9_000_000));
        let w = find_work_with(WorkFilter::new().ids(&[&id]));
        said.set(format!("every {}, changed {} times, cancelled {}", w.repeat_interval_millis(0), w.generation(0), if last_work_cancel_millis() != 0 { "before" } else { "never" }));
    });
}

fn browser(said: State<String>) {
    button("which browser", move || {
        said.set(format!("{}, else {}; {} {} {}, {}", browser_package().unwrap(), browser_package_with(&["org.other"], true).unwrap(), browser_has_private_tabs("com.browser"),
            browser_has_network_choice("com.browser"), browser_has_sign_in_tabs("com.browser"), browser_has_sign_in_tabs("org.other")));
    });
    let session = remember_browser_session_with(BrowserEvents::new()
        .on_warmed_up(move || said.set("warm".into()))
        .on_placed(move |p| said.set(format!("at {} {} {} {}, {}", p.left, p.top, p.right, p.bottom, p.state)))
        .on_other(move |name, values| {
            said.set(values.names().iter().fold(format!("{name}:"), |s, n| s + &format!(" {n} {}", values.number(n))));
        }), "");
    button("tell browser", move || {
        session.may_open_one_of(&["https://a.example", "https://b.example"]);
        session.set_toolbar_item(3, CustomTabIcon::new().drawable("star"), "Star");
        session.set_swipe_up_link(Some("app://more"));
        session.give_file("content://picture");
        let answer = session.command_with("count", [Extra::new().name("word").text("hello")]).unwrap();
        said.set(format!("{} letters of {} in {}", answer.number("letters"), answer.inside("of").unwrap().text("word").unwrap(), session.package().unwrap()));
    });
}

fn database(folder: String) {
    let words = remember_state(String::new());
    text(words.get()).test_tag("words");
    button("database", move || {
        let log = Arc::new(Mutex::new(Vec::new()));
        let (seed, later) = (format!("{folder}/seed.db"), format!("{folder}/later"));
        let (prepared, failed) = (log.clone(), log.clone());
        fn read(options: db::Options, then: impl FnOnce(String) + 'static) {
            Database::open(options).read(|c| c.query("SELECT text FROM word", &[], |r| r.get::<String>(0)),
                move |r| then(r.map_or_else(|e| e.to_string(), |all| all[0].clone())));
        }
        read(db::Options::new().path(&format!("{folder}/words.db"))
            .create_from_bytes(move || std::fs::read(&seed).unwrap())
            .on_open_prepackaged(move |_| { prepared.lock().unwrap().push("prepared"); Ok(()) }), move |first| {
            read(db::Options::new().path(&format!("{later}/words.db"))
                .on_create(|c| { c.execute("CREATE TABLE word (text TEXT)", &[])?; c.execute("INSERT INTO word VALUES ('opened')", &[]) })
                .on_open_failed(move |_| {
                    failed.lock().unwrap().push("at the second try");
                    std::fs::remove_file(&later).is_ok() && std::fs::create_dir(&later).is_ok()
                }), move |second| {
                let log = log.lock().unwrap();
                words.set(format!("{first} {}, {second} {}", log[0], log[1]));
            });
        });
    });
}

fn screens() {
    let way = remember_state(String::new());
    text(way.get()).test_tag("way");
    let c = nav::remember_controller();
    let told = move |what: &str, change: &sys::kiln_nav_change| {
        let one = format!("{what} {}>{};", change.from.to_str(), change.to.to_str());      // asked for more than once
        if change.from.to_str() != change.to.to_str() && !way.get().ends_with(&one) { way.set(way.get() + &one); }
    };
    button("note", move || c.navigate("note/7"));
    button("back", move || { c.pop_back_stack(); });
    button("link", move || { c.handle_link(DeepLink::new().action("share").mime_type("image/png")); });
    nav::host(c, "home", move |g| {
        g.composable("home", |_| text("home").test_tag("where"));
        g.composable_with("note/{id}", |e| text(format!("note {}", e.get_text("id"))).test_tag("where"), DestinationOptions::new()
            .choose_enter(move |change| { told("in", change); fade_in() })
            .choose_exit(move |change| { told("out", change); fade_out() }));
        g.composable_with("shared", |_| text("shared").test_tag("where"), DestinationOptions::new().links([DeepLink::new().action("share").mime_type("image/*")]));
    });
}

#[no_mangle]
pub extern "C" fn rust_system_screen(folder: *const std::ffi::c_char) {
    let folder = unsafe { std::ffi::CStr::from_ptr(folder) }.to_str().unwrap().to_string();
    let said = remember_state(String::new());
    column().content(move || {
        text(said.get()).test_tag("said");
        works(said);
        browser(said);
        database(folder.clone());
        screens();
    });
}
