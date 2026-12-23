// Screens written in kiln++ (KilnppMedia.cpp) and in Rust (rust/src/media.rs), that must do the same in both:
// all of the player, pictures from an address, surfaces, and a stored list that comes from the network.
#pragma once

#include "AdaptiveScreen.h"
#include "kiln/foundation/CallbackImages.h"
#include "kiln/media/MediaSession.h"
#include "kiln/media/Player.h"
#include "kiln/media/stream/DrmInitData.h"

inline void CheckMediaScreens(void (*content)(int part)) {
    using std::string;
    using namespace kiln;
    struct Engine final : media::PlayerEngine {
        explicit Engine(Engine** at) : m_At(at) { *at = this; }
        ~Engine() override { if (*m_At == this) *m_At = nullptr; }
        void Load(media::EngineLoad l) override { load = std::move(l); }
        void SetPlayWhenReady(bool) override {}
        void SeekTo(std::int64_t ms) override { seek = ms; }
        void SetRepeat(bool) override {}
        void SetVolume(float v) override { volume = v; }
        void SetAudioAttributes(media::AudioAttributes a) override { attributes = a; }
        void SetTrackSelectionParameters(media::TrackSelectionParameters p) override { selection = std::move(p); }
        void SetSurface(ui::PlatformSurface s) override { window = s.nativeWindow; }
        media::EngineLoad load;
        media::TrackSelectionParameters selection;
        media::AudioAttributes attributes;
        std::int64_t seek = -1;
        float volume = 1;
        void* window = nullptr;
        Engine** m_At;
    };
    static Engine* engine;
    static media::MediaSessionSnapshot session;
    static int sessionId;
    engine = nullptr;
    struct Reset {
        ~Reset() { media::SetPlayerEngineFactory({}); media::SetMediaSessionHost({}); gfx::SetImageDecoder({}); gfx::SetSizedImageDecoder({}); }
    } reset;
    media::SetPlayerEngineFactory([] { return std::make_unique<Engine>(&engine); });
    media::SetMediaSessionHost({ .update = [](int id, const media::MediaSessionSnapshot& s) { sessionId = id; session = s; }, .release = [](int) {} });
    // "good": a red picture, 4 x 2. Anything else is none.
    gfx::SetSizedImageDecoder({});
    gfx::SetImageDecoder([](std::span<const std::uint8_t> b) -> std::optional<gfx::DecodedImage> {
        if (string(b.begin(), b.end()) != "good") return std::nullopt;
        std::vector<std::uint8_t> rgba;
        for (int i = 0; i < 8; ++i) rgba.insert(rgba.end(), { 255, 0, 0, 255 });
        return gfx::DecodedImage{ 4, 2, std::move(rgba) };
    });

    std::map<int, ui::ExternalSurfaceConfig> surfaces;
    const auto check = [&](int part, kiln::Function<void(kiln::test::ComposeUiTest&)> block) {
        kiln::test::ComposeUiTest rule({ .windowSize = { 400, 800 } });
        ui::ExternalSurfaceHost host;
        host.create = [&](int id, const ui::ExternalSurfaceConfig& c) { surfaces[id] = c; };
        host.update = [&](int id, const ui::ExternalSurfaceConfig& c) { surfaces[id] = c; };
        host.release = [&](int id) { surfaces.erase(id); };
        rule.Owner().SetExternalSurfaceHost(host);
        rule.SetContent([&] { foundation::Box(foundation::FillMax({}, foundation::Axis::Both), ui::Alignment::TopStart(), false, [&] { content(part); }); });
        rule.WaitForIdle();
        block(rule);
    };
    const auto text = [](kiln::test::ComposeUiTest& r, const char* tag) { return r.OnNodeWithTag(tag).FetchSemanticsNode().config.text.front(); };
    const auto click = [](kiln::test::ComposeUiTest& r, const char* tag) { r.OnNodeWithTag(tag).PerformClick(); r.WaitForIdle(); };
    const auto count = [](kiln::test::ComposeUiTest& r, const char* tag) { return int(r.OnAllNodesWithTag(tag).FetchSemanticsNodes().size()); };
    // What another thread does.
    const auto becomes = [&](kiln::test::ComposeUiTest& r, const char* tag, const string& want) {
        for (int i = 0; i < 2000 && text(r, tag) != want; ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); r.WaitForIdle(); }
        CHECK_EQ(text(r, tag), want);
    };

    // The player.
    check(0, [&](auto& r) {
        CHECK(engine != nullptr);
        if (!engine) return;
        CHECK_EQ(text(r, "item"), string("b Second by Us, track 2, 2 of 2, next -1, previous 0, a mix"));
        CHECK_EQ(engine->load.uri, string("https://a.test/b"));
        CHECK_EQ(engine->load.startPositionMs, 1500);       // 500 ms into a clip that starts at 1000
        CHECK_EQ(engine->load.endPositionMs, 9000);
        const auto& drm = engine->load.drmConfiguration;
        CHECK(drm && drm->scheme == media::stream::kClearkeyUuid && drm->licenseUri == "https://keys.test" && drm->multiSession);
        CHECK(drm && drm->licenseRequestHeaders == (std::vector<std::pair<string, string>>{ { "X-Test", "yes" } }));
        CHECK_EQ(text(r, "steps"), string("back 7000, forward 15000"));
        CHECK_EQ(engine->attributes.contentType, media::AudioContentType::Movie);

        media::PlayerState s;
        s.state = media::PlaybackState::Ready;
        s.durationMs = 10000;
        s.bufferedPositionMs = 5000;
        s.isCurrentMediaItemLive = true;
        s.currentLiveConfiguration.emplace().targetOffsetMs = 4000;
        media::Tracks::Group audio;
        audio.id = "m1";
        audio.type = media::TrackType::Audio;
        audio.formats.resize(2);
        audio.formats[0].language = "en";
        audio.formats[0].bitrate = 128000;
        audio.formats[1].language = "en";
        audio.formats[1].bitrate = 64000;
        audio.trackSupported = { true, true };
        audio.trackSelected = { true, false };
        s.tracks.groups = { audio };
        engine->onState(s, engine->load.loadId);
        r.WaitForIdle();
        CHECK_EQ(text(r, "tracks"), string("m1: en 128000 on, en 64000 off"));
        CHECK_EQ(text(r, "status"), string("live, 4000 ms behind"));
        CHECK_EQ(text(r, "can"), string("can seek, cannot set the device's volume"));
        // One setting changed, the others kept.
        click(r, "select");
        CHECK_EQ(engine->selection.maxVideoHeight, 720);
        CHECK(engine->selection.preferredAudioLanguages == (std::vector<string>{ "ja", "en" }));
        CHECK(engine->selection.disabledTrackTypes == std::set<media::TrackType>{ media::TrackType::Text });
        CHECK(engine->selection.overrides.size() == 1 && engine->selection.overrides[0].trackIndices == std::vector<int>{ 1 });
        click(r, "select more");
        CHECK_EQ(engine->selection.maxVideoHeight, 480);
        CHECK(engine->selection.preferredAudioLanguages == (std::vector<string>{ "ja", "en" }));
        CHECK(engine->selection.disabledTrackTypes == std::set<media::TrackType>{ media::TrackType::Text });
        CHECK(engine->selection.overrides.size() == 1 && engine->selection.overrides[0].groupId == "m1");

        click(r, "previous");
        CHECK_EQ(text(r, "item"), string("a First by , track none, 1 of 2, next 1, previous -1, a mix"));
        CHECK_EQ(text(r, "heard"), string("1 to 0 (seek), item 0 (seek), "));
        engine->onRenderedFirstFrame(engine->load.loadId);
        media::PlayerState failed;
        failed.error = "no way";
        failed.playerError = media::PlaybackException{ media::PlaybackException::IoNetworkConnectionFailed, "no way", 5 };
        engine->onState(failed, engine->load.loadId);
        r.WaitForIdle();
        CHECK_EQ(text(r, "heard"), string("1 to 0 (seek), item 0 (seek), picture, 2001 no way, "));
        CHECK_EQ(text(r, "status"), string("2001 ERROR_CODE_IO_NETWORK_CONNECTION_FAILED at 5"));
        click(r, "mute");
        CHECK_EQ(engine->volume, 0.0f);
        click(r, "unmute");
        CHECK_EQ(engine->volume, 0.5f);
        click(r, "window");
        CHECK(engine->window == reinterpret_cast<void*>(0x40));
        CHECK_EQ(count(r, "subtitles"), 1);
        CHECK_EQ(count(r, "own subtitles"), 1);

        // The session: its details, and a whole playlist for a request.
        CHECK_EQ(session.metadata.title, string("On the radio"));
        CHECK_EQ(session.sessionActivityUri, string("app://now"));
        media::OnMediaSessionMediaRequest(sessionId, "album/9", "", "", false);
        r.WaitForIdle();
        CHECK_EQ(text(r, "item"), string("album/9/0 One by , track none, 1 of 3, next 1, previous -1, a mix"));
        media::OnMediaSessionMediaRequest(sessionId, "nothing", "", "", false);
        r.WaitForIdle();
        CHECK_EQ(text(r, "item"), string("album/9/0 One by , track none, 1 of 3, next 1, previous -1, a mix"));
        click(r, "clear");
        CHECK_EQ(text(r, "item"), string("nothing, a mix"));
    });
    CHECK(engine == nullptr);

    // Pictures.
    foundation::ClearImageMemory();
    check(1, [&](auto& r) {
        becomes(r, "good", "loaded 4 x 2");
        becomes(r, "bad", "failed");
        CHECK_EQ(count(r, "picture"), 1);
        for (int i = 0; i < 2; ++i) {
            click(r, "late");
            CHECK_EQ(count(r, "late picture"), 1);
            click(r, "late");
            CHECK_EQ(count(r, "late picture"), 0);
        }
        CHECK_EQ(count(r, "plain"), 1);
        becomes(r, "states", "loading, success, ");
        click(r, "load");
        becomes(r, "got", "2 x 2 blue, in the memory");
        CHECK_EQ(text(r, "caches"), string("something"));
        click(r, "forget");
        CHECK_EQ(text(r, "got"), string("forgotten"));
        click(r, "clear");
        CHECK_EQ(text(r, "caches"), string("nothing"));
    });

    // A player of the app's own: content shows it, goes, and another one finds it as it is.
    static int released;
    released = 0;
    media::SetMediaSessionHost({ .update = [](int id, const media::MediaSessionSnapshot& s) { sessionId = id; session = s; }, .release = [](int) { ++released; } });
    check(4, [&](auto& r) {
        CHECK(engine && engine->load.uri == "https://a.test/own");
        CHECK_EQ(text(r, "own"), string("own"));
    });
    CHECK(engine && released == 0);
    if (engine) {
        media::PlayerState s;
        s.state = media::PlaybackState::Ready;
        s.isPlaying = true;
        engine->onState(s, engine->load.loadId);
        engine->onState(s, engine->load.loadId);
        s.isPlaying = false;
        engine->onState(s, engine->load.loadId);
        CHECK_EQ(session.metadata.title, string("Mine"));
    }
    // Its task goes on with no content too, until it stops itself.
    for (int i = 0; i < 5; ++i) {
        rt::Dispatcher::Main().AdvanceTimeBy(std::chrono::seconds(1));
        rt::Dispatcher::Main().RunPending();
    }
    check(4, [&](auto& r) {
        CHECK_EQ(text(r, "heard"), string("loads, ready, plays, stands still, 1, 2, 3, "));
        click(r, "close");
    });
    CHECK(!engine && released == 1);

    // Surfaces.
    check(2, [&](auto& r) {
        CHECK_EQ(surfaces.size(), std::size_t(2));
        int own = -1, embedded = -1;
        for (const auto& [id, c] : surfaces) (c.embedded ? embedded : own) = id;
        CHECK(own >= 0 && embedded >= 0);
        if (own < 0 || embedded < 0) return;
        CHECK(!surfaces[own].opaque && surfaces[own].secure && surfaces[own].zOrder == 2 && surfaces[own].fixedSize == (ui::IntSize{ 64, 32 }));
        CHECK(surfaces[embedded].opaque && surfaces[embedded].transform && (*surfaces[embedded].transform)[2] == 5);
        int window = 0;
        auto& owner = r.Owner();
        owner.DispatchExternalSurfaceCreated(own, ui::PlatformSurface{ &window }, 64, 32);
        r.WaitForIdle();
        CHECK_EQ(text(r, "surface"), string("made 64 x 32, "));
        owner.DispatchExternalSurfaceChanged(own, ui::PlatformSurface{ &window }, 80, 32);
        r.WaitForIdle();
        owner.DispatchExternalSurfaceDestroyed(own, ui::PlatformSurface{ &window });
        r.WaitForIdle();
        CHECK_EQ(text(r, "surface"), string("made 64 x 32, now 80 x 32, gone, "));
    });
    CHECK(surfaces.empty());

    // A stored list that comes from the network.
    check(3, [&](auto& r) {
        CHECK_EQ(text(r, "asked"), string("start over; after 1; "));
        CHECK_EQ(text(r, "list"), string("0 1 2 3, ended"));
        click(r, "store");
        CHECK_EQ(text(r, "list"), string("0 1 2 3 9, ended"));
        CHECK_EQ(text(r, "asked"), string("start over; after 1; "));
        click(r, "refresh");
        CHECK_EQ(text(r, "asked"), string("start over; after 1; start over; after 1; "));
        CHECK_EQ(text(r, "list"), string("0 1 2 3, ended"));
    });
}
