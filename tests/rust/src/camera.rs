// The screens of CameraScreen.h in Rust.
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
fn rates(r: sys::kiln_frame_rates) -> String { format!("{}-{}", r.min, r.max) }
fn state(status: sys::kiln_camera_state) -> &'static str {
    match status.type_.into() { CameraStateType::Open => "open", CameraStateType::Opening => "opening", _ => "not open" }
}
fn add_to(heard: State<String>) -> impl Fn(String) + Copy + 'static { move |s| heard.set(format!("{}{s}, ", heard.get())) }

fn picture_screen() {
    let vendor = ExtensionMode::Vendor(79);
    assert_eq!(ExtensionMode::from(sys::kiln_extension_mode::from(vendor)), vendor);
    let heard = remember_state(String::new());
    let present = remember_state(String::new());
    let hear = add_to(heard);
    let camera = kiln::remember_camera_with("0", kiln::CameraOptions::new()
        .images(ImageCaptureOptions::new().jpeg_quality(80).image_size(CameraSizeChoice::new().rank(|s, _| 10000 - s.width)))
        .analysis(kiln::ImageAnalysisOptions::new().target_size((1280, 720))), ());
    on_camera_presence(move |id, here| present.set(format!("{}{}{} ", present.get(), if here { "+" } else { "-" }, &*id)));
    column().content(move || {
        let all: String = camera_ids().iter().map(|id| {
            let n = camera_details_of(id).unwrap().numbers();
            format!("{id} {} {}, ", if n.facing == LensFacing::Front { "front" } else { "back" }, n.sensor_orientation)
        }).collect();
        label(format!("{all}sound {}", if camera_must_play_shutter_sound() { "yes" } else { "no" }), "cameras");
        let details = camera_details_of("0").unwrap();
        let n = details.numbers();
        label(format!("{}; {}; zoom {} to {}; with {}", details.sizes(CameraSizesOf::Preview).into_iter().map(size).collect::<Vec<_>>().join(" "),
            (0..details.frame_rate_count()).map(|i| rates(details.frame_rate_at(i))).collect::<Vec<_>>().join(" "), n.min_zoom_ratio, n.max_zoom_ratio, details.pairs().join(" ")), "can");
        label(format!("{:.2}", camera_linear_zoom_of(camera_zoom_ratio_of(0.5, 1, 8), 1, 8)), "zoom");
        label(format!("{}, {}", state(camera.status()), size(camera.output(CameraResolutionOutput::Jpeg).buffer_size)), "state");
        label(heard.get(), "heard");
        label(present.get(), "present");
        button("clear", move || heard.set(String::new()));
        button("focus", move || {
            camera.start_focus_with([FocusPoint::new().x(0.25).exposure(false).white_balance(false)], FocusOptions::new().cancel_after_ms(0), |_: bool, _: TextArg| {});
            camera.start_focus_with([] as [FocusPoint; 0], FocusOptions::new(), move |_: bool, error: TextArg| hear(if error.is_empty() { "tried" } else { "no points: cannot" }.into()));
        });
        button("bytes", move || camera.take_image_with(TakeImageOptions::new(), TakeImageEvents::new().on_started(move || hear("started".into())).on_done(move |r| {
            hear(format!("{} bytes", r.jpeg().len()));
            hear(format!("turn {}", r.rotation_degrees()));
        })));
        button("write", move || {
            let wrote = Arc::new(AtomicI64::new(0));
            let write = wrote.clone();
            camera.take_image_with(TakeImageOptions::new().place(ImagePlace::new().write(move |b| { write.store(b.size(), Ordering::SeqCst); true })), TakeImageEvents::new().on_done(move |r| {
                if !r.is_ok() { return hear(format!("failed: {}", r.message())); }
                hear(format!("wrote {}", wrote.load(Ordering::SeqCst)));
                hear(format!("{} bytes", r.jpeg().len()));
            }));
        });
        button("gallery", move || camera.take_image_with(TakeImageOptions::new().place(ImagePlace::new().gallery(GalleryEntry::new().values([
            GalleryValue::new().column("_display_name").text("a.jpg"),
            GalleryValue::new().column("is_favorite").kind(GalleryValueKind::Bool).i64(1),
        ]))), TakeImageEvents::new().on_done(move |r| hear(r.saved_uri()))));
        button("look", move || camera.set_analyzer(move |f| {
            let sum: i32 = f.plane_bytes(0).iter().map(|b| *b as i32).sum();
            let s = format!("{} at {}, {} planes, {sum} and {}, turn {}", size(f.size()), f.timestamp_ns(), f.plane_count(), f.plane_bytes(2)[1], f.rotation_degrees());
            post(move || hear(s));
        }));
    });
}

fn recording_screen() {
    let heard = remember_state(String::new());
    let effect = remember_state("off".to_string());
    let recording = remember(|| Rc::new(RefCell::new(None::<i64>)));
    let hear = add_to(heard);
    let over = remember_camera_overlay(CameraOverlayTargets::new().video(false), |f| {
        if f.timestamp_ns() != 50 { return false; }
        f.draw_over(|d| d.draw_rect(argb(0xffff0000), 0.0, 0.0, 2.0, 2.0, None));
        true
    });
    let camera = kiln::remember_camera_with("0", kiln::CameraOptions::new()
        .video(VideoCaptureOptions::new().qualities(&[Quality::Fhd.into()]).video_bitrate(5_000_000).sound_steps([
            RecordedSoundStep::new().on_start(|f| { f.channels = 1; true }).on_sound(|s| s.set_bytes(&s.bytes().chunks_exact(4).flat_map(|c| [c[0], c[1]]).collect::<Vec<u8>>())),
        ]))
        .effects([CameraEffect::new().video(true).on_start(move |s| {
            effect.set(if s.for_video() && !s.for_preview() && !s.output().is_null() { "on" } else { "wrong" }.into());
            0x40 as *mut std::ffi::c_void
        })])
        .overlays(&[over]), ());
    column().content(move || {
        camera_viewfinder(camera).size(100, 100);
        label(state(camera.status()), "status");
        label(heard.get(), "heard");
        label(effect.get(), "effect");
        let (start, pause, stop) = (recording.clone(), recording.clone(), recording.clone());
        button("record", move || *start.borrow_mut() = Some(camera.start_recording_with(kiln::RecordingOptions::new().file("/tmp/a.mp4").with_sound(true).max_duration_ms(2000)
            .location(RecordingLocation::new().latitude(35.5).longitude(139.0)), move |e: *mut sys::kiln_recording_event| hear(match e.type_().into() {
                VideoRecordEventType::Start => "start".into(),
                VideoRecordEventType::Pause => "pause".into(),
                VideoRecordEventType::Resume => "resume".into(),
                VideoRecordEventType::Status => format!("{} ns {} bytes{}", e.duration_ns(), e.bytes(), if e.audio_state() == RecordingStatsAudioState::Active { " with sound" } else { "" }),
                _ => if e.error() == VideoRecordEventError::None { format!("saved {}", e.output_uri()) } else { format!("failed {}", e.message()) },
            }))));
        button("pause", move || recording_pause(pause.borrow().unwrap()));
        button("stop", move || recording_stop(stop.borrow().unwrap()));
    });
}

fn flash_screen() {
    let heard = remember_state(String::new());
    let ticket = remember_state(0u64);
    let hear = add_to(heard);
    let camera = kiln::remember_camera_with("1", kiln::CameraOptions::new()
        .images(ImageCaptureOptions::new().flash_mode(FlashMode::Screen).on_screen_flash(move |_, t| { ticket.set(t); hear("light".into()) }).on_screen_flash_end(move || hear("dark".into())))
        .effects([CameraEffect::new().images(true).on_image(|_, _| ImageBitmap::from_pixels(7, 2, &[0xff0000ff; 14]).unwrap())]), ());
    column().content(move || {
        label(heard.get(), "heard");
        button("lit", move || camera_screen_flash_ready(ticket.get()));
        button("take", move || camera.take_image_with(TakeImageOptions::new(), TakeImageEvents::new().on_done(move |r| hear(if r.is_ok() { format!("{} wide", r.jpeg()[2]) } else { r.message() }))));
    });
}

fn pair_screen() {
    let heard = remember_state(String::new());
    let hear = add_to(heard);
    let options = || kiln::CameraOptions::new().images(ImageCaptureOptions::new());
    let pair = remember_camera_pair("0", options(), "1", options());
    let wrong = remember_camera_pair("0", options(), "0", options());
    column().content(move || {
        label(if pair.is_open() { "two".into() } else { pair.error() }, "pair");
        label(if wrong.is_open() || wrong.error().is_empty() { "two" } else { "cannot" }, "not a pair");
        label(heard.get(), "heard");
        button("take", move || pair.second().take_image_with(TakeImageOptions::new(), TakeImageEvents::new().on_done(move |r| hear(format!("{} bytes", r.jpeg().len())))));
    });
}

fn mix_screen() {
    let small = || CameraCompositionSettings::new().scale_x(0.25).scale_y(0.25).z_order(1);
    let mix = remember_camera_mix("0", "1", CameraMixOptions::new().second(small()));
    let recording = remember(|| Rc::new(RefCell::new(None::<i64>)));
    column().content(move || {
        camera_mix_viewfinder(mix).size(100, 100);
        label(if mix.is_open() { state(mix.status()).into() } else { mix.error() }, "mix");
        button("place", move || { mix.set_places(CameraCompositionSettings::new(), small().offset_x(0.5)); });
        let recording = recording.clone();
        button("record", move || *recording.borrow_mut() = Some(mix.start_recording_with(kiln::RecordingOptions::new().file("/tmp/mix.mp4"), |_| {})));
    });
}

fn feature_screen() {
    let ask = |width: i32| {
        let can = camera_can_open("0", CameraSessionQuestion::new().streams([CameraSessionStream::new().kind(CameraSessionStreamKind::Jpeg).stream_size((width, 480))]));
        if can == CameraSessionSupport::Supported { "yes" } else { "no" }
    };
    let camera = kiln::remember_camera_with("0", kiln::CameraOptions::new()
        .required([CameraFeature::new().kind(CameraFeatureKind::FrameRates).min_frame_rate(15).max_frame_rate(15)]), ());
    column().content(move || {
        label(format!("{}, {}", ask(640), ask(5000)), "asked");
        camera.status();
        label((0..camera.selected_feature_count()).map(|i| camera.selected_feature_at(i)).map(|f| format!("{}-{}", f.min_frame_rate, f.max_frame_rate)).collect::<String>(), "has");
    });
}

fn speech_screen() {
    let speaker = remember_text_to_speech();
    let heard = remember_state(String::new());
    let recognizer = remember_speech_recognizer(SpeechRecognizerEvents::new().on_ready(move || heard.set("ready".into())).on_result(move |h| {
        let all: String = h.candidates().iter().zip(h.confidences()).map(|(c, sure)| format!(", {c} {sure:.2}")).collect();
        heard.set(heard.get() + &all);
    }));
    let listening = remember_state(String::new());
    column().content(move || {
        label(heard.get(), "heard");
        label(listening.get(), "listening");
        button("voices", move || {
            let voices = speaker.voices();
            let all: Vec<String> = (0..voices.count()).map(|i| voices.at(i))
                .map(|v| format!("{} {} {}{}", v.name(), v.language(), v.quality(), if v.requires_network() { " online" } else { "" })).collect();
            let can = |l: &str| if speaker.language_availability(l) as i32 >= 0 { "yes" } else { "no" };
            heard.set(format!("{}; {}; {} {}; German {}, French {}", all.join(", "), speaker.languages().join(" "), speaker.engine(), speaker.default_language(), can("de-DE"), can("fr-FR")));
        });
        button("say", move || {
            speaker.set_use(SpeechUse::Alarm);
            speaker.set_voice("bob");
            speaker.speak_with("hello", SpeechOptions::new().flush(true).id("one").volume(0.5).pan(-1));
            speaker.silence(300);
        });
        button("listen", move || {
            heard.set(String::new());
            recognizer.start_with(SpeechRecognizerOptions::new().language("ja-JP").max_results(3).prefer_offline(true).complete_silence_ms(900));
            listening.set(if recognizer.status() == RecognizerState::Starting { "starting" } else { "something else" }.into());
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
