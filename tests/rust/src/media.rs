// The screens of MediaScreen.h in Rust.
use kiln::paging::{self, LoadType, Status};
use kiln::*;
use std::sync::{Arc, Mutex};

#[track_caller]
fn label(s: impl std::fmt::Display, tag: &str) { text(s.to_string()).test_tag(tag); }
#[track_caller]
fn button(tag: &'static str, click: impl FnMut() + 'static) { text(tag).test_tag(tag).on_click(click); }

fn player_screen() {
    let player = remember_player();
    let session = remember_media_session_with(player, MediaSessionOptions::new().on_items_wanted(|wanted| {
        let id = wanted.at(0).id();
        if id == "nothing" { return; }
        for i in 0..3 {
            wanted.answer(MediaItem::new().uri(format!("https://a.test/{id}/{i}")).id(format!("{id}/{i}")).metadata(MediaMetadata::new().title(if i == 0 { "One" } else { "More" })));
        }
    }));
    let heard = remember_state(String::new());
    let started = remember_state(false);
    if !started.get() {
        started.set(true);
        player.set_items_with([
            MediaItem::new().uri("https://a.test/a").id("a").metadata(MediaMetadata::new().title("First")),
            MediaItem::new().uri("https://a.test/b").id("b").metadata(MediaMetadata::new().title("Second").artist("Us").track_number(2))
                .clip(MediaItemClippingConfiguration::new().start_position_ms(1000).end_position_ms(9000))
                .license(License::new().scheme("clearkey").url("https://keys.test").headers([LicenseHeader::new().name("X-Test").value("yes")]).multi_session(true)),
        ], 1, 500);
        player.set_playlist_details(MediaMetadata::new().title("a mix"));
        player.set_seek_steps(SeekSteps::new().back_ms(7000));
        player.set_audio_attributes(kiln::AudioAttributes::new().content_type(AudioContentType::Movie));
        player.set_volume(0.5);
        player.prepare();
        session.set_details(MediaMetadata::new().title("On the radio"));
        session.set_activity("app://now");
    }
    let hear = move |s: String| heard.set(format!("{}{s}, ", heard.get()));
    on_player_events(player, PlayerEvents::new()
        .on_item(move |i, why| if why == MediaItemTransitionReason::Seek { hear(format!("item {i} (seek)")) })
        .on_jump(move |j| if j.reason == DiscontinuityReason::Seek { hear(format!("{} to {} (seek)", j.from_index, j.to_index)) })
        .on_first_frame(move || hear("picture".into()))
        .on_error(move |code, message| hear(format!("{code} {message}"))));
    column().content(move || {
        let mix = player.playlist_details().title();
        match player.item() {
            Some(item) => {
                let about = item.about();
                label(format!("{} {} by {}, track {}, {} of {}, next {}, previous {}, {mix}", item.id(), about.title(), about.artist(), about.track_number().map_or("none".into(), |t| t.to_string()),
                    player.status().item_index + 1, player.item_count(), player.next_index(), player.previous_index()), "item");
            }
            None => label(format!("nothing, {mix}"), "item"),
        }
        let steps = player.seek_steps();
        label(format!("back {}, forward {}", steps.back_ms, steps.forward_ms), "steps");
        let tracks = player.tracks();
        let groups: Vec<String> = (0..tracks.count()).map(|g| {
            let formats: Vec<String> = (0..tracks.count_of(g)).map(|t| {
                let format = tracks.format(g, t);
                format!("{} {} {}", format.language(), format.numbers().bitrate, if tracks.is_track_selected(g, t) { "on" } else { "off" })
            }).collect();
            format!("{}: {}", tracks.id(g), formats.join(", "))
        }).collect();
        label(groups.join("; "), "tracks");
        let able = |command: PlayerCommand| if player.can(command) { "can" } else { "cannot" };
        label(format!("{} seek, {} set the device's volume", able(PlayerCommand::SeekToMediaItem), able(PlayerCommand::SetDeviceVolume)), "can");
        label(heard.get(), "heard");
        let status = player.status();
        label(if status.error_code != 0 { format!("{} {} at {}", status.error_code, player_error_name(status.error_code), status.error_time_ms) }
            else if status.is_live { format!("live, {} ms behind", player.live_settings().target_offset_ms) } else { "fine".into() }, "status");
        button("select", move || player.set_track_selection(TrackSelectionParameters::new().max_video_height(720).preferred_audio_languages(&["ja", "en"])
            .disabled_track_types([TrackType::Text]).overrides([TrackSelectionOverride::new().type_(TrackType::Audio).group_id("m1").track_indices(&[1])])));
        button("select more", move || {
            let mut now = player.track_selection();
            now.max_video_height = 480;
            player.set_track_selection(now);
        });
        button("previous", move || player.seek_to_previous_item());
        button("mute", move || player.set_muted(true));
        button("unmute", move || player.set_muted(false));
        button("window", move || player.set_video_window(0x40 as *mut _));
        button("clear", move || player.clear_items());
        subtitles(player).test_tag("subtitles").size(100, 40).bottom_padding_fraction(0.1);
        cue_subtitles().test_tag("own subtitles").size(100, 40).cues([Cue::new().text(&TextBuilder::new().text("Hello").build()).line(0.5)]);
    });
}

const GOOD: &str = "data:image/x-test;base64,Z29vZA==";

fn blue() -> ImageLoad {
    ImageLoad::new().model(GOOD).width(2).height(2).memory_key("blue").change_key("blue").change(|_, w, h| ImageBitmap::from_pixels(w, h, &vec![0xff0000ff; (w * h) as usize]).unwrap())
}

fn pictures() {
    let states = remember_state(String::new());
    let got = remember_state(String::new());
    let caches = remember_state(String::new());
    let memory_key = remember_state(String::new());
    let look = move || caches.set(if image_store_sizes().memory_bytes > 0 { "something" } else { "nothing" }.into());
    let size_of = |b: Option<ImageBitmap>| b.map_or("none".into(), |b| format!("{} x {}", b.width(), b.height()));
    #[track_caller]
    fn show(model: &str, tag: &'static str) {
        async_image_content().load(ImageLoad::new().model(model)).size(40, 40).content(move |scope| {
            let image = scope.image();
            match ImageLoadState::from(image.state()) {
                ImageLoadState::Success => {
                    async_image_of(scope).test_tag("picture");
                    let b = image.bitmap().unwrap();
                    label(format!("loaded {} x {}", b.width(), b.height()), tag);
                    // Content inside, which runs again without the content that was given the scope.
                    row().content(move || {
                        let late = remember_state(false);
                        button("late", move || late.set(!late.get()));
                        if late.get() { async_image_of(scope).test_tag("late picture"); }
                    });
                }
                ImageLoadState::Failed => label("failed", tag),
                _ => label("loading", tag),
            }
        });
    }
    column().content(move || {
        show(GOOD, "good");
        show("data:image/x-test;base64,YmFk", "bad");
        async_image_by_load().load(ImageLoad::new().model(GOOD).memory(ImageCaching::Off)).content_description("Plain").test_tag("plain").size(40, 40)
            .on_state(move |i| states.set(format!("{}{:?}, ", states.get(), ImageLoadState::from(i.state())).to_lowercase()));
        label(states.get(), "states");
        button("load", move || {
            image_load_start_with(blue(), move |i: *mut sys::kiln_loaded_image| {
                memory_key.set(i.memory_key());
                look();
                got.set(format!("{} blue, {}", size_of(i.bitmap()), if image_store_find(blue()).is_some() { "in the memory" } else { "gone" }));
            });
        });
        button("forget", move || if image_store_remove(memory_key.get()) && image_store_find(blue()).is_none() { got.set("forgotten".into()) });
        button("clear", move || { image_store_clear_memory(); look(); });
        label(got.get(), "got");
        label(caches.get(), "caches");
    });
}

fn surfaces() {
    let said = remember_state(String::new());
    let say = move |s: String| said.set(format!("{}{s}, ", said.get()));
    column().content(move || {
        external_surface().size(100, 50).buffer_size((64, 32)).is_opaque(false).is_secure(true).z_order(AndroidExternalSurfaceZOrder::OnTop)
            .on_created(move |window, w, h| if !window.is_null() { say(format!("made {w} x {h}")) })
            .on_changed(move |_, w, h| say(format!("now {w} x {h}")))
            .on_destroyed(move |_| say("gone".into()));
        embedded_external_surface().size(100, 50).transform(&[1.0, 0.0, 5.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0]);
        label(said.get(), "surface");
    });
}

fn stored() {
    let asked = remember_state(String::new());
    let all = remember(|| Arc::new(Mutex::new(Vec::<i32>::new()))).clone();
    let (reading, writing) = (all.clone(), all.clone());
    let list = paging::remember_remote_items(paging::Config::new().page_size(2).initial_load_size(2), true, move |load| {
        let all = reading.lock().unwrap();
        let last = all.len().saturating_sub(1) / 2 * 2; // it may have got shorter
        let from = load.key().map_or(0, |k| k.parse::<usize>().unwrap()).min(last);
        let previous = (from > 0).then(|| (from - 2).to_string());
        let next = (from + 2 < all.len()).then(|| (from + 2).to_string());
        load.finish(all.iter().skip(from).take(2).copied().collect::<Vec<_>>(), previous.as_deref(), next.as_deref());
    }, move |remote| match remote.kind() {
        LoadType::Prepend => remote.finish(true),
        LoadType::Refresh => {
            asked.set(asked.get() + "start over; ");
            *writing.lock().unwrap() = vec![0, 1];
            remote.finish(false);
        }
        LoadType::Append => {
            asked.set(format!("{}after {}; ", asked.get(), remote.last().map_or("nothing".into(), |n| n.to_string())));
            writing.lock().unwrap().extend([2, 3]);
            remote.finish(true);
        }
    });
    let s: Vec<String> = (0..list.count()).filter_map(|i| list.get(i as i32)).map(|n| n.to_string()).collect();
    column().content(move || {
        label(format!("{}, {}", s.join(" "), if list.status(LoadType::Append) == Status::Ended { "ended" } else { "more" }), "list");
        label(asked.get(), "asked");
        let all = all.clone();
        button("store", move || { all.lock().unwrap().push(9); list.reload(); });
        button("refresh", move || list.refresh());
    });
}

struct Own { player: *mut sys::kiln_player, session: *mut sys::kiln_media_session, heard: String, task: i64, ticks: i32 }
thread_local! { static OWN: std::cell::RefCell<Option<Own>> = const { std::cell::RefCell::new(None) } }
fn own<R>(f: impl FnOnce(&mut Own) -> R) -> R { OWN.with_borrow_mut(|o| f(o.as_mut().unwrap())) }

fn own_tick(task: &Task) {
    task.delay(1000, |next| {
        let done = own(|o| { o.ticks += 1; o.heard += &format!("{}, ", o.ticks); (o.ticks == 3).then_some(o.task) });
        if let Some(task) = done { task_stop(task); }
        own_tick(next)
    });
}

fn app_player() {
    if OWN.with_borrow(|o| o.is_none()) {
        let player = player_open();
        OWN.set(Some(Own { player, session: media_session_open(player), heard: String::new(), task: 0, ticks: 0 }));
        player.add_listener(PlayerEvents::new()
            .on_state(|s| own(|o| o.heard += match PlaybackState::from(s) { PlaybackState::Ready => "ready, ", PlaybackState::Buffering => "loads, ", _ => "other, " }))
            .on_playing(|playing| own(|o| o.heard += if playing { "plays, " } else { "stands still, " })));
        player.set_items([MediaItem::new().uri("https://a.test/own").id("own").metadata(MediaMetadata::new().title("Mine"))]);
        // A step runs once, and hands what it has to the next one.
        let words = String::from("moved");
        task_start(move |t| t.delay(0, move |t| t.next_frame(move |_, _| drop(words))));
        let task = task_start(own_tick);
        own(|o| o.task = task);
    }
    let (player, session, heard, ticks) = own(|o| (o.player, o.session, o.heard.clone(), o.ticks));
    column().content(move || {
        label(player.item().map_or("closed".into(), |i| i.id()), "own");
        label(&heard, "heard");
        button("close", move || { session.close(); player.close(); OWN.set(None); });
    });
    if ticks == 0 { side_effect(move || { player.prepare(); player.play(); }); }
}

#[unsafe(no_mangle)]
pub extern "C" fn rust_media_screens(part: i32) {
    match part {
        0 => player_screen(),
        1 => pictures(),
        2 => surfaces(),
        3 => stored(),
        _ => app_player(),
    }
}
