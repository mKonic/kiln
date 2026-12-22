// Screens written in kiln++ (KilnppCamera.cpp) and in Rust (rust/src/camera.rs), that must do the same in both:
// all of the camera, and the rest of speaking and listening.
#pragma once

#include "MediaScreen.h"
#include "kiln/media/Camera.h"
#include "kiln/media/CameraSessionQuery.h"
#include "kiln/media/ConcurrentCamera.h"
#include "kiln/media/OverlayEffect.h"
#include "kiln/speech/SpeechRecognizer.h"
#include "kiln/speech/TextToSpeech.h"

inline void CheckCameraScreens(void (*content)(int part)) {
    using std::string;
    using namespace kiln;
    using Host = media::CameraHost;
    struct Reset {
        ~Reset() {
            media::SetCameraHost({}); media::SetConcurrentCameraQuery({}); media::detail::SetCameraSessionQuery({}); media::detail::SetOverlayStreamFactory({});
            speech::SetTtsHost({}); speech::SetRecognizerHost({});
        }
    } reset;
    struct Stage final : media::detail::CameraCompositor {
        int window = 0, places = 0;
        ui::PlatformSurface Input(int) const override { return { const_cast<int*>(&window) }; }
        bool SetPreview(ui::PlatformSurface, const media::detail::CameraLayerTransforms&) override { return true; }
        bool SetEncoder(ui::PlatformSurface, const media::detail::CameraLayerTransforms&) override { return true; }
        bool SetComposition(std::span<const media::CameraCompositionSettings> s) override { ++places; last.assign(s.begin(), s.end()); return true; }
        void Close() override {}
        std::vector<media::CameraCompositionSettings> last;
    };
    std::map<string, Host::Callbacks> open;
    std::map<std::uint64_t, media::CameraOutputs> outputs;
    media::CameraRequest request;
    std::vector<media::CameraTrigger> triggers;
    std::vector<std::pair<int, Host::StillCallbacks>> shots;
    std::vector<std::shared_ptr<Stage>> stages;
    std::optional<media::RecordingConfig> recording;
    media::RecordingCallbacks recorder;
    std::vector<string> recorderLog;
    kiln::Function<void(std::vector<string>)> census;
    media::MediaStoreStillOutput saved;
    const auto install = [&] {
        open.clear(); outputs.clear(); triggers.clear(); shots.clear(); stages.clear(); recorderLog.clear();
        recording.reset();
        media::CameraInfo back;
        back.id = "0";
        back.facing = media::LensFacing::Back;
        back.sensorOrientation = 90;
        back.previewSizes = { { 1920, 1080 }, { 1440, 1080 }, { 640, 480 } };
        back.jpegSizes = { { 4000, 3000 }, { 1600, 1200 }, { 640, 480 } };
        back.yuvSizes = { { 1280, 720 }, { 640, 480 } };
        back.hasFlashUnit = back.zoomRatioControl = true;
        back.maxZoomRatio = 8;
        back.activeArray = { 0, 0, 4000, 3000 };
        back.maxAfRegions = back.maxAeRegions = back.maxAwbRegions = 1;
        back.afModes = { 0, 1, 2, 3, 4 };
        back.aeModes = { 0, 1, 2, 3 };
        back.targetFrameRateRanges = { { 15, 15 }, { 30, 30 } };
        media::CameraInfo front = back;
        front.id = "1";
        front.facing = media::LensFacing::Front;
        front.sensorOrientation = 270;
        front.hasFlashUnit = false;
        front.aeModes = { 0, 1, 5 };
        media::SetConcurrentCameraQuery([] { return std::vector<std::vector<string>>{ { "0", "1" } }; });
        Host host;
        host.cameras = [=] { return std::vector<media::CameraInfo>{ back, front }; };
        host.open = [&](const string& id, Host::Callbacks c) { open[id] = std::move(c); return std::uint64_t(id == "0" ? 1 : 2); };
        host.configure = [&](std::uint64_t id, const media::CameraOutputs& o, const media::CameraRequest& r) { outputs[id] = o; request = r; return true; };
        host.setRequest = [&](std::uint64_t, const media::CameraRequest& r) { request = r; };
        host.trigger = [&](std::uint64_t, const media::CameraRequest&, media::CameraTrigger t) { triggers.push_back(t); };
        host.captureWithEvents = [&](std::uint64_t, const media::CameraRequest&, int quality, int, Host::StillCallbacks c) { shots.emplace_back(quality, std::move(c)); };
        host.close = [&](std::uint64_t id) { outputs.erase(id); };
        host.startRecording = [&](std::uint64_t, const media::RecordingConfig& c, media::RecordingCallbacks r) { recording = c; recorder = std::move(r); return std::uint64_t(9); };
        host.pauseRecording = [&](std::uint64_t, bool paused) { recorderLog.push_back(paused ? "pause" : "resume"); };
        host.stopRecording = [&](std::uint64_t) { recorderLog.push_back("stop"); };
        host.createCompositor = [&](std::span<const ui::IntSize>, kiln::Function<void()>) { return stages.emplace_back(std::make_shared<Stage>()); };
        host.encodeJpeg = [](const gfx::ImageBitmap& b, int) { return std::vector<std::uint8_t>{ 0xFF, 0xD8, std::uint8_t(b.Width()) }; };
        host.observeCameraIds = [&](auto f) { census = std::move(f); return std::make_shared<int>(0); };
        host.mustPlayShutterSound = [] { return true; };
        host.saveStillMediaStore = [&](const media::MediaStoreStillOutput& to, std::span<const std::uint8_t>, bool) { saved = to; return string("content://media/7"); };
        media::SetCameraHost(std::move(host));
    };

    const auto check = [&](int part, kiln::Function<void(kiln::test::ComposeUiTest&)> block) {
        kiln::test::ComposeUiTest rule({ .windowSize = { 400, 800 } });
        rule.Owner().SetOffscreenRenderer([](int w, int h, const auto&) { return std::vector<std::uint8_t>(std::size_t(w * h * 4), 9); });
        std::vector<int> made;
        int window = 0;
        ui::ExternalSurfaceHost host;
        host.create = [&](int id, const ui::ExternalSurfaceConfig&) { made.push_back(id); };
        host.update = [](int, const ui::ExternalSurfaceConfig&) {};
        host.release = [](int) {};
        rule.Owner().SetExternalSurfaceHost(host);
        rule.SetContent([&] { rt::Composition::Current()->Provide(ui::LocalOwner, &rule.Owner(), [&] { foundation::Box(foundation::FillMax({}, foundation::Axis::Both), ui::Alignment::TopStart(), false, [&] { content(part); }); }); });
        rule.WaitForIdle();
        for (int id : made) rule.Owner().DispatchExternalSurfaceCreated(id, ui::PlatformSurface{ &window }, 100, 100);
        rule.WaitForIdle();
        block(rule);
    };
    const auto text = [](kiln::test::ComposeUiTest& r, const char* tag) { return r.OnNodeWithTag(tag).FetchSemanticsNode().config.text.front(); };
    const auto click = [](kiln::test::ComposeUiTest& r, const char* tag) { r.OnNodeWithTag(tag).PerformClick(); r.WaitForIdle(); };
    // What another thread does.
    const auto becomes = [&](kiln::test::ComposeUiTest& r, const char* tag, const string& want) {
        for (int i = 0; i < 2000 && text(r, tag) != want; ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); r.WaitForIdle(); }
        CHECK_EQ(text(r, tag), want);
    };
    const auto opened = [&](kiln::test::ComposeUiTest& r, const char* id) {
        CHECK(bool(open[id].onOpened));
        if (open[id].onOpened) open[id].onOpened();
        r.WaitForIdle();
    };
    const std::vector<std::uint8_t> jpeg{ 0xFF, 0xD8, 0xFF, 0xD9 };

    // Pictures and frames.
    install();
    check(0, [&](auto& r) {
        CHECK_EQ(text(r, "cameras"), string("0 back 90, 1 front 270, sound yes"));
        CHECK_EQ(text(r, "can"), string("1920x1080 1440x1080 640x480; 15-15 30-30; zoom 1 to 8; with 1"));
        CHECK_EQ(text(r, "zoom"), string("0.50"));
        CHECK_EQ(text(r, "state"), string("opening, 0x0"));
        opened(r, "0");
        CHECK_EQ(text(r, "state"), string("open, 640x480"));       // the smallest, by the app's own order
        CHECK((outputs[1].jpegSize == ui::IntSize{ 640, 480 } && outputs[1].analysisSize == ui::IntSize{ 1280, 720 }));

        click(r, "focus");
        CHECK(!triggers.empty() && triggers.back() == media::CameraTrigger::AfStart);
        const auto used = [](const auto& regions) { return regions && !regions->empty() && regions->front().weight > 0; };
        CHECK(used(request.afRegions) && !used(request.aeRegions) && !used(request.awbRegions));
        CHECK_EQ(text(r, "heard"), string("no points: cannot, "));
        click(r, "clear");

        click(r, "bytes");
        CHECK_EQ(shots.size(), std::size_t(1));
        if (shots.empty()) return;
        CHECK_EQ(shots[0].first, 80);
        shots[0].second.onStarted();
        shots[0].second.onJpeg(jpeg, {});
        becomes(r, "heard", "started, 4 bytes, turn 90, ");
        click(r, "clear");
        click(r, "write");
        shots.back().second.onJpeg(jpeg, {});
        becomes(r, "heard", "wrote 4, 0 bytes, ");
        click(r, "clear");
        click(r, "gallery");
        shots.back().second.onJpeg(jpeg, {});
        becomes(r, "heard", "content://media/7, ");
        CHECK((saved.contentValues == std::vector<std::pair<string, media::MediaStoreValue>>{ { "_display_name", string("a.jpg") }, { "is_favorite", true } }));
        click(r, "clear");
        click(r, "write");
        shots.back().second.onJpeg({}, "no light");
        becomes(r, "heard", "failed: no light, ");
        click(r, "clear");

        const std::uint8_t y[]{ 1, 2, 3, 4, 5, 6, 7, 8 }, u[]{ 11, 22 }, v[]{ 44, 55 };
        click(r, "look");
        std::thread([&] { open["0"].onAnalysisFrame({ .width = 4, .height = 2, .planes = {{{ y, 8, 4, 1 }, { u, 2, 2, 1 }, { v, 2, 2, 1 }}}, .planeCount = 3, .timestampNs = 123 }); }).join();
        becomes(r, "heard", "4x2 at 123, 3 planes, 36 and 55, turn 90, ");
        click(r, "clear");
        CHECK(bool(census));
        if (census) census({ "0", "usb" });
        r.WaitForIdle();
        CHECK_EQ(text(r, "present"), string("+0 +usb "));
        if (census) census({ "0" });
        r.WaitForIdle();
        CHECK_EQ(text(r, "present"), string("+0 +usb -usb "));
    });
    CHECK(outputs.empty());

    // A recording, its sound, an effect on it and a drawing over the preview.
    struct Frames final : media::detail::OverlayStream {
        int window = 0;
        struct Answered { bool draw; std::optional<gfx::ImageBitmap> overlay; };
        std::vector<Answered> answers;
        media::detail::OverlayFrameCallback onFrame;
        ui::PlatformSurface Input() const override { return { const_cast<int*>(&window) }; }
        void SetAsks(bool) override {}
        void Answer(int, bool draw, const std::optional<gfx::ImageBitmap>& overlay) override { answers.push_back({ draw, overlay }); }
        void DrawFrame(std::int64_t, int) override {}
        void Close() override {}
    };
    auto frames = std::make_shared<Frames>();
    media::detail::SetOverlayStreamFactory([&](const media::SurfaceProcessor::Stream&, int, media::detail::OverlayFrameCallback f) { frames->onFrame = std::move(f); return frames; });
    install();
    check(1, [&](auto& r) {
        opened(r, "0");
        CHECK_EQ(text(r, "status"), string("open"));
        CHECK(outputs[1].preview.nativeWindow == &frames->window);
        CHECK(bool(frames->onFrame));
        if (frames->onFrame) {
            frames->onFrame(50, 1, 0);
            frames->onFrame(51, 2, 0);
        }
        CHECK(frames->answers.size() == 2 && frames->answers[0].draw && frames->answers[0].overlay && !frames->answers[1].draw);

        click(r, "record");
        CHECK(recording.has_value());
        if (!recording) return;
        CHECK((recording->file == "/tmp/a.mp4" && recording->audio && recording->durationLimitMs == 2000 && recording->videoBitrate == 5'000'000));
        CHECK((recording->size == ui::IntSize{ 1440, 1080 } || recording->size == ui::IntSize{ 1920, 1080 }));
        CHECK(recording->location && recording->location->latitude == 35.5);
        CHECK(recording->processor && recording->processor->Input(0).nativeWindow == reinterpret_cast<void*>(0x40));
        CHECK_EQ(recording->audioProcessors.size(), std::size_t(1));
        if (recording->audioProcessors.empty()) return;
        auto& step = *recording->audioProcessors[0];
        const auto format = step.Configure({ 48000, 2 });
        CHECK(format && format->channels == 1 && format->sampleRate == 48000);
        const std::uint8_t sound[]{ 1, 2, 3, 4, 5, 6, 7, 8 };
        CHECK_EQ(step.QueueInput(std::as_bytes(std::span(sound))), std::size_t(8));
        const auto out = step.GetOutput();
        CHECK(out.size() == 4 && out[0] == std::byte{ 1 } && out[2] == std::byte{ 5 });      // the left of each two

        recorder.onStarted();
        recorder.onStatus({ .recordedDurationNanos = 500, .numBytesRecorded = 1000, .audioState = media::RecordingStats::AudioState::Active });
        click(r, "pause");
        click(r, "stop");
        recorder.onFinished(media::VideoRecordEvent::Error::None, {}, "/tmp/a.mp4");
        r.WaitForIdle();
        CHECK((recorderLog == std::vector<string>{ "pause", "stop" }));
        CHECK_EQ(text(r, "heard"), string("start, 500 ns 1000 bytes with sound, pause, saved /tmp/a.mp4, "));
        CHECK_EQ(text(r, "effect"), string("on"));
        recording.reset();
    });
    recorder = {};
    media::detail::SetOverlayStreamFactory({});

    // The screen as the flash, and a picture that is changed.
    install();
    gfx::SetSizedImageDecoder({});
    gfx::SetImageDecoder([](std::span<const std::uint8_t>) -> std::optional<gfx::DecodedImage> { return gfx::DecodedImage{ 1, 1, { 1, 2, 3, 255 }, true }; });
    check(2, [&](auto& r) {
        opened(r, "1");
        click(r, "take");
        CHECK_EQ(text(r, "heard"), string("light, "));
        CHECK(triggers.empty() && shots.empty());
        click(r, "lit");
        CHECK(triggers.size() == 1 && triggers[0] == media::CameraTrigger::AePrecaptureStart);
        open["1"].onResult({ .aeState = media::kAeStateConverged, .awbState = media::kAwbStateConverged, .requestRevision = request.revision });
        CHECK_EQ(shots.size(), std::size_t(1));
        if (shots.empty()) return;
        shots[0].second.onJpeg(jpeg, {});
        becomes(r, "heard", "light, dark, 7 wide, ");
    });
    gfx::SetImageDecoder({});

    // Two cameras, and two in one picture.
    install();
    check(3, [&](auto& r) {
        CHECK_EQ(text(r, "pair"), string("two"));
        CHECK_EQ(text(r, "not a pair"), string("cannot"));
        opened(r, "0");
        opened(r, "1");
        click(r, "take");
        CHECK_EQ(shots.size(), std::size_t(1));
        if (shots.empty()) return;
        shots[0].second.onJpeg(jpeg, {});
        becomes(r, "heard", "4 bytes, ");
    });
    install();
    check(4, [&](auto& r) {
        CHECK(stages.size() == 1 && stages[0]->last.size() == 2);
        if (stages.size() != 1 || stages[0]->last.size() != 2) return;
        CHECK(stages[0]->last[1].scaleX == 0.25f && stages[0]->last[1].zOrder == 1);
        opened(r, "0");
        opened(r, "1");
        CHECK_EQ(text(r, "mix"), string("open"));
        click(r, "place");
        CHECK(stages[0]->last[1].offsetX == 0.5f);
        click(r, "record");
        CHECK(recording && recording->file == "/tmp/mix.mp4" && recording->compositor == stages[0]);
        recording.reset();
    });
    recorder = {};
    stages.clear();

    // What it should have.
    install();
    media::detail::SetCameraSessionQuery([](std::string_view, std::span<const media::CameraSessionStream> streams, const media::CameraSessionParameters&) {
        for (const auto& s : streams) if (s.size.width > 4000) return media::CameraSessionSupport::Unsupported;
        return media::CameraSessionSupport::Supported;
    });
    check(5, [&](auto& r) {
        CHECK_EQ(text(r, "asked"), string("yes, no"));
        opened(r, "0");
        CHECK_EQ(text(r, "has"), string("15-15"));
        CHECK((request.targetFrameRate == std::pair{ 15, 15 }));
    });

    // Speaking and listening.
    int speaker = 0, listener = 0;
    std::vector<string> said;
    speech::RecognitionOptions asked;
    speech::SetTtsHost({
        .create = [&](int id, const string&) { speaker = id; },
        .shutdown = [](int) {},
        .speak = [&](int, const string& t, const string& id, int queue, float volume, float pan) {
            said.push_back(t + " " + id + (queue ? " add " : " flush ") + std::to_string(int(volume * 10)) + " " + std::to_string(int(pan * 10)));
            return 0;
        },
        .silence = [&](int, long long ms, const string&, int) { said.push_back("silence " + std::to_string(ms)); return 0; },
        .stop = [](int) {},
        .isSpeaking = [](int) { return false; },
        .setRateAndPitch = [](int, float, float) {},
        .setAudioAttributes = [&](int, media::AudioAttributes a) { said.push_back(a.usage == media::AudioUsage::Alarm ? "alarm" : "other"); },
        .language = [](int, const string& tag, bool) { return tag == "de-DE" ? 1 : -2; },
        .languages = [](int) { return std::vector<string>{ "de-DE", "en-GB" }; },
        .voices = [](int) { return std::vector<speech::Voice>{ { .name = "anna", .locale = "de-DE", .quality = 400 }, { .name = "bob", .locale = "en-GB", .requiresNetwork = true } }; },
        .setVoice = [&](int, const string& name) { said.push_back("voice " + name); return true; },
        .currentEngine = [](int) { return string("com.example.tts"); },
        .defaultLanguage = [](int) { return string("en-GB"); },
    });
    speech::SetRecognizerHost({
        .create = [&](int id, bool) { listener = id; return true; },
        .destroy = [](int) {},
        .start = [&](int, const speech::RecognitionOptions& o) { asked = o; },
        .stop = [](int) {},
        .cancel = [](int) {},
        .available = [](bool) { return true; },
    });
    check(6, [&](auto& r) {
        speech::OnTtsStatus(speaker, true);
        r.WaitForIdle();
        click(r, "voices");
        CHECK_EQ(text(r, "heard"), string("anna de-DE 400, bob en-GB 300 online; de-DE en-GB; com.example.tts en-GB; German yes, French no"));
        said.clear();
        click(r, "say");
        CHECK((said == std::vector<string>{ "alarm", "voice bob", "hello one flush 5 -10", "silence 300" }));
        click(r, "listen");
        CHECK(asked.language == "ja-JP" && asked.maxResults == 3 && asked.preferOffline && asked.completeSilenceMillis == 900);
        CHECK_EQ(text(r, "listening"), string("starting"));
        speech::OnRecognitionEvent(listener, speech::RecognitionEvent::Ready, 0, {});
        speech::OnRecognitionEvent(listener, speech::RecognitionEvent::Results, 0, { .candidates = { "one", "won" }, .confidences = { 0.75f, 0.25f } });
        r.WaitForIdle();
        CHECK_EQ(text(r, "heard"), string("ready, one 0.75, won 0.25"));
    });
}
