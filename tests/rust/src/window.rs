//! The screen of capi/WindowScreen.h in Rust.
use kiln::platform::*;
use kiln::*;
use std::cell::Cell;
use sys::{kiln_haptic_feedback_type::*, kiln_key_gen_spec_algorithm::*, kiln_layout_direction::*, kiln_result_kind::*, kiln_swipe_edge::*, kiln_system_bar_style_mode::*, kiln_update_result::*, kiln_work_info_state::*};

thread_local! { static WAITING: Cell<*mut sys::kiln_platform_work_run> = const { Cell::new(std::ptr::null_mut()) }; }   // one run that waits for a click

#[track_caller]
fn button(name: &'static str, on_click: impl Fn() + Clone + 'static) { key(key_str(name), move || { text(name).test_tag(name).on_click(on_click.clone()); }); }

fn state(w: *mut sys::kiln_platform_work_list, i: i32) -> String {
    match w.state(i) {
        KILN_WORK_INFO_STATE_ENQUEUED => "enqueued".into(),
        KILN_WORK_INFO_STATE_RUNNING => format!("running at {}", w.progress(i).number("percent")),
        KILN_WORK_INFO_STATE_SUCCEEDED => format!("succeeded with {}", w.output(i).text("file").unwrap_or("nothing".into())),
        KILN_WORK_INFO_STATE_BLOCKED => "blocked".into(),
        _ => "ended".into(),
    }
}
fn bytes(all: Vec<u8>) -> String { all.iter().map(|b| format!(" {b}")).collect() }

#[no_mangle]
pub extern "C" fn rust_window_screen() {
    let said = remember_state(String::new());
    let say = move |s: String| said.set(s);
    text(said.get()).test_tag("said");

    column().content(|| {
        let d = current_device();
        text(format!("{} {} {}x{} {} {}", d.font_scale(), d.density_dpi(), d.width_dp(), d.height_dp(),
            if d.is_landscape() { "landscape" } else { "portrait" }, if d.is_dark() { "dark" } else { "light" })).test_tag("device");
        let outside = current_locales().join(" ");
        with_locales(&["ja-JP"]).content(move || { text(format!("{outside}, then {}", current_locales().join(" "))).test_tag("languages"); });
        with_density().density(Density::new().density(3)).content(|| {
            with_layout_direction(KILN_LAYOUT_DIRECTION_RTL).content(|| {
                with_touch_settings().settings(ViewConfiguration::new().touch_slop(40)).content(|| {
                    text(format!("{} px, {}, {} px to drag, {}", current_density().density,
                        if current_layout_direction() == KILN_LAYOUT_DIRECTION_RTL { "right to left" } else { "left to right" }, current_touch_settings().touch_slop,
                        if current_surroundings().window_width() > 100.0 && is_window_focused() && window_size().width > 0 { "wide" } else { "narrow" }) + if keys_held().has_ctrl() { ", ctrl" } else { "" }).test_tag("inside");
                });
            });
        });
    });

    column().content(move || {
        let screen = remember_screen();
        button("copy", move || {
            screen.copy_with("hello", "a note");
            let clip = screen.paste().unwrap();
            say(format!("{}, {}{}", clip.text().unwrap_or_default(), clip.label(), if screen.can_paste() && clip.has("text/plain") { ", plain" } else { "" }));
        });
        button("copy html", move || {
            screen.copy_html("<b>hello</b>", "hello");
            let clip = screen.paste().unwrap();
            say(format!("{}, {}", clip.html().unwrap_or_default(), clip.text().unwrap_or_default()));
        });
        button("clear", move || { screen.clear_clipboard(); say(if screen.paste().is_some() || screen.can_paste() { "something" } else { "nothing" }.into()); });
        button("feel", move || screen.feel(KILN_HAPTIC_FEEDBACK_TYPE_LONG_PRESS));
        button("hide bars", move || screen.hide_system_bars());
        button("show bars", move || screen.show_system_bars());
        button("icons", move || {
            screen.set_system_bar_icons(true, false);
            let dark = || SystemBarStyle::new().mode(KILN_SYSTEM_BAR_STYLE_MODE_DARK);
            screen.style_system_bars(dark(), dark());
        });
    });
    column().content(move || {
        with_links_opened_by(move |uri: &str| say(format!("opened {uri}"))).content(move || {
            let screen = remember_screen();
            button("link", move || screen.open_uri("https://example.com"));
        });
        let secure = remember_state(false);
        secure_window_with(secure.get());
        button("secure", move || secure.set(!secure.get()));
        let ready = remember_state(false);
        report_drawn_when(move || ready.get());
        button("ready", move || ready.set(true));
        on_trim_memory(move |level| say(format!("trim {level}")));

        let typed = remember_state(String::new());
        let typing = remember_typed_input(TypedInputOptions::new().keyboard(sys::kiln_keyboard_type::KILN_KEYBOARD_TYPE_URI).action(sys::kiln_ime_action::KILN_IME_ACTION_GO)
            .on_text(move |text, _| typed.set(typed.get() + &text))
            .on_delete(move |before: i32, after: i32| say(format!("less {before} {after}")))
            .on_action(move |a| say(if a == sys::kiln_ime_action::KILN_IME_ACTION_GO { "go" } else { "other" }.into())));
        typing.set_text(typed.get(), 4, 4);
        text(typed.get()).test_tag("typed");
        button("type", move || if typing.is_active() { typing.stop() } else { typing.start() });

        let back = remember_back_gesture(BackGestureOptions::new().on_back(move || say("went back".into())).on_cancelled(move || say("stayed".into()))
            .current(Place::new().title("Note")).before([Place::new().title("Notes")]));
        text(if back.in_progress() {
            format!("{} from the {} at {}", back.progress(), if back.edge() == KILN_SWIPE_EDGE_RIGHT { "right" } else { "left" }, back.touch().x)
        } else { "still".into() }).test_tag("back");
    });

    column().content(move || {
        let saved = remember_state(false);
        let settings = open_settings("window-rust");
        let mut s = format!("{} names", settings.names().len());
        if settings.has("tags") {
            s += &format!(", {},{}{}, {}", settings.texts("tags").join(" "), bytes(settings.bytes("bytes")), if saved.get() { ", saved" } else { "" },
                Preferences::open("window-rust").i64("count", 0));
        }
        text(if settings.is_loaded() { s } else { "not read".into() }).test_tag("settings");
        button("edit", move || settings.edit_with(|c| {
            c.set_texts("tags", &["b", "a", "b"]);
            c.set_bytes("bytes", &[7, 8]);
            c.set_number("count", c.number_with("count", 1) + 1);
            c.set_text("name", c.text("name").unwrap_or("Ada".into()));
            c.set_flag("gone", true);
            c.remove("gone");
        }, move |ok: bool| saved.set(ok)));
        let file = open_stored_text_with("window-rust.json", "[]");
        text(file.text()).test_tag("file").on_click(move || file.update(|now| format!("{}x]", &now[..now.len() - 1])));
        button("key", move || {
            let made = make_key("notes", KeyGenSpec::new().algorithm(KILN_KEY_GEN_SPEC_ALGORITHM_EC));
            let there = has_key("notes");
            let public = bytes(public_key("notes"));
            delete_key("notes");
            say(format!("{}, {},{public}, {}", if made { "made" } else { "refused" }, if there { "there" } else { "not there" }, if has_key("notes") { "there" } else { "gone" }));
        });
    });

    column().content(move || {
        let works = remember_state(String::new());
        on_work(WorkFilter::new().tags(&["sync"]), move |w| {
            works.set(format!("{}:{}", w.count(), (0..w.count()).map(|i| format!(" {}", state(w, i))).collect::<String>()));
        });
        text(works.get()).test_tag("works");
        button("work", || {
            register_work("window fetch", |run| {
                run.set_progress([Extra::new().name("percent").number(50)]);
                WAITING.set(run);
            });
            register_work("window show", |run| {
                run.finish_with(KILN_RESULT_KIND_SUCCESS, [Extra::new().name("file").text(format!("got {}", run.input().text("file").unwrap_or("nothing".into())))]);
            });
            begin_work_with([Work::new().worker("window fetch").tags(&["sync"]).input([Extra::new().name("what").text("cat"), Extra::new().name("times").number(3)])],
                "window", sys::kiln_existing_work_policy::KILN_EXISTING_WORK_POLICY_KEEP)
                .then([Work::new().worker("window show").tags(&["sync"])]).enqueue();
        });
        button("finish", move || {
            let run = WAITING.get();
            say(format!("attempt {}, {}, {}, {}", run.attempt(), run.input().text("what").unwrap_or_default(), run.input().number("times"), run.tags().join(" ")));
            if run.attempt() == 0 { run.finish(KILN_RESULT_KIND_RETRY) }
            else { run.finish_with(KILN_RESULT_KIND_SUCCESS, [Extra::new().name("file").text("cat.png")]) }
        });
        button("periodic", move || {
            let id = start_work_with(Work::new().worker("window show").repeat_interval_millis(3_600_000), "window hourly", sys::kiln_existing_work_policy::KILN_EXISTING_WORK_POLICY_KEEP);
            let state = || find_work_with(WorkFilter::new().ids(&[&id])).state(0);
            let there = state() == KILN_WORK_INFO_STATE_ENQUEUED;
            let updated = update_work(&id, Work::new().worker("window fetch").repeat_interval_millis(7_200_000)) == KILN_UPDATE_RESULT_APPLIED_IMMEDIATELY;
            cancel_work_by_id(&id);
            say(format!("{}, {}, {}", if there { "enqueued" } else { "not there" }, if updated { "updated" } else { "not updated" },
                if state() == KILN_WORK_INFO_STATE_CANCELLED { "cancelled" } else { "still there" }));
        });
        let alarms = pending_alarms();
        text(format!("{}: {} {} {}{}", alarms.count(), alarms.name(0), alarms.time_millis(0), alarms.payload(0), if alarms.is_exact(0) { " exact" } else { "" })).test_tag("alarms");
    });
}
