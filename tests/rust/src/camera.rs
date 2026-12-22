// The screens of CameraScreen.h in Rust.
use kiln::capture::{self, *};
use kiln::platform::*;
use kiln::*;
use std::cell::RefCell;
use std::rc::Rc;
use std::sync::atomic::{AtomicI64, Ordering};
use std::sync::Arc;

#[track_caller]
fn label(s: impl std::fmt::Display, tag: &str) { text(s.to_string()).test_tag(tag); }
#[track_caller]
fn button(tag: &'static str, click: impl FnMut() + 'static) { text(tag).test_tag(tag).on_click(click); }
fn size(s: sys::kiln_int_size) -> String { format!("{}x{}", s.width, s.height) }
fn rates(r: sys::kiln_capture_frame_rates) -> String { format!("{}-{}", r.minimum, r.maximum) }
fn state(status: *mut sys::kiln_capture_camera_status) -> &'static str {
    match status.r#type().into() { CameraStateType::Open => "open", CameraStateType::Opening => "opening", _ => "not open" }
}
fn add_to(heard: State<String>) -> impl Fn(String) + Copy + 'static { move |s| heard.set(format!("{}{s}, ", heard.get())) }

fn picture_screen() {
    let heard = remember_state(String::new());
    let present = remember_state(String::new());
    let hear = add_to(heard);
    let camera = capture::remember_camera("0", capture::CameraOptions::new()
        .pictures(StillOptions::new().jpeg_quality(80).picture_size(SizeChoice::new().rank(|s, _| 10000 - s.width)))
        .analysis(capture::AnalysisOptions::new().target_size((1280, 720))));
    on_camera_presence(move |id, here| present.set(format!("{}{}{} ", present.get(), if here { "+" } else { "-" }, &*id)));
    column().content(move || {
        let all: String = camera_ids().iter().map(|id| {
            let n = camera_of(id).unwrap().numbers();
            format!("{id} {} {}, ", if n.facing == LensFacing::Front { "front" } else { "back" }, n.sensor_orientation)
        }).collect();
        label(format!("{all}sound {}", if must_play_shutter_sound() { "yes" } else { "no" }), "cameras");
        let details = details_of(camera);
        let n = details.numbers();
        label(format!("{}; {}; zoom {} to {}; with {}", details.sizes(SizesOf::Preview).into_iter().map(size).collect::<Vec<_>>().join(" "),
            (0..details.frame_rate_count()).map(|i| rates(details.frame_rate_at(i))).collect::<Vec<_>>().join(" "), n.min_zoom_ratio, n.max_zoom_ratio, details.pairs_with().join(" ")), "can");
        label(format!("{:.2}", linear_zoom_of(zoom_ratio_of(0.5, 1, 8), 1, 8)), "zoom");
        label(format!("{}, {}", state(status_of(camera)), size(output_of(camera, CameraOutput::Jpeg).buffer_size)), "state");
        label(heard.get(), "heard");
        label(present.get(), "present");
        button("clear", move || heard.set(String::new()));
        button("focus", move || {
            start_focus(camera, [FocusPoint::new().x(0.25).exposure(false).white_balance(false)], FocusOptions::new().cancel_after_ms(0), |_, _| {});
            start_focus(camera, [] as [FocusPoint; 0], FocusOptions::new(), move |_, error| hear(if error.is_empty() { "tried" } else { "no points: cannot" }.into()));
        });
        button("bytes", move || take_picture(camera, PictureOptions::new(), PictureEvents::new().on_started(move || hear("started".into())).on_done(move |r| {
            hear(format!("{} bytes", r.jpeg().len()));
            hear(format!("turn {}", r.rotation_degrees()));
        })));
        button("write", move || {
            let wrote = Arc::new(AtomicI64::new(0));
            let write = wrote.clone();
            take_picture(camera, PictureOptions::new().place(PicturePlace::new().write(move |b| { write.store(b.size(), Ordering::SeqCst); true })), PictureEvents::new().on_done(move |r| {
                if !r.ok() { return hear(format!("failed: {}", r.message())); }
                hear(format!("wrote {}", wrote.load(Ordering::SeqCst)));
                hear(format!("{} bytes", r.jpeg().len()));
            }));
        });
        button("gallery", move || take_picture(camera, PictureOptions::new().place(PicturePlace::new().gallery(GalleryEntry::new().values([
            GalleryValue::new().column("_display_name").text("a.jpg"),
            GalleryValue::new().column("is_favorite").kind(GalleryValueKind::Bool).integer(1),
        ]))), PictureEvents::new().on_done(move |r| hear(r.saved_uri()))));
        button("look", move || set_analyzer(camera, move |f| {
            let sum: i32 = f.plane_bytes(0).iter().map(|b| *b as i32).sum();
            let s = format!("{} at {}, {} planes, {sum} and {}, turn {}", size(f.size()), f.timestamp_nanos(), f.plane_count(), f.plane_bytes(2)[1], f.rotation_degrees());
            post(move || hear(s));
        }));
    });
}

fn recording_screen() {
    let heard = remember_state(String::new());
    let effect = remember_state("off".to_string());
    let recording = remember(|| Rc::new(RefCell::new(None::<Recording>)));
    let hear = add_to(heard);
    let over = remember_overlay(OverlayTargets::new().video(false), |f| {
        if f.timestamp_nanos() != 50 { return false; }
        f.draw_over(|d| d.draw_rect(argb(0xffff0000), 0.0, 0.0, 2.0, 2.0, None));
        true
    });
    let camera = capture::remember_camera("0", capture::CameraOptions::new()
        .video(VideoOptions::new().qualities(&[Quality::Fhd.into()]).video_bitrate(5_000_000).sound_steps([
            SoundStep::new().on_start(|f| { f.channels = 1; true }).on_sound(|s| s.replace_with(&s.bytes().chunks_exact(4).flat_map(|c| [c[0], c[1]]).collect::<Vec<u8>>())),
        ]))
        .effects([Effect::new().video(true).on_start(move |s| {
            effect.set(if s.for_video() && !s.for_preview() && !s.output().is_null() { "on" } else { "wrong" }.into());
            0x40 as *mut std::ffi::c_void
        })])
        .overlays(&[over]));
    column().content(move || {
        viewfinder(camera).size(100, 100);
        label(state(status_of(camera)), "status");
        label(heard.get(), "heard");
        label(effect.get(), "effect");
        let (start, pause, stop) = (recording.clone(), recording.clone(), recording.clone());
        button("record", move || *start.borrow_mut() = Some(start_recording(camera, capture::RecordingOptions::new().file("/tmp/a.mp4").with_sound(true).max_duration_ms(2000)
            .location(RecordingLocation::new().latitude(35.5).longitude(139.0)), move |e| hear(match e.r#type().into() {
                VideoRecordEventType::Start => "start".into(),
                VideoRecordEventType::Pause => "pause".into(),
                VideoRecordEventType::Resume => "resume".into(),
                VideoRecordEventType::Status => format!("{} ns {} bytes{}", e.duration_nanos(), e.bytes(), if e.audio_state() == RecordingStatsAudioState::Active { " with sound" } else { "" }),
                _ => if e.error() == VideoRecordEventError::None { format!("saved {}", e.output_uri()) } else { format!("failed {}", e.message()) },
            }))));
        button("pause", move || pause.borrow().as_ref().unwrap().pause());
        button("stop", move || stop.borrow().as_ref().unwrap().stop());
    });
}

fn flash_screen() {
    let heard = remember_state(String::new());
    let ticket = remember_state(0u64);
    let hear = add_to(heard);
    let camera = capture::remember_camera("1", capture::CameraOptions::new()
        .pictures(StillOptions::new().flash_mode(FlashMode::Screen).on_screen_flash(move |_, t| { ticket.set(t); hear("light".into()) }).on_screen_flash_end(move || hear("dark".into())))
        .effects([Effect::new().pictures(true).on_picture(|_, _| ImageBitmap::from_pixels(7, 2, &[0xff0000ff; 14]).unwrap())]));
    column().content(move || {
        label(heard.get(), "heard");
        button("lit", move || screen_flash_ready(ticket.get()));
        button("take", move || take_picture(camera, PictureOptions::new(), PictureEvents::new().on_done(move |r| hear(if r.ok() { format!("{} wide", r.jpeg()[2]) } else { r.message() }))));
    });
}

fn pair_screen() {
    let heard = remember_state(String::new());
    let hear = add_to(heard);
    let options = || capture::CameraOptions::new().pictures(StillOptions::new());
    let pair = remember_camera_pair("0", options(), "1", options());
    let wrong = remember_camera_pair("0", options(), "0", options());
    column().content(move || {
        label(if pair.is_open() { "two".into() } else { pair.error() }, "pair");
        label(if wrong.is_open() || wrong.error().is_empty() { "two" } else { "cannot" }, "not a pair");
        label(heard.get(), "heard");
        button("take", move || take_picture(pair.second(), PictureOptions::new(), PictureEvents::new().on_done(move |r| hear(format!("{} bytes", r.jpeg().len())))));
    });
}

fn mix_screen() {
    let small = || CameraCompositionSettings::new().scale_x(0.25).scale_y(0.25).z_order(1);
    let mix = remember_camera_mix("0", "1", MixOptions::new().second(small()));
    let recording = remember(|| Rc::new(RefCell::new(None::<Recording>)));
    column().content(move || {
        mix_viewfinder(mix).size(100, 100);
        label(if mix.is_open() { state(mix.status()).into() } else { mix.error() }, "mix");
        button("place", move || { mix.set_places(CameraCompositionSettings::new(), small().offset_x(0.5)); });
        let recording = recording.clone();
        button("record", move || *recording.borrow_mut() = Some(mix.start_recording(capture::RecordingOptions::new().file("/tmp/mix.mp4"), |_| {})));
    });
}

fn feature_screen() {
    let ask = |width: i32| {
        let can = can_open("0", SessionQuestion::new().streams([SessionStream::new().kind(CameraSessionStreamKind::Jpeg).stream_size((width, 480))]));
        if can == CameraSessionSupport::Supported { "yes" } else { "no" }
    };
    let camera = capture::remember_camera("0", capture::CameraOptions::new()
        .required([Feature::new().kind(FeatureKind::FrameRates).min_frame_rate(15).max_frame_rate(15)]));
    column().content(move || {
        label(format!("{}, {}", ask(640), ask(5000)), "asked");
        status_of(camera);
        label((0..selected_feature_count(camera)).map(|i| selected_feature_at(camera, i)).map(|f| format!("{}-{}", f.min_frame_rate, f.max_frame_rate)).collect::<String>(), "has");
    });
}

fn speech_screen() {
    let speaker = remember_text_to_speech();
    let recognizer = remember_speech_recognizer(false);
    let heard = remember_state(String::new());
    let listening = remember_state(String::new());
    column().content(move || {
        label(heard.get(), "heard");
        label(listening.get(), "listening");
        button("voices", move || {
            let voices = speech_voices_of(speaker);
            let all: Vec<String> = (0..voices.count()).map(|i| voices.at(i))
                .map(|v| format!("{} {} {}{}", v.name(), v.language(), v.quality(), if v.requires_network() { " online" } else { "" })).collect();
            let can = |l: &str| if speech_language_availability(speaker, l) as i32 >= 0 { "yes" } else { "no" };
            heard.set(format!("{}; {}; {} {}; German {}, French {}", all.join(", "), speech_languages(speaker).join(" "), speech_engine(speaker), default_speech_language(speaker), can("de-DE"), can("fr-FR")));
        });
        button("say", move || {
            set_speech_use(speaker, SpeechUse::Alarm);
            set_speech_voice(speaker, "bob");
            say_with(speaker, "hello", SpeechOptions::new().flush(true).id("one").volume(0.5).pan(-1));
            say_nothing(speaker, 300);
        });
        button("listen", move || {
            heard.set(String::new());
            listen(recognizer, ListenOptions::new().language("ja-JP").max_results(3).prefer_offline(true).complete_silence_ms(900),
                ListenEvents::new().on_ready(move || heard.set("ready".into())).on_heard(move |h| {
                    let all: String = h.candidates().iter().zip(h.confidences()).map(|(c, sure)| format!(", {c} {sure:.2}")).collect();
                    heard.set(heard.get() + &all);
                }));
            listening.set(if listening_state(recognizer) == RecognizerState::Starting { "starting" } else { "something else" }.into());
        });
    });
}

#[no_mangle]
pub extern "C" fn rust_camera_screens(part: i32) {
    match part {
        0 => picture_screen(),
        1 => recording_screen(),
        2 => flash_screen(),
        3 => pair_screen(),
        4 => mix_screen(),
        5 => feature_screen(),
        6 => speech_screen(),
        _ => {}
    }
}
