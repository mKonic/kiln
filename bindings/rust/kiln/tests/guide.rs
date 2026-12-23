//! The examples of docs/rust.md, shown and used: each does what the guide says. tools/docs-check --examples
//! writes guide/examples.rs from the page.
#[allow(dead_code, unused_must_use)]
#[path = "guide/examples.rs"]
mod examples;

use examples::*;
use kiln::test::{run, Test};
use kiln::*;

/// Several at once, one above the other, in the Material theme.
fn show<R: 'static>(t: &Test, content: impl FnMut() -> R + 'static) {
    let content = std::rc::Rc::new(std::cell::RefCell::new(content));
    t.show(move || {
        let content = content.clone();
        m3::theme().content(move || {
            let content = content.clone();
            column().fill().content(move || { (content.borrow_mut())(); });
        });
    });
}

#[test]
fn states() {
    run(|t| {
        show(t, || { state::greeting("Ada"); state::counter(); state_2::tabs(); });
        t.text("Hello, Ada").assert_exists();
        t.text("Pressed 0 times").click();
        t.text("Pressed 1 times").assert_exists();
        t.text("Tab 0, 1 seen").click();
        t.text("Tab 1, 2 seen").assert_exists();
    });
}

#[test]
fn the_first_app() {
    run(|t| {
        t.show(|| m3::theme().content(the_first_app::counter_screen));
        t.text("Add").click();
        t.text("Pressed 1 times").assert_exists();
        t.text("Row 0").assert_exists();
    });
}

#[test]
fn effects_and_tasks() {
    run(|t| {
        t.stop_clock();
        show(t, || { effects::clock(); effects_2::listening("news"); work_from_other_threads::search(); });
        t.text("Running for 0 s").assert_exists();
        t.advance(2100);
        t.text("Running for 2 s").assert_exists();
        t.text("Type to search").assert_exists();
    });
    run(|t| {
        t.show(effects_3::feed);
        t.text("Row 0").assert_exists();
        t.text("Back to top").click();
        t.text("Row 0").assert_exists();
    });
}

#[test]
fn layouts() {
    run(|t| {
        show(t, || { layout::person(); layout::playing(); flow_layouts_and_grids::tags(); flow_layouts_and_grids::form(); });
        let (name, online) = (t.text("Ada Lovelace").at(0).bounds(), t.text("Online").bounds());
        assert_eq!((name.left, online.left), (68.0, 68.0));   // 16 + 40 + 12
        assert!(online.top >= name.bottom);
        t.text("Now playing").assert_exists();
        assert!(t.text("C++").bounds().left > t.text("Vulkan").bounds().right);
        assert_eq!(t.text("Ada Lovelace").at(1).bounds().left, 88.0);
        assert!(t.text("Note").bounds().top > t.text("Name").bounds().top);
    });
}

#[test]
fn lists() {
    run(|t| { t.show(scrolling_and_lazy_lists::lines); assert!(t.text("Line 49").scroll_to().is_shown()); });
    run(|t| {
        t.show(scrolling_and_lazy_lists::contacts);
        t.text("Contacts").assert_exists();
        t.text("Grace").assert_exists();
    });
    run(|t| { t.show(scrolling_and_lazy_lists::cells); assert_eq!(t.text("Cell 0").bounds().top, t.text("Cell 1").bounds().top); });
    run(|t| { t.show(scrolling_and_lazy_lists::pages); t.text("Page 0").assert_exists(); });
    run(|t| { t.show(scrolling_and_lazy_lists_2::long_list); t.text("Row 0").assert_exists(); });
}

#[test]
fn constraints() {
    run(|t| {
        t.show(constraints_and_motion::contact);
        assert_eq!(t.text("Ada Lovelace").bounds().left, 76.0);   // 16 + 48 + 12
    });
    run(|t| {
        t.show(constraints_and_motion::note);
        let (title, body) = (t.text("Notes").bounds(), t.text_part("Constraint sets").bounds());
        assert_eq!((title.left, title.top, body.top), (16.0, 16.0, title.bottom + 8.0));
    });
    run(|t| { t.show(constraints_and_motion_2::growing); });
    run(|t| { t.show(|| constraints_and_motion_3::opening(0.5)); });
}

#[test]
fn texts() {
    run(|t| {
        show(t, || { text::texts(); text::styled(); text::links(); text::fonts(); text::selectable(); text_2::highlighted(); });
        t.text("Mix bold and marked text.").assert_exists();
        t.text("0 taps").assert_exists();
        t.text("Downloaded").assert_exists();
        t.text("This one is not.").assert_exists();
        t.text("a highlight across a line break and a pill").assert_exists();
    });
}

#[test]
fn animations() {
    run(|t| {
        show(t, || {
            let visible = remember_state(true);
            m3::button().label("Turn").on_click(move || visible.set(!visible.get()));
            animation::blob(); animation::fading(visible.get()); animation::more(); animation::switching(); animation::widening();
            animation_2::appearing(visible.get()); animation_3::heart(visible.get()); animation_3::reset();
        });
        t.text("Tap to open").click();
        t.text("More text appears here.").assert_exists();
        t.text("0").click();
        t.text("1").assert_exists();
        t.text("Turn").click();
        t.text("Reset").click();
        assert_eq!(t.text("Drag").bounds().left, 0.0);
    });
    run(|t| {
        t.stop_clock();
        show(t, animation_3::waiting);
        t.advance(500);
        t.text("Loading").assert_exists();
    });
    run(|t| {
        show(t, shared_elements::title);
        let small = t.text("Title").bounds();
        t.text("Title").click();
        assert!(t.text("Title").bounds().bottom > small.bottom);
    });
    run(|t| { show(t, particles::celebrate); t.text("Celebrate").click(); });
    run(|t| { t.show(|| particles_2::looked_into(|| { kiln::text("Inside"); })); t.text("Inside").assert_exists(); });
}

#[test]
fn touches_and_fields() {
    run(|t| {
        show(t, || { interaction::like(); interaction::picture(); accessibility::avatar(); focus_and_text_fields::save(true); interaction::map(); });
        t.text("Like").click();
        t.text("Liked").assert_exists();
        t.content_description("Profile picture").assert_exists();
    });
    run(|t| {
        show(t, focus_and_text_fields::name_form);
        t.text_part("Name").at(0).type_text("Ada");
        t.text("Hello, Ada").assert_exists();
    });
}

#[test]
fn navigates() {
    for app in [navigation::app as fn(), navigation_2::app] {
        run(move |t| {
            t.show(app);
            let (open, item) = if t.text("Open item 42").exists() { ("Open item 42", "Item 42") } else { ("Open item 7", "Item 7") };
            t.text(open).click();
            t.text(item).assert_exists();
            t.text(open).assert_gone();
        });
    }
}

#[test]
fn material() {
    run(|t| {
        t.show(|| material_3::app_theme(|| { m3::text("Themed"); }));
        t.text("Themed").assert_exists();
    });
    run(|t| {
        show(t, || {
            let added = remember_state(0);
            material_3_4::form(false, || {}, move || added.set(added.get() + 1));
            m3::text(format!("{} added", added.get()));
            material_3_4::beach();
            material_3_4::profile("https://example.com/ada.png");
            resources::header(3, 1.5);
            material_3_2::title("Ada");
            drawing::ring();
        });
        assert!(!t.text("Submit").is_enabled());
        t.content_description("Add").click();
        t.text("Ada").assert_exists();
        t.text("1 added").assert_exists();
        t.content_description("Profile picture").assert_exists();
    });
}

#[test]
fn data() {
    run(|t| {
        show(t, || {
            files_data_and_network::dark_theme();
            files_data_and_network::signed_in("secret");
            m3::text(files_data_and_network::token().unwrap_or_default());
        });
        t.text("Larger").click();
        t.text("secret").assert_exists();
    });
    run(|t| {
        show(t, || {
            let db = remember(|| files_data_and_network_2::open_notes()).clone();
            files_data_and_network_2::titles(&db);
            m3::button().label("New").on_click(move || files_data_and_network_2::add_note(&db, "Milk".into()));
        });
        t.text("New").click();
        t.text("Milk").at(0).wait();
    });
    run(|t| {
        t.show(files_data_and_network_3::notes);
        t.text("Note 0").wait();
        t.text("N").assert_exists();
        assert_eq!(t.text("N").count(), 1);   // one heading for all that begin so
    });
    run(|t| {
        t.answer("https://example.com/notes.json", 200, "[1, 2]");
        t.answer("https://example.com/notes", 201, "");
        t.answer("https://example.com/cover.jpg", 200, "a picture");
        show(t, || {
            let (notes, saved, progress) = (remember_state(String::new()), remember_state(false), remember_state(0f32));
            launched_effect(&[0], move |_| {
                files_data_and_network_4::load_notes(notes);
                files_data_and_network_4::save_note("{}", "token", saved);
                files_data_and_network_4::fetch_cover(&format!("{}/guide-cover.jpg", cache_dir()), progress);
            });
            kiln::text(format!("{} {} {}", notes.get(), saved.get(), progress.get()));
        });
        t.text("[1, 2] true 1").wait();
    });
    for (status, says) in [(404, "the server says 404"), (0, "no answer: ")] {
        run(move |t| {
            t.answer("https://example.com/notes.json", status, "");
            t.show(|| {
                let notes = remember_state(String::new());
                launched_effect(&[0], move |_| files_data_and_network_4::load_notes(notes));
                kiln::text(notes.get());
            });
            t.text_part(says).wait();
        });
    }
}

#[test]
fn glass_controls() {
    run(|t| {
        show(t, || {
            let deleted = remember_state(false);
            examples::glass::more(move || deleted.set(true));
            examples::glass::pieces();
            examples::glass::playing();
            kiln::text(if deleted.get() { "Deleted" } else { "Kept" });
        });
        t.text("In this look").assert_exists();
        t.text("Now playing").assert_exists();
        t.text("More").click();
        t.text("Delete").click();
        t.text("Deleted").assert_exists();
        t.text("Share").assert_gone();
    });
}

/// What Android has and a computer has not is no reason to fail there.
#[test]
fn device_features_without_the_device() {
    run(|t| {
        t.sound("asset:///*", 3000);
        t.permission("android.permission.RECORD_AUDIO", true);
        t.picks(&["file:///tmp/picked.txt"]);
        show(t, || {
            let (unlocked, query, said) = (remember_state(false), remember_state(String::new()), remember_state(String::new()));
            android::feed(unlocked);
            launched_effect(&[0], |_| {
                android::shortcuts_and_chats("42", "Ada");
                notifications::notify_synced(3);
                notifications::notify_chat();
                notifications::notify_message("42", "Ada", "Lunch?", 1_700_000_000_000);
                background_work_and_alarms::remind_at(i64::MAX / 2, "Later");
                tests_and_logging::loaded(3, 1.5);
            });
            device_features::unlock(unlocked);
            device_features::place();
            device_features::tilt();
            device_features::sign_in("ada".into(), "secret".into());
            device_features::search_by_voice(query);
            other_apps_and_files::open_document();
            playing_media_2::player_screen();
            camera::photo(said);
            surfaces_and_views::an_ad();
        });
        for button in ["Unlock", "Sign in", "Save password", "Speak", "Read aloud", "Picture-in-picture", "Open a document"] { t.text(button).click(); }
        t.text("file:///tmp/picked.txt").assert_exists();
    });
}

#[test]
fn media() {
    run(|t| {
        t.stop_clock();
        t.sound("*", 3000);
        show(t, playing_media::clip);
        t.text("0 s").assert_exists();
        t.advance(4000);
        t.text("3 s, done").assert_exists();
    });
    run(|t| {
        t.sound("*", 3000);
        show(t, || {
            let player = remember_player();
            launched_effect(&[0], move |_| { playing_media::live(player); playing_media_2::start_playing(true); playing_media::episodes(player) });
            m3::text(if player.status().is_playing { "Playing" } else { "Waiting" });
        });
        t.text("Playing").wait();
    });
    run(|t| {
        t.stop_clock();
        t.sound("*", 3000);
        show(t, || {
            let player = remember_player();
            playing_media::film(player);
            m3::text(format!("{} s", player.status().position_ms / 1000));
        });
        t.advance(2100);
        t.text("2 s").assert_exists();
    });
}
