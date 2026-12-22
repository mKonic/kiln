// The screens of CameraScreen.h in kiln++.
#include <kiln/kiln_camera.hpp>
#include <kiln/kiln_platform.hpp>

#include <cstdio>
#include <memory>
#include <string>
#include <vector>


namespace {
    void label(const std::string& s, const char* tag) { kpp::text(s, tag).test_tag(tag); }
    void button(const char* tag, std::function<void()> click) { kpp::text(tag, tag).test_tag(tag).on_click(std::move(click)); }
    std::string show(kiln_int_size s) { return std::to_string(s.width) + "x" + std::to_string(s.height); }
    std::string show(kiln_frame_rates r) { return std::to_string(r.min) + "-" + std::to_string(r.max); }
    std::string show(float v) { char b[16]; std::snprintf(b, sizeof b, "%.2f", double(v)); return b; }
    std::string show(kiln_camera_state_type t) { return t == KILN_CAMERA_STATE_TYPE_OPEN ? "open" : t == KILN_CAMERA_STATE_TYPE_OPENING ? "opening" : "not open"; }
    template<typename S> auto add_to(S heard) { return [=](const std::string& s) { heard.set(heard.get() + s + ", "); }; }

    void picture_screen() {
        const auto heard = kpp::remember_state(std::string());
        const auto present = kpp::remember_state(std::string());
        const auto hear = add_to(heard);
        const auto camera = kpp::remember_camera("0", kpp::CameraOptions()
            .images(kpp::ImageCaptureOptions().jpeg_quality(80).image_size(kpp::CameraSizeChoice().rank([](kiln_int_size s, int32_t) { return 10000 - s.width; })))
            .analysis(kpp::ImageAnalysisOptions().target_size({ 1280, 720 })));
        kpp::on_camera_presence([=](const char* id, bool here) { present.set(present.get() + (here ? "+" : "-") + id + " "); });
        kpp::column().content([=] {
            std::string s;
            for (const auto& id : kpp::camera_ids()) {
                const auto n = kpp::camera_details_of(id).numbers();
                s += id + (n.facing == KILN_LENS_FACING_FRONT ? " front " : " back ") + std::to_string(n.sensor_orientation) + ", ";
            }
            label(s + "sound " + (kpp::camera_must_play_shutter_sound() ? "yes" : "no"), "cameras");
            const auto details = kpp::camera_details_of(camera.id());
            s.clear();
            for (const auto size : details.sizes(KILN_CAMERA_SIZES_OF_PREVIEW)) s += (s.empty() ? "" : " ") + show(size);
            s += ";";
            for (int i = 0; i < details.frame_rate_count(); ++i) s += " " + show(details.frame_rate_at(i));
            const auto n = details.numbers();
            s += "; zoom " + std::to_string(int(n.min_zoom_ratio)) + " to " + std::to_string(int(n.max_zoom_ratio)) + "; with";
            for (const auto& id : details.pairs()) s += " " + id;
            label(s, "can");
            label(show(kpp::camera_linear_zoom_of(kpp::camera_zoom_ratio_of(0.5f, 1, 8), 1, 8)), "zoom");
            const auto out = camera.output(KILN_CAMERA_RESOLUTION_OUTPUT_JPEG);
            label(show(camera.status().type) + ", " + show(out.buffer_size), "state");
            label(heard.get(), "heard");
            label(present.get(), "present");
            button("clear", [=] { heard.set(""); });
            button("focus", [=] {
                camera.start_focus({ kpp::FocusPoint().x(0.25f).exposure(false).white_balance(false) }, kpp::FocusOptions().cancel_after_ms(0), {});
                camera.start_focus({}, {}, [=](bool, const char* error) { hear(*error ? "no points: cannot" : "tried"); });
            });
            button("bytes", [=] {
                camera.take_image({}, kpp::TakeImageEvents().on_started([=] { hear("started"); }).on_done([=](kpp::TakenImage r) {
                    hear(std::to_string(r.jpeg().size()) + " bytes");
                    hear("turn " + std::to_string(r.rotation_degrees()));
                }));
            });
            button("write", [=] {
                const auto wrote = std::make_shared<int64_t>(0);
                camera.take_image(kpp::TakeImageOptions().place(kpp::ImagePlace().write([=](kpp::ImageBytes b) { *wrote = b.size(); return true; })),
                    kpp::TakeImageEvents().on_done([=](kpp::TakenImage r) {
                        if (!r.is_ok()) return hear("failed: " + r.message());
                        hear("wrote " + std::to_string(*wrote));
                        hear(std::to_string(r.jpeg().size()) + " bytes");
                    }));
            });
            button("gallery", [=] {
                camera.take_image(kpp::TakeImageOptions().place(kpp::ImagePlace().gallery(kpp::GalleryEntry().values({
                    kpp::GalleryValue().column("_display_name").text("a.jpg"),
                    kpp::GalleryValue().column("is_favorite").kind(KILN_GALLERY_VALUE_KIND_BOOL).i64(1),
                }))), kpp::TakeImageEvents().on_done([=](kpp::TakenImage r) { hear(r.saved_uri()); }));
            });
            button("look", [=] {
                camera.set_analyzer([=](kpp::CameraFrame f) {
                    int sum = 0;
                    for (const auto b : f.plane_bytes(0)) sum += b;
                    const std::string s = show(f.size()) + " at " + std::to_string(f.timestamp_ns()) + ", " + std::to_string(f.plane_count()) + " planes, " + std::to_string(sum) + " and " +
                                          std::to_string(f.plane_bytes(2)[1]) + ", turn " + std::to_string(f.rotation_degrees());
                    kpp::post([=] { hear(s); });
                });
            });
        });
    }

    void recording_screen() {
        const auto heard = kpp::remember_state(std::string());
        const auto effect = kpp::remember_state(std::string("off"));
        const auto recording = kpp::remember<std::shared_ptr<int64_t>>([] { return std::make_shared<int64_t>(0); });
        const auto hear = add_to(heard);
        const auto over = kpp::remember_camera_overlay(kpp::CameraOverlayTargets().video(false), [](kpp::CameraDrawnFrame f) {
            if (f.timestamp_ns() != 50) return false;
            f.draw_over([](kpp::Draw d) { d.draw_rect(KILN_ARGB(0xffff0000), 0, 0, 2, 2); });
            return true;
        });
        const auto camera = kpp::remember_camera("0", kpp::CameraOptions()
            .video(kpp::VideoCaptureOptions().qualities({ KILN_QUALITY_FHD }).video_bitrate(5'000'000).sound_steps({
                kpp::RecordedSoundStep().on_start([](kiln_audio_format* f) { f->channels = 1; return true; }).on_sound([](kpp::RecordedSound s) {
                    const auto in = s.bytes();
                    std::vector<uint8_t> left;
                    for (std::size_t i = 0; i + 3 < in.size(); i += 4) left.insert(left.end(), { in[i], in[i + 1] });
                    s.set_bytes(left);
                }),
            }))
            .effects({ kpp::CameraEffect().video(true).on_start([=](kpp::CameraEffectStream s) {
                effect.set(s.for_video() && !s.for_preview() && s.output() ? "on" : "wrong");
                return reinterpret_cast<void*>(0x40);
            }) })
            .overlays({ over }));
        kpp::column().content([=] {
            kpp::camera_viewfinder(camera).size(100, 100);
            label(show(camera.status().type), "status");
            label(heard.get(), "heard");
            label(effect.get(), "effect");
            button("record", [=] {
                *recording = camera.start_recording(kpp::RecordingOptions().file("/tmp/a.mp4").with_sound(true).max_duration_ms(2000)
                    .location(kpp::RecordingLocation().latitude(35.5).longitude(139)), [=](kpp::RecordingEvent e) {
                        switch (e.type()) {
                            case KILN_VIDEO_RECORD_EVENT_TYPE_START: return hear("start");
                            case KILN_VIDEO_RECORD_EVENT_TYPE_PAUSE: return hear("pause");
                            case KILN_VIDEO_RECORD_EVENT_TYPE_RESUME: return hear("resume");
                            case KILN_VIDEO_RECORD_EVENT_TYPE_STATUS:
                                return hear(std::to_string(e.duration_ns()) + " ns " + std::to_string(e.bytes()) + " bytes" +
                                            (e.audio_state() == KILN_RECORDING_STATS_AUDIO_STATE_ACTIVE ? " with sound" : ""));
                            default: return hear(e.error() == KILN_VIDEO_RECORD_EVENT_ERROR_NONE ? "saved " + e.output_uri() : "failed " + e.message());
                        }
                    });
            });
            button("pause", [=] { kpp::recording_pause(*recording); });
            button("stop", [=] { kpp::recording_stop(*recording); });
        });
    }

    void flash_screen() {
        const auto heard = kpp::remember_state(std::string());
        const auto ticket = kpp::remember_state(uint64_t(0));
        const auto hear = add_to(heard);
        const auto camera = kpp::remember_camera("1", kpp::CameraOptions()
            .images(kpp::ImageCaptureOptions().flash_mode(KILN_FLASH_MODE_SCREEN).on_screen_flash([=](int64_t, uint64_t t) { ticket.set(t); hear("light"); })
                .on_screen_flash_end([=] { hear("dark"); }))
            .effects({ kpp::CameraEffect().images(true).on_image([](const kiln_image_bitmap*, int32_t) {
                const std::vector<uint32_t> blue(14, 0xff0000ff);
                return kpp::images::from_pixels(7, 2, blue.data());
            }) }));
        kpp::column().content([=] {
            label(heard.get(), "heard");
            button("lit", [=] { kpp::camera_screen_flash_ready(ticket.get()); });
            button("take", [=] {
                camera.take_image({}, kpp::TakeImageEvents().on_done([=](kpp::TakenImage r) { hear(r.is_ok() ? std::to_string(r.jpeg()[2]) + " wide" : r.message()); }));
            });
        });
    }

    void pair_screen() {
        const auto heard = kpp::remember_state(std::string());
        const auto hear = add_to(heard);
        const auto options = [] { return kpp::CameraOptions().images(kpp::ImageCaptureOptions()); };
        const auto pair = kpp::remember_camera_pair("0", options(), "1", options());
        const auto wrong = kpp::remember_camera_pair("0", options(), "0", options());
        kpp::column().content([=] {
            label(pair.is_open() ? "two" : pair.error(), "pair");
            label(wrong.is_open() || wrong.error().empty() ? "two" : "cannot", "not a pair");
            label(heard.get(), "heard");
            button("take", [=] {
                pair.second().take_image({}, kpp::TakeImageEvents().on_done([=](kpp::TakenImage r) { hear(std::to_string(r.jpeg().size()) + " bytes"); }));
            });
        });
    }

    void mix_screen() {
        const auto small = [] { return kpp::CameraCompositionSettings().scale_x(0.25f).scale_y(0.25f).z_order(1); };
        const auto mix = kpp::remember_camera_mix("0", "1", kpp::CameraMixOptions().second(small()));
        const auto recording = kpp::remember<std::shared_ptr<int64_t>>([] { return std::make_shared<int64_t>(0); });
        kpp::column().content([=] {
            kpp::camera_mix_viewfinder(mix).size(100, 100);
            label(mix.is_open() ? show(mix.status().type) : mix.error(), "mix");
            button("place", [=] { mix.set_places({}, small().offset_x(0.5f)); });
            button("record", [=] { *recording = mix.start_recording(kpp::RecordingOptions().file("/tmp/mix.mp4"), {}); });
        });
    }

    void feature_screen() {
        const auto ask = [](int32_t width) {
            const auto can = kpp::camera_can_open("0", kpp::CameraSessionQuestion().streams({ kpp::CameraSessionStream().kind(KILN_CAMERA_SESSION_STREAM_KIND_JPEG).stream_size({ width, 480 }) }));
            return std::string(can == KILN_CAMERA_SESSION_SUPPORT_SUPPORTED ? "yes" : "no");
        };
        const auto camera = kpp::remember_camera("0", kpp::CameraOptions()
            .required({ kpp::CameraFeature().kind(KILN_CAMERA_FEATURE_KIND_FRAME_RATES).min_frame_rate(15).max_frame_rate(15) }));
        kpp::column().content([=] {
            label(ask(640) + ", " + ask(5000), "asked");
            camera.status();
            std::string s;
            for (int i = 0; i < camera.selected_feature_count(); ++i) {
                const auto f = camera.selected_feature_at(i);
                s += std::to_string(f.min_frame_rate) + "-" + std::to_string(f.max_frame_rate);
            }
            label(s, "has");
        });
    }

    void speech_screen() {
        const auto speaker = kpp::remember_text_to_speech();
        const auto heard = kpp::remember_state(std::string());
        const auto recognizer = kpp::remember_speech_recognizer(kpp::SpeechRecognizerEvents().on_ready([=] { heard.set("ready"); }).on_result([=](kpp::RecognizedSpeech h) {
                std::string s = heard.get();
                const auto confidences = h.confidences();
                int i = 0;
                for (const auto& c : h.candidates()) s += ", " + c + " " + show(confidences[i++]);
                heard.set(s);
            }));
        const auto listening = kpp::remember_state(std::string());
        kpp::column().content([=] {
            label(heard.get(), "heard");
            label(listening.get(), "listening");
            button("voices", [=] {
                std::string s;
                const auto voices = speaker.voices();
                for (int i = 0; i < voices.count(); ++i) {
                    const auto v = voices.at(i);
                    s += (i ? ", " : "") + v.name() + " " + v.language() + " " + std::to_string(v.quality()) + (v.requires_network() ? " online" : "");
                }
                s += ";";
                for (const auto& l : speaker.languages()) s += " " + l;
                const auto can = [=](const char* l) { return std::string(speaker.language_availability(l) >= KILN_LANGUAGE_AVAILABILITY_LANGUAGE ? "yes" : "no"); };
                heard.set(s + "; " + speaker.engine() + " " + speaker.default_language() + "; German " + can("de-DE") + ", French " + can("fr-FR"));
            });
            button("say", [=] {
                speaker.set_use(KILN_SPEECH_USE_ALARM);
                speaker.set_voice("bob");
                speaker.speak("hello", kpp::SpeechOptions().flush(true).id("one").volume(0.5f).pan(-1));
                speaker.silence(300);
            });
            button("listen", [=] {
                heard.set("");
                recognizer.start(kpp::SpeechRecognizerOptions().language("ja-JP").max_results(3).prefer_offline(true).complete_silence_ms(900));
                listening.set(recognizer.status() == KILN_RECOGNIZER_STATE_STARTING ? "starting" : "something else");
            });
        });
    }
}

void kpp_camera_screens(int part) {
    switch (part) {
        case 0: return picture_screen();
        case 1: return recording_screen();
        case 2: return flash_screen();
        case 3: return pair_screen();
        case 4: return mix_screen();
        case 5: return feature_screen();
        case 6: return speech_screen();
        default: break;
    }
}
