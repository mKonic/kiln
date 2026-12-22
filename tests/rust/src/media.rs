// The screens of MediaScreen.h in Rust.
use kiln::paging::{self, LoadType, Status};
use kiln::playback::{self, *};
use kiln::*;
use std::sync::{Arc, Mutex};

#[track_caller]
fn label(s: impl std::fmt::Display, tag: &str) { text(s.to_string()).test_tag(tag); }
#[track_caller]
fn button(tag: &'static str, click: impl FnMut() + 'static) { text(tag).test_tag(tag).on_click(click); }

fn player_screen() {
    let player = remember_player();
    let session = remember_media_session(player, None::<fn()>, None::<fn()>, true);
    let heard = remember_state(String::new());
    let started = remember_state(false);
    if !started.get() {
        started.set(true);
        set_items_with(player, [
            Item::new().uri("https://a.test/a").id("a").metadata(MediaMetadata::new().title("First")),
            Item::new().uri("https://a.test/b").id("b").metadata(MediaMetadata::new().title("Second").artist("Us").track_number(2))
                .clip(MediaItemClippingConfiguration::new().start_position_ms(1000).end_position_ms(9000))
                .license(License::new().scheme("clearkey").url("https://keys.test").headers([Header::new().name("X-Test").value("yes")]).multi_session(true)),
        ], 1, 500);
        set_playlist_details(player, MediaMetadata::new().title("a mix"));
        set_seek_steps(player, SeekSteps::new().back_ms(7000));
        set_attributes(player, playback::AudioAttributes::new().content_type(AudioContentType::Movie), false);
        player.set_volume(0.5);
        player.prepare();
        set_session_details(session, MediaMetadata::new().title("On the radio"));
        set_session_activity(session, "app://now");
        answer_requests(session, |wanted| {
            let id = wanted.at(0).id();
            if id == "nothing" { return; }
            for i in 0..3 {
                wanted.get_add(Item::new().uri(format!("https://a.test/{id}/{i}")).id(format!("{id}/{i}")).metadata(MediaMetadata::new().title(if i == 0 { "One" } else { "More" })));
            }
        });
    }
    let hear = move |s: String| heard.set(format!("{}{s}, ", heard.get()));
    while_playing(player, Events::new()
        .on_item(move |i, why| if why == MediaItemTransitionReason::Seek { hear(format!("item {i} (seek)")) })
        .on_jump(move |from, _, to, _, why| if why == DiscontinuityReason::Seek { hear(format!("{from} to {to} (seek)")) })
        .on_first_frame(move || hear("picture".into()))
        .on_error(move |code, message| hear(format!("{code} {message}"))));
    column().content(move || {
        let mix = playlist_details(player).title();
        match current_item(player) {
            Some(item) => {
                let about = item.about();
                label(format!("{} {} by {}, track {}, {} of {}, next {}, previous {}, {mix}", item.id(), about.title(), about.artist(), about.track_number().map_or("none".into(), |t| t.to_string()),
                    player.state().current_media_item_index + 1, item_count(player), next_index(player), previous_index(player)), "item");
            }
            None => label(format!("nothing, {mix}"), "item"),
        }
        let steps = seek_steps_of(player);
        label(format!("back {}, forward {}", steps.back_ms, steps.forward_ms), "steps");
        let tracks = tracks_of(player);
        let groups: Vec<String> = (0..tracks.count()).map(|g| {
            let formats: Vec<String> = (0..tracks.track_count(g)).map(|t| {
                let format = tracks.format(g, t);
                format!("{} {} {}", format.language(), format.numbers().bitrate, if tracks.is_track_selected(g, t) { "on" } else { "off" })
            }).collect();
            format!("{}: {}", tracks.id(g), formats.join(", "))
        }).collect();
        label(groups.join("; "), "tracks");
        let able = |command: PlayerCommand| if can(player, command) { "can" } else { "cannot" };
        label(format!("{} seek, {} set the device's volume", able(PlayerCommand::SeekToMediaItem), able(PlayerCommand::SetDeviceVolume)), "can");
        label(heard.get(), "heard");
        let status = status_of(player);
        label(if status.error_code != 0 { format!("{} {} at {}", status.error_code, error_name(status.error_code), status.error_time_ms) }
            else if status.is_live { format!("live, {} ms behind", live_settings_of(player).target_offset_ms) } else { "fine".into() }, "status");
        button("select", move || set_track_selection(player, TrackSelectionParameters::new().max_video_height(720).preferred_audio_languages(&["ja", "en"])
            .disabled_track_types(&[TrackType::Text.into()]).overrides([TrackSelectionOverride::new().type_(TrackType::Audio).group_id("m1").track_indices(&[1])])));
        button("select more", move || {
            let mut now = track_selection_of(player);
            now.max_video_height = 480;
            set_track_selection(player, now);
        });
        button("previous", move || seek_to_previous_item(player));
        button("mute", move || mute(player));
        button("unmute", move || unmute(player));
        button("window", move || set_video_window(player, 0x40 as *mut _));
        button("clear", move || clear_items(player));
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
    let look = move || caches.set(if current_image_cache_sizes().memory_bytes > 0 { "something" } else { "nothing" }.into());
    let size_of = |b: Option<ImageBitmap>| b.map_or("none".into(), |b| format!("{} x {}", b.width(), b.height()));
    #[track_caller]
    fn show(model: &str, tag: &'static str) {
        picture_content().load(ImageLoad::new().model(model)).size(40, 40).content(move |scope| {
            let image = scope.image();
            match ImageLoadState::from(image.state()) {
                ImageLoadState::Success => {
                    picture_of(scope).test_tag("picture");
                    let b = image.picture().unwrap();
                    label(format!("loaded {} x {}", b.width(), b.height()), tag);
                }
                ImageLoadState::Failed => label("failed", tag),
                _ => label("loading", tag),
            }
        });
    }
    column().content(move || {
        show(GOOD, "good");
        show("data:image/x-test;base64,YmFk", "bad");
        loaded_picture().load(ImageLoad::new().model(GOOD).memory(ImageCaching::Off)).content_description("Plain").test_tag("plain").size(40, 40)
            .on_state(move |i| states.set(format!("{}{:?}, ", states.get(), ImageLoadState::from(i.state())).to_lowercase()));
        label(states.get(), "states");
        button("load", move || {
            load_picture_with(blue(), move |i: *mut sys::kiln_loaded_image| {
                memory_key.set(i.memory_key());
                look();
                got.set(format!("{} blue, {}", size_of(i.picture()), if picture_in_memory(blue()).is_some() { "in the memory" } else { "gone" }));
            });
        });
        button("forget", move || if forget_image(memory_key.get()) && picture_in_memory(blue()).is_none() { got.set("forgotten".into()) });
        button("clear", move || { clear_image_memory(); look(); });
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

#[unsafe(no_mangle)]
pub extern "C" fn rust_media_screens(part: i32) {
    match part {
        0 => player_screen(),
        1 => pictures(),
        2 => surfaces(),
        _ => stored(),
    }
}
