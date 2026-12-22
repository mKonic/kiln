#include "kiln/media/Player.h"
#include "kiln/PlatformPart.h"

#include "kiln/Assets.h"
#include "kiln/Uri.h"
#include "kiln/media/Captioning.h"
#include "kiln/media/Ssa.h"
#include "kiln/media/Subrip.h"
#include "kiln/media/Ttml.h"
#include "kiln/media/Webvtt.h"
#include "kiln/net/Http.h"
#include "kiln/runtime/Task.h"
#include "kiln/runtime/TaskDispatchers.h"
#include "kiln/ui/ContentResolver.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <map>
#include <ranges>
#include <stdexcept>
#include <thread>
#include <variant>

namespace kiln::media {

    namespace {
        kiln::Function<std::unique_ptr<PlayerEngine>()>& Factory() {
            KILN_PLATFORM_PART(media);
            static kiln::Function<std::unique_ptr<PlayerEngine>()> f;
            return f;
        }
        constexpr std::int64_t kDefaultSeekBackIncrementMs = 5'000;      // C.DEFAULT_SEEK_BACK_INCREMENT_MS
        constexpr std::int64_t kDefaultSeekForwardIncrementMs = 15'000;  // C.DEFAULT_SEEK_FORWARD_INCREMENT_MS
        constexpr std::int64_t kDefaultMaxSeekToPreviousMs = 3'000;      // C.DEFAULT_MAX_SEEK_TO_PREVIOUS_POSITION_MS
    }

    kiln::Function<std::unique_ptr<PlayerEngine>()> SetPlayerEngineFactory(kiln::Function<std::unique_ptr<PlayerEngine>()> factory) { return std::exchange(Factory(), std::move(factory)); }

    namespace {
        // The parser for a subtitle (DefaultSubtitleParserFactory's formats that are ported), by
        // its mimeType, else its uri's extension.
        std::unique_ptr<SubtitleParser> SubtitleParserFor(const MediaItem::SubtitleConfiguration& s) {
            std::string mime = s.mimeType;
            if (mime.empty()) {
                std::string path = s.uri.substr(0, s.uri.find_first_of("?#"));
                for (char& c : path) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
                if (path.ends_with(".vtt")) mime = "text/vtt";
                else if (path.ends_with(".srt")) mime = "application/x-subrip";
                else if (path.ends_with(".ssa") || path.ends_with(".ass")) mime = "text/x-ssa";
                else if (path.ends_with(".ttml") || path.ends_with(".dfxp")) mime = "application/ttml+xml";
            }
            if (mime == "text/vtt") return std::make_unique<WebvttParser>();
            if (mime == "application/x-subrip") return std::make_unique<SubripParser>();
            if (mime == "text/x-ssa") return std::make_unique<SsaParser>();
            if (mime == "application/ttml+xml") return std::make_unique<TtmlParser>();
            return nullptr;
        }

        // A subtitle file's bytes: the web, data: URIs, app assets, files and content URIs.
        rt::Task<std::vector<std::uint8_t>> ReadSubtitle(std::string uri) {
            if (uri.starts_with("http://") || uri.starts_with("https://")) {
                net::HttpResponse r = co_await net::Fetch({ .url = uri });
                if (!r.Ok()) throw std::runtime_error("HTTP " + std::to_string(r.status));
                co_return std::vector<std::uint8_t>(r.body.begin(), r.body.end());
            }
            if (uri.starts_with("data:")) {
                auto bytes = DecodeDataUri(uri);
                if (!bytes) throw std::runtime_error("malformed data URI");
                co_return std::move(*bytes);
            }
            std::string asset;
            if (uri.starts_with("asset:///")) asset = uri.substr(9);
            else if (uri.starts_with("file:///android_asset/")) asset = uri.substr(22);
            auto bytes = co_await rt::WithContext(rt::TaskDispatchers::Platform().IO(), [uri, asset] {
                return asset.empty() ? ui::ReadContent(uri) : ReadAsset(asset);
            });
            if (!bytes) throw std::runtime_error("cannot read " + uri);
            co_return std::move(*bytes);
        }
    }

    // The playlist (ExoPlayerImpl's masking of the timeline and position) and the player's own
    // playWhenReady with audio focus applied over the engine's state
    // (ExoPlayerImplInternal.updatePlayWhenReadyWithAudioFocus), on the main thread.
    struct Player::Shared {
        using Command = AudioFocusManager::PlayerCommand;
        rt::MutableStateFlow<PlayerState> state{ PlayerState{} };
        std::unique_ptr<PlayerEngine> engine;
        std::uint64_t activeProtectedView = 0, newestProtectedView = 0;
        const std::uint64_t outputId = [] { static std::uint64_t next = 0; return ++next; }();   // never another player's, unlike an address

        void SetSurface(ui::PlatformSurface surface);

        // The playlist.
        std::vector<MediaItem> items;
        std::uint32_t playlistVersion = 0;
        int current = 0;                     // the current item (0 while empty)
        std::int64_t positionMs = 0;         // in the current item (its clipped window)
        ShuffleOrder shuffle{ 0 };
        bool shuffleEnabled = false;
        RepeatMode repeatMode = RepeatMode::Off;
        MediaMetadata playlistMetadata;
        std::int64_t seekBackMs = kDefaultSeekBackIncrementMs, seekForwardMs = kDefaultSeekForwardIncrementMs;
        std::int64_t maxSeekToPreviousMs = kDefaultMaxSeekToPreviousMs;
        PlaybackParameters parameters;

        // Prepare() was called (and not Stop()); ended: played past the last item.
        bool prepared = false;
        bool startAtDefault = true;   // no position asked for before prepare: the default position
        bool ended = false;
        std::uint64_t nextLoad = 1, loadId = 0;   // the engine's current load (0: none)
        PlayerState engineState;                  // the current load's
        std::optional<PlaybackException> error;

        bool playWhenReady = false;
        PlayWhenReadyChangeReason reason = PlayWhenReadyChangeReason::UserRequest;
        PlaybackSuppression suppression = PlaybackSuppression::None;
        float volume = 1, unmuteVolume = 1;
        std::map<int, PlayerListener> listeners;
        int nextListener = 1;
        std::weak_ptr<Shared> self;

        // TextRenderer: the current item's subtitle, read in the background; cue groups merge
        // or replace one another according to the selected subtitle's format.
        TrackSelectionParameters trackSelection;
        int selectedText = -1;                   // in the current item's subtitleConfigurations
        // The engine loads embedded and adaptive text tracks.
        std::string streamTextGroup;
        int streamTextTrack = -1;
        std::uint64_t textGeneration = 0;
        rt::Job textLoad, cueTimer;
        std::variant<MergingCuesResolver, ReplacingCuesResolver> cueResolver;
        CueGroup cues;
        // When the engine last reported the position, to tell where playback is between reports.
        std::int64_t reportedPositionMs = -1;
        std::chrono::steady_clock::time_point reportedAt{};

        AudioAttributes audioAttributes;
        // Device volume (ExoPlayer's StreamVolumeManager), when enabled.
        std::unique_ptr<StreamVolumeManager> deviceVolume;
        // Wake and Wi-Fi locks (WakeLockManager, WifiLockManager).
        WakeMode wakeMode = WakeMode::Local;
        int lockId = NewAudioClientId();
        bool heldWake = false, heldWifi = false;
        // StuckPlayerDetector.
        struct Stuck {
            bool active = false;
            std::chrono::steady_clock::time_point start{};
            std::int64_t a = 0, b = 0;   // what must not change (position, buffered ...)
            int item = -1;
            rt::Job timer;
        };
        Stuck stuckBuffering, stuckPlaying, stuckNotEnding, stuckSuppressed;
        int stuckBufferingMs = 600'000, stuckPlayingMs = 10'000, stuckNotEndingMs = 60'000, stuckSuppressedMs = 600'000;
        bool stuckDetected = false;

        ~Shared() {
            SetPlaybackLocks(lockId, false, false);
            if (engine && !engine->Quit()) std::thread([e = std::move(engine)]() mutable { e.reset(); }).detach();
        }

        AudioFocusManager focus{ { .setVolumeMultiplier = [this](float) { ApplyVolume(); },
                                   .executePlayerCommand = [this](Command c) { Update(playWhenReady, c, reason); } } };
        AudioBecomingNoisyManager noisy{ [this] { UpdateWithFocus(false, PlayWhenReadyChangeReason::AudioBecomingNoisy); } };

        // --- the timeline (PlaylistTimeline over the shuffle order) ------------------------------
        int Count() const { return int(items.size()); }
        int First() const { return items.empty() ? kIndexUnset : shuffleEnabled ? shuffle.FirstIndex() : 0; }
        int Last() const { return items.empty() ? kIndexUnset : shuffleEnabled ? shuffle.LastIndex() : Count() - 1; }
        // Timeline.getNextWindowIndex / getPreviousWindowIndex.
        int NextIndex(int i, RepeatMode mode) const {
            if (items.empty()) return kIndexUnset;
            if (mode == RepeatMode::One) return i;
            if (i == Last()) return mode == RepeatMode::All ? First() : kIndexUnset;
            return shuffleEnabled ? shuffle.NextIndex(i) : i + 1;
        }
        int PreviousIndex(int i, RepeatMode mode) const {
            if (items.empty()) return kIndexUnset;
            if (mode == RepeatMode::One) return i;
            if (i == First()) return mode == RepeatMode::All ? Last() : kIndexUnset;
            return shuffleEnabled ? shuffle.PreviousIndex(i) : i - 1;
        }
        // BasePlayer.getRepeatModeForNavigation.
        RepeatMode NavigationMode() const { return repeatMode == RepeatMode::One ? RepeatMode::Off : repeatMode; }

        PositionInfo Position() const {
            return { current, positionMs, current < Count() ? items[std::size_t(current)].mediaId : std::string() };
        }

        // --- the engine -------------------------------------------------------------------------
        // The engine loops by itself when the item repeats into itself (gaplessly).
        bool EngineRepeats() const { return repeatMode == RepeatMode::One || (repeatMode == RepeatMode::All && Count() == 1); }

        // Where in the media a window position is; the default position (kTimeUnset) is the
        // clipped start, else the media's own default (a live stream's live edge).
        static std::int64_t MediaStartMs(const MediaItem& m, std::int64_t windowPositionMs) {
            const std::int64_t clip = m.clippingConfiguration.startPositionMs;
            if (windowPositionMs == kTimeUnset) return clip > 0 ? clip : kTimeUnset;
            return clip + std::max<std::int64_t>(windowPositionMs, 0);
        }
        // Load(windowPositionMs): kTimeUnset starts at the default position.
        void Load(std::int64_t windowPositionMs) {
            ended = false;
            error.reset();
            engineState = {};
            positionMs = windowPositionMs == kTimeUnset ? 0 : std::max<std::int64_t>(windowPositionMs, 0);
            if (!engine) {
                error = PlaybackException{ .errorCode = PlaybackException::Unspecified, .message = "no media engine on this platform" };
                Notify([&](PlayerListener& l) { if (l.onPlayerError) l.onPlayerError(*error); });
                return;
            }
            const MediaItem& m = items[std::size_t(current)];
            loadId = nextLoad++;
            engine->SetRepeat(EngineRepeats());
            engine->Load({ .uri = m.uri, .mimeType = m.mimeType,
                           .startPositionMs = MediaStartMs(m, windowPositionMs),
                           .clipStartMs = m.clippingConfiguration.startPositionMs,
                           .endPositionMs = m.clippingConfiguration.endPositionMs, .loadId = loadId,
                           .trackSelection = trackSelection, .liveConfiguration = m.liveConfiguration,
                           .drmConfiguration = m.drmConfiguration });
            LoadText();
        }
        void Unload() {
            loadId = 0;
            engineState = {};
            if (engine) engine->Load({});
            ClearText();
        }

        // --- text ---------------------------------------------------------------------------------
        void ClearText() {
            ++textGeneration;
            textLoad.Cancel();
            cueTimer.Cancel();
            cueResolver.emplace<MergingCuesResolver>();
            selectedText = -1;
            streamTextGroup.clear();
            streamTextTrack = -1;
        }
        // The current item's text track, chosen afresh (a new item, or new parameters), and read.
        void LoadText() {
            ClearText();
            if (!loadId || current >= Count()) return;
            const auto& subtitles = items[std::size_t(current)].subtitleConfigurations;
            // DefaultTrackSelector ranks every text track together: the side-loaded subtitles,
            // then the media's own (an adaptive stream's renditions).
            std::vector<MediaItem::SubtitleConfiguration> candidates = subtitles;
            std::vector<bool> supported;
            for (const auto& s : subtitles) supported.push_back(SubtitleParserFor(s) != nullptr);
            struct TextTrack { std::string group; int index; CueReplacementBehavior mode; };
            std::vector<TextTrack> mediaText;
            for (const auto& g : engineState.tracks.groups) {
                if (g.type != TrackType::Text) continue;
                for (std::size_t i = 0; i < g.formats.size(); ++i) {
                    const Format& f = g.formats[i];
                    candidates.push_back({ .mimeType = f.sampleMimeType, .language = f.language, .label = f.label, .id = f.id,
                                           .selectionFlags = f.selectionFlags, .roleFlags = f.roleFlags });
                    supported.push_back(i < g.trackSupported.size() && g.trackSupported[i]);
                    mediaText.push_back({ g.id, int(i), f.cueReplacementBehavior });
                }
            }
            const auto captioning = trackSelection.usePreferredTextLanguagesAndRoleFlagsFromCaptioningManager ? CaptioningPreferredLanguage() : std::nullopt;
            int chosen = -1;
            if (trackSelection.disabledTrackTypes.contains(TrackType::Text)) {
                chosen = -1;
            } else if (auto o = OverrideForType(trackSelection, TrackType::Text)) {
                // An override: that track (when it can be read), or none.
                for (std::size_t i = 0; i < subtitles.size(); ++i)
                    if (o->groupId == "s" + std::to_string(i) && o->track == 0 && supported[i]) chosen = int(i);
                for (std::size_t i = 0; i < mediaText.size(); ++i)
                    if (o->groupId == mediaText[i].group && o->track == mediaText[i].index && supported[subtitles.size() + i]) chosen = int(subtitles.size() + i);
            } else {
                chosen = SelectTextTrack(candidates, supported, trackSelection, captioning, SelectedAudioLanguage());
            }
            if (chosen >= int(subtitles.size())) {
                const auto& track = mediaText[std::size_t(chosen) - subtitles.size()];
                streamTextGroup = track.group;
                streamTextTrack = track.index;
                if (track.mode == CueReplacementBehavior::Replace) cueResolver.emplace<ReplacingCuesResolver>();
            } else {
                selectedText = chosen;
            }
            if (engine) engine->SetTextTrack(streamTextGroup, streamTextTrack, textGeneration);
            if (selectedText < 0) return;
            const auto subtitle = subtitles[std::size_t(selectedText)];
            const std::uint64_t generation = textGeneration;
            textLoad = rt::Launch(rt::Dispatcher::Main(), [](std::weak_ptr<Shared> weak, MediaItem::SubtitleConfiguration s, std::uint64_t generation) -> rt::Task<> {
                std::vector<CuesWithTiming> parsed;
                try {
                    std::vector<std::uint8_t> bytes = co_await ReadSubtitle(s.uri);
                    parsed = co_await rt::WithContext(rt::TaskDispatchers::Platform().Default(), [&bytes, &s] {
                        return SubtitleParserFor(s)->ParseAll(bytes);
                    });
                } catch (const std::exception&) {
                    co_return;   // a subtitle that can't be read or parsed shows nothing
                }
                auto shared = weak.lock();
                if (!shared || shared->textGeneration != generation) co_return;
                for (auto& c : parsed) std::get<MergingCuesResolver>(shared->cueResolver).AddCues(std::move(c), 0);
                shared->Publish();
            }(self, subtitle, generation));
        }
        // The playing audio track's language (forced subtitles follow it).
        std::optional<std::string> SelectedAudioLanguage() const {
            for (const auto& g : engineState.tracks.groups)
                if (g.type == TrackType::Audio)
                    for (std::size_t i = 0; i < g.formats.size(); ++i)
                        if (g.trackSelected[i] && !g.formats[i].language.empty()) return NormalizeLanguageCode(g.formats[i].language);
            return std::nullopt;
        }
        // The current item's tracks: the engine's, then a group per subtitle.
        Tracks CurrentTracks() const {
            Tracks t = engineState.tracks;
            if (current >= Count()) return {};
            for (auto& g : t.groups)
                if (g.type == TrackType::Text)
                    for (std::size_t i = 0; i < g.trackSelected.size(); ++i) g.trackSelected[i] = g.id == streamTextGroup && int(i) == streamTextTrack;
            const auto& subtitles = items[std::size_t(current)].subtitleConfigurations;
            for (std::size_t i = 0; i < subtitles.size(); ++i) {
                const auto& s = subtitles[i];
                Tracks::Group g;
                g.id = "s" + std::to_string(i);
                g.type = TrackType::Text;
                g.formats.push_back({ .id = s.id, .label = s.label, .language = s.language.empty() ? std::string() : NormalizeLanguageCode(s.language),
                                      .sampleMimeType = s.mimeType, .selectionFlags = s.selectionFlags, .roleFlags = s.roleFlags });
                g.trackSupported.push_back(SubtitleParserFor(s) != nullptr);
                g.trackSelected.push_back(int(i) == selectedText);
                t.groups.push_back(std::move(g));
            }
            return t;
        }
        // Where playback is in the item's media (ms): the last report, moved on by the time since
        // while it plays.
        std::int64_t MediaPositionMs() const {
            const MediaItem& m = items[std::size_t(current)];
            std::int64_t p = positionMs;
            if (engineState.isPlaying && playWhenReady && reportedPositionMs == positionMs) {
                const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(rt::Dispatcher::Main().Now() - reportedAt).count();
                p += std::int64_t(double(elapsed) * parameters.speed);
            }
            return m.clippingConfiguration.startPositionMs + p;
        }
        // Makes the estimate's starting point now, before the speed it moves at changes.
        void RebasePosition() {
            if (current >= Count()) return;
            positionMs = MediaPositionMs() - items[std::size_t(current)].clippingConfiguration.startPositionMs;
            reportedPositionMs = positionMs;
            reportedAt = rt::Dispatcher::Main().Now();
        }
        // The cues at the position (onCues when they change), and a wake-up at the next change.
        void UpdateCues() {
            cueTimer.Cancel();
            CueGroup next;
            if ((selectedText >= 0 || !streamTextGroup.empty()) && current < Count()) std::visit([&](const auto& resolver) {
                if (resolver.Empty()) return;
                // The media's own cues are timed on the period's timeline.
                const std::int64_t us = (MediaPositionMs() + (streamTextGroup.empty() ? 0 : engineState.positionInFirstPeriodMs)) * 1000;
                next.cues = resolver.GetCuesAtTimeUs(us);
                const std::int64_t previous = resolver.GetPreviousCueChangeTimeUs(us);
                next.presentationTimeUs = previous == kTimeUnset ? 0 : previous;
                const std::int64_t change = resolver.GetNextCueChangeTimeUs(us);
                if (change != kTimeEndOfSource && engineState.isPlaying && playWhenReady) {
                    const auto delayMs = std::max<std::int64_t>(1, std::int64_t(std::ceil(double(change - us) / 1000.0 / parameters.speed)));
                    cueTimer = rt::Launch(rt::Dispatcher::Main(), [](std::weak_ptr<Shared> weak, std::int64_t ms) -> rt::Task<> {
                        co_await rt::Delay(ms);
                        if (auto shared = weak.lock()) shared->Publish();
                    }(self, delayMs));
                }
            }, cueResolver);
            if (next.cues != cues.cues) {
                cues = std::move(next);
                Notify([&](PlayerListener& l) { if (l.onCues) l.onCues(cues); });
            }
        }

        // The current item changed (index or contents): load it when prepared.
        void LoadCurrentIfPrepared(std::int64_t windowPositionMs) {
            if (!prepared) {
                positionMs = windowPositionMs == kTimeUnset ? 0 : windowPositionMs;
                startAtDefault = windowPositionMs == kTimeUnset;
                return;
            }
            if (items.empty()) {
                Unload();
                ended = true;
                positionMs = 0;
                return;
            }
            Load(windowPositionMs);
        }

        void ApplyVolume() {
            if (engine) engine->SetVolume(volume * focus.VolumeMultiplier());
        }
        PlaybackState CurrentPlaybackState() const {
            if (!prepared || error) return PlaybackState::Idle;
            if (ended || items.empty()) return PlaybackState::Ended;
            if (engineState.state == PlaybackState::Idle) return PlaybackState::Buffering;   // loading
            return engineState.state;
        }
        void UpdateWithFocus(bool play, PlayWhenReadyChangeReason why) { Update(play, focus.UpdateAudioFocus(play, CurrentPlaybackState()), why); }
        void Update(bool play, Command c, PlayWhenReadyChangeReason why) {
            play = play && c != Command::DoNotPlay;
            if (c == Command::DoNotPlay) why = PlayWhenReadyChangeReason::AudioFocusLoss;
            else if (why == PlayWhenReadyChangeReason::AudioFocusLoss) why = PlayWhenReadyChangeReason::UserRequest;
            PlaybackSuppression suppressed = suppression;
            if (c == Command::WaitForCallback) suppressed = PlaybackSuppression::TransientAudioFocusLoss;
            else if (suppressed == PlaybackSuppression::TransientAudioFocusLoss) suppressed = PlaybackSuppression::None;
            if (play == playWhenReady && suppressed == suppression && why == reason) return;
            playWhenReady = play;
            reason = why;
            suppression = suppressed;
            if (engine) engine->SetPlayWhenReady(playWhenReady && suppression == PlaybackSuppression::None);
            Publish();
        }

        template<typename F>
        void Notify(F&& f) {
            Refresh();   // a listener that asks the player finds what it is told of
            // A listener may add or remove listeners, itself too: notify a snapshot of the ids, and a copy.
            std::vector<int> ids;
            for (auto& [id, l] : listeners) ids.push_back(id);
            for (int id : ids)
                if (auto it = listeners.find(id); it != listeners.end()) {
                    PlayerListener l = it->second;
                    f(l);
                }
        }
        void Transition(MediaItemTransitionReason why) {
            std::optional<MediaItem> item;
            if (current < Count()) item = items[std::size_t(current)];
            Notify([&](PlayerListener& l) { if (l.onMediaItemTransition) l.onMediaItemTransition(item, why); });
        }
        void Discontinuity(const PositionInfo& before, DiscontinuityReason why) {
            const PositionInfo after = Position();
            Notify([&](PlayerListener& l) { if (l.onPositionDiscontinuity) l.onPositionDiscontinuity(before, after, why); });
        }

        void OnEngineState(const PlayerState& s, std::uint64_t id) {
            if (id != loadId || loadId == 0) return;   // an earlier item's
            const PlaybackState before = CurrentPlaybackState();
            const auto audioLanguage = SelectedAudioLanguage();
            // A new load can reuse group IDs. Compare the text groups of the current load,
            // not a string key left over from another item. Selection flags from the engine
            // don't matter here: the player selects the text renderer.
            const auto onlyText = std::views::filter([](const Tracks::Group& g) { return g.type == TrackType::Text; });
            const bool textChanged = !std::ranges::equal(engineState.tracks.groups | onlyText, s.tracks.groups | onlyText,
                [](const Tracks::Group& a, const Tracks::Group& b) {
                    return a.id == b.id && a.formats == b.formats && a.trackSupported == b.trackSupported;
                });
            if (s.playerError || !s.error.empty()) {
                // ExoPlayer stops where it was: the position, duration and tracks stay, and
                // preparing again goes on from there.
                engineState.state = PlaybackState::Idle;
                engineState.isPlaying = engineState.isLoading = false;
                engineState.playWhenReady = s.playWhenReady;
                engineState.bufferedPositionMs = engineState.positionMs;
            } else engineState = s;
            // DefaultTrackSelector picks audio and text together (forced subtitles follow language).
            if (SelectedAudioLanguage() != audioLanguage || textChanged) LoadText();
            const MediaItem& m = items[std::size_t(current)];
            const auto& clip = m.clippingConfiguration;
            if (!s.playerError && s.error.empty()) positionMs = std::max<std::int64_t>(s.positionMs - clip.startPositionMs, 0);
            reportedPositionMs = positionMs;
            reportedAt = rt::Dispatcher::Main().Now();
            if (s.playerError || !s.error.empty()) {
                const bool first = !error;
                error = s.playerError ? *s.playerError : PlaybackException{ .message = s.error };
                if (error->message.empty()) error->message = s.error;
                if (first) Notify([&](PlayerListener& l) { if (l.onPlayerError) l.onPlayerError(*error); });
            } else if (s.state == PlaybackState::Ended) {
                // The item played out: the next one, or the playlist ended
                // (ExoPlayerImplInternal's auto transition).
                const int next = NextIndex(current, repeatMode);
                if (next != kIndexUnset && next != current) {
                    const PositionInfo was = Position();
                    current = next;
                    Load(kTimeUnset);
                    Discontinuity(was, DiscontinuityReason::AutoTransition);
                    Transition(MediaItemTransitionReason::Auto);
                } else if (next == current && !EngineRepeats()) {
                    const PositionInfo was = Position();
                    Load(kTimeUnset);
                    Discontinuity(was, DiscontinuityReason::AutoTransition);
                    Transition(MediaItemTransitionReason::Repeat);
                } else {
                    ended = true;
                }
            }
            // Preparing asks for focus; stopping or failing gives it back.
            if (CurrentPlaybackState() != before) UpdateWithFocus(playWhenReady, reason);
            Publish();
        }
        void OnLooped(std::uint64_t id) {
            if (id != loadId || loadId == 0) return;
            const PositionInfo was = Position();
            positionMs = 0;
            Discontinuity(was, DiscontinuityReason::AutoTransition);
            Transition(MediaItemTransitionReason::Repeat);
        }

        PlaybackState toldState = PlaybackState::Idle;
        bool toldPlaying = false;
        // The state as it is now, for all who read it.
        const PlayerState& Refresh() {
            PlayerState s = engineState;
            s.state = CurrentPlaybackState();
            const bool hasItem = current < Count();
            const MediaItem* m = hasItem ? &items[std::size_t(current)] : nullptr;
            if (m) {
                const auto& clip = m->clippingConfiguration;
                s.positionMs = positionMs;
                std::int64_t duration = engineState.durationMs;
                if (clip.endPositionMs != kTimeEndOfSource) duration = duration < 0 ? clip.endPositionMs : std::min(duration, clip.endPositionMs);
                s.durationMs = duration < 0 ? -1 : std::max<std::int64_t>(duration - clip.startPositionMs, 0);
                s.bufferedPositionMs = std::max<std::int64_t>(engineState.bufferedPositionMs - clip.startPositionMs, s.positionMs);
                if (s.state == PlaybackState::Ended && s.durationMs >= 0) s.positionMs = s.durationMs;
                // getMediaMetadata: the item's, over what the stream itself says.
                s.mediaMetadata = engineState.mediaMetadata;
                s.mediaMetadata.Populate(m->mediaMetadata);
                s.currentMediaId = m->mediaId;
            } else {
                s.positionMs = 0;
                s.durationMs = -1;
                s.bufferedPositionMs = 0;
                s.mediaMetadata = {};
                s.currentMediaId.clear();
            }
            if (s.state == PlaybackState::Idle && !error) {
                s.error.clear();
                s.playerError.reset();
                s.isLoading = false;
            }
            if (error) {
                s.playerError = error;
                s.error = error->message;
            }
            s.currentMediaItemIndex = current;
            s.mediaItemCount = Count();
            s.playlistVersion = playlistVersion;
            s.hasNextMediaItem = NextIndex(current, NavigationMode()) != kIndexUnset;
            s.hasPreviousMediaItem = PreviousIndex(current, NavigationMode()) != kIndexUnset;
            s.repeatMode = repeatMode;
            s.shuffleModeEnabled = shuffleEnabled;
            s.playbackParameters = parameters;
            s.playWhenReady = playWhenReady;
            s.playWhenReadyChangeReason = reason;
            s.suppression = suppression;
            s.isPlaying = s.state == PlaybackState::Ready && playWhenReady && suppression == PlaybackSuppression::None && engineState.isPlaying;
            s.currentCues = cues;
            if (deviceVolume) {
                s.deviceInfo = { DeviceInfo::PlaybackType::Local, deviceVolume->MinVolume(), deviceVolume->MaxVolume() };
                s.deviceVolume = deviceVolume->Volume();
                s.deviceMuted = deviceVolume->IsMuted();
            }
            s.tracks = CurrentTracks();
            s.isCurrentMediaItemSeekable = m && s.durationMs >= 0;
            // ExoPlayerImpl's permanent commands, then Util.getAvailableCommands (no ads, no live).
            using C = PlayerCommand;
            for (C c : { C::PlayPause, C::Prepare, C::Stop, C::SetSpeedAndPitch, C::SetShuffleMode, C::SetRepeatMode, C::GetCurrentMediaItem,
                         C::GetTimeline, C::GetMetadata, C::SetPlaylistMetadata, C::SetMediaItem, C::ChangeMediaItems, C::GetTracks,
                         C::GetAudioAttributes, C::SetAudioAttributes, C::GetVolume, C::SetVolume, C::SetVideoSurface, C::GetText, C::Release,
                         C::SetTrackSelectionParameters, C::SeekToDefaultPosition, C::SeekToMediaItem })
                s.availableCommands.Add(c);
            const bool seekable = s.isCurrentMediaItemSeekable, empty = items.empty();
            s.availableCommands.Add(C::SeekInCurrentMediaItem, seekable);
            s.availableCommands.Add(C::SeekToPreviousMediaItem, s.hasPreviousMediaItem);
            s.availableCommands.Add(C::SeekToPrevious, !empty);   // (hasPrevious || !live || seekable): not live
            s.availableCommands.Add(C::SeekToNextMediaItem, s.hasNextMediaItem);
            s.availableCommands.Add(C::SeekToNext, !empty && s.hasNextMediaItem);
            s.availableCommands.Add(C::SeekBack, seekable);
            s.availableCommands.Add(C::SeekForward, seekable);
            for (C c : { C::GetDeviceVolume, C::SetDeviceVolume, C::SetDeviceVolumeWithFlags, C::AdjustDeviceVolume, C::AdjustDeviceVolumeWithFlags })
                s.availableCommands.Add(c, deviceVolume != nullptr);
            state.SetValue(std::move(s));
            return state.Value();
        }
        void Publish() {
            UpdateCues();
            const PlayerState s = Refresh();
            UpdateLocks(s);
            UpdateStuck(s);
            // Each is noted before it is told, for a listener may change the player.
            if (std::exchange(toldState, s.state) != s.state) Notify([&](PlayerListener& l) { if (l.onPlaybackStateChanged) l.onPlaybackStateChanged(s.state); });
            if (std::exchange(toldPlaying, s.isPlaying) != s.isPlaying) Notify([&](PlayerListener& l) { if (l.onIsPlayingChanged) l.onIsPlayingChanged(s.isPlaying); });
            if (std::exchange(stuckDetected, false)) {
                // onStuckPlayerDetected: stopInternal with a timeout error.
                prepared = false;
                ended = false;
                Unload();
                error = PlaybackException{ .errorCode = PlaybackException::Timeout, .message = "playback made no progress" };
                Notify([&](PlayerListener& l) { if (l.onPlayerError) l.onPlayerError(*error); });
                UpdateWithFocus(playWhenReady, reason);
                Publish();
            }
        }

        // updateWakeAndWifiLock: held while it plays or buffers to play, if the wake mode asks.
        void UpdateLocks(const PlayerState& s) {
            const bool active = (s.state == PlaybackState::Ready || s.state == PlaybackState::Buffering) && s.playWhenReady;
            const bool wake = active && wakeMode != WakeMode::None, wifi = active && wakeMode == WakeMode::Network;
            if (wake == heldWake && wifi == heldWifi) return;
            heldWake = wake;
            heldWifi = wifi;
            SetPlaybackLocks(lockId, wake, wifi);
        }

        // StuckPlayerDetector: each detector restarts its timeout when what it watches changes,
        // and fails the player when the timeout passes with nothing changed.
        void Watch(Stuck& d, bool applies, std::int64_t a, std::int64_t b, int timeoutMs) {
            if (!applies) {
                if (d.active) d.timer.Cancel();
                d.active = false;
                return;
            }
            const auto now = rt::Dispatcher::Main().Now();
            if (d.active && d.item == current && d.a == a && d.b == b) {
                if (now - d.start >= std::chrono::milliseconds(timeoutMs)) stuckDetected = true;
                return;
            }
            d.active = true;
            d.start = now;
            d.item = current;
            d.a = a;
            d.b = b;
            d.timer.Cancel();
            if (timeoutMs == INT_MAX) return;
            d.timer = rt::Launch(rt::Dispatcher::Main(), [](std::weak_ptr<Shared> weak, int ms) -> rt::Task<> {
                co_await rt::Delay(ms);
                if (auto shared = weak.lock()) shared->Publish();
            }(self, timeoutMs));
        }
        void UpdateStuck(const PlayerState& s) {
            const bool hasItem = current < Count();
            Watch(stuckBuffering, s.state == PlaybackState::Buffering && s.playWhenReady && s.suppression == PlaybackSuppression::None,
                  s.bufferedPositionMs, 0, stuckBufferingMs);
            Watch(stuckPlaying, s.isPlaying, s.positionMs, 0, stuckPlayingMs);
            // Playing at (or past) the duration without ending; until then, a check when it should end.
            const bool atEnd = s.isPlaying && hasItem && s.durationMs >= 0 && s.positionMs >= s.durationMs;
            if (!atEnd) {
                stuckNotEnding.timer.Cancel();
                stuckNotEnding.active = false;
                if (s.isPlaying && hasItem && s.durationMs >= 0) {
                    const auto ms = int(std::ceil(double(s.durationMs - s.positionMs) / s.playbackParameters.speed));
                    stuckNotEnding.timer = rt::Launch(rt::Dispatcher::Main(), [](std::weak_ptr<Shared> weak, int ms) -> rt::Task<> {
                        co_await rt::Delay(ms);
                        if (auto shared = weak.lock()) shared->Publish();
                    }(self, std::max(ms, 1)));
                }
            } else {
                Watch(stuckNotEnding, true, 0, 0, stuckNotEndingMs);
            }
            // Suppressed for a reason other than a transient focus loss (none of kiln's yet).
            Watch(stuckSuppressed, s.playWhenReady && s.state != PlaybackState::Idle && s.state != PlaybackState::Ended
                                       && s.suppression != PlaybackSuppression::None && s.suppression != PlaybackSuppression::TransientAudioFocusLoss,
                  int(s.suppression), 0, stuckSuppressedMs);
        }

        // --- playlist edits (ExoPlayerImpl) -----------------------------------------------------
        void CheckRange(int from, int to, int size) const {
            if (from < 0 || from > to || to > size) throw std::out_of_range("media item range out of bounds");
        }

        // resetToFirst: the new timeline's first item (with the new shuffle order), at its default
        // position; startIndex kIndexUnset: keep the current index and position.
        void SetItems(std::vector<MediaItem> next, int startIndex, std::int64_t startPositionMs, bool resetToFirst = false) {
            const std::optional<MediaItem> before = current < Count() ? std::optional(items[std::size_t(current)]) : std::nullopt;
            const PositionInfo was = Position();
            items = std::move(next);
            ++playlistVersion;
            shuffle = shuffle.CloneAndClear().CloneAndInsert(0, Count());
            bool invalidSeek = false;
            if (resetToFirst) {
                startIndex = items.empty() ? 0 : First();
                startPositionMs = kTimeUnset;
            } else if (startIndex == kIndexUnset) {
                startIndex = current;
                startPositionMs = positionMs;
            }
            if (!items.empty() && startIndex >= Count()) {
                invalidSeek = true;   // ExoPlayerImpl: an invalid seek goes to ENDED
                startIndex = First();
                startPositionMs = kTimeUnset;
            }
            current = items.empty() ? 0 : startIndex;
            const std::optional<MediaItem> after = current < Count() ? std::optional(items[std::size_t(current)]) : std::nullopt;
            if (invalidSeek && prepared) {
                Unload();
                ended = true;
                positionMs = 0;
            } else {
                LoadCurrentIfPrepared(startPositionMs);
            }
            if (before != after || was.mediaItemIndex != current) {
                Discontinuity(was, DiscontinuityReason::Remove);
                Transition(MediaItemTransitionReason::PlaylistChanged);
            }
            Publish();
        }

        void Insert(int index, std::vector<MediaItem> added) {
            if (index < 0) throw std::out_of_range("media item index out of bounds");
            index = std::min(index, Count());
            const int count = int(added.size());
            if (count == 0) return;
            const bool wasEmpty = items.empty();
            items.insert(items.begin() + index, std::make_move_iterator(added.begin()), std::make_move_iterator(added.end()));
            ++playlistVersion;
            shuffle = shuffle.CloneAndInsert(index, count);
            if (wasEmpty) {
                current = shuffleEnabled ? First() : 0;
                LoadCurrentIfPrepared(startAtDefault ? kTimeUnset : positionMs);   // from an empty playlist: the first item plays
                Transition(MediaItemTransitionReason::PlaylistChanged);
            } else if (index <= current) {
                current += count;
            }
            Publish();
        }

        // resolveSubsequentPeriod: the item after the old current one (in playback order) that
        // is still in the playlist, as its new index; kIndexUnset when none is.
        int ResolveSubsequent(int oldCurrent, const std::vector<char>& removed, const std::vector<int>& newIndexOf,
                              const Shared& oldTimeline) const {
            int i = oldCurrent;
            for (int n = 0; n < oldTimeline.Count(); ++n) {
                i = oldTimeline.NextIndex(i, oldTimeline.repeatMode);
                if (i == kIndexUnset) break;
                if (!removed[std::size_t(i)]) return newIndexOf[std::size_t(i)];
            }
            return kIndexUnset;
        }

        void Erase(int from, int to) {
            if (from < 0 || to < from) throw std::out_of_range("media item range out of bounds");
            to = std::min(to, Count());
            if (from >= to) return;
            const PositionInfo was = Position();
            const bool removesCurrent = current >= from && current < to;
            std::vector<char> removed(items.size(), 0);
            std::vector<int> newIndexOf(items.size(), kIndexUnset);
            for (int i = 0, n = 0; i < Count(); ++i) {
                removed[std::size_t(i)] = i >= from && i < to;
                if (!removed[std::size_t(i)]) newIndexOf[std::size_t(i)] = n++;
            }
            int resolved = kIndexUnset;
            if (removesCurrent) {
                // The old timeline's navigation, before the edit.
                resolved = ResolveSubsequent(current, removed, newIndexOf, *this);
            }
            items.erase(items.begin() + from, items.begin() + to);
            ++playlistVersion;
            shuffle = shuffle.CloneAndRemove(from, to);
            if (!removesCurrent) {
                if (current >= to) current -= to - from;
                Publish();
                return;
            }
            if (resolved != kIndexUnset) {
                current = resolved;
                LoadCurrentIfPrepared(kTimeUnset);
            } else {
                // Nothing after it: ENDED, at the first item's default position.
                current = items.empty() ? 0 : First();
                positionMs = 0;
                if (prepared) {
                    Unload();
                    ended = true;
                }
            }
            Discontinuity(was, DiscontinuityReason::Remove);
            Transition(MediaItemTransitionReason::PlaylistChanged);
            Publish();
        }

        void Move(int from, int to, int newIndex) {
            CheckRange(from, to, Count());
            if (newIndex < 0) throw std::out_of_range("media item index out of bounds");
            const int count = to - from;
            newIndex = std::min(newIndex, Count() - count);
            if (count == 0 || from == newIndex) return;
            // Util.moveItems; the current item keeps playing wherever it goes.
            std::vector<int> order(items.size());
            for (int i = 0; i < Count(); ++i) order[std::size_t(i)] = i;
            std::vector<int> moved(order.begin() + from, order.begin() + to);
            order.erase(order.begin() + from, order.begin() + to);
            order.insert(order.begin() + newIndex, moved.begin(), moved.end());
            std::vector<MediaItem> next;
            next.reserve(items.size());
            int newCurrent = current;
            for (int i = 0; i < Count(); ++i) {
                next.push_back(std::move(items[std::size_t(order[std::size_t(i)])]));
                if (order[std::size_t(i)] == current) newCurrent = i;
            }
            items = std::move(next);
            ++playlistVersion;
            current = newCurrent;
            Publish();
        }
    };

    Player::Player() : m_Shared(std::make_shared<Shared>()) {
        m_Shared->self = m_Shared;
        m_Shared->Publish();   // the commands it has from the start
        if (Factory()) m_Shared->engine = Factory()();
        if (!m_Shared->engine) return;
        // Reports from the decoding thread reach the state on this (the main) thread.
        rt::Dispatcher* main = &rt::Dispatcher::Main();
        std::weak_ptr<Shared> weak = m_Shared;
        m_Shared->engine->onState = [main, weak](const PlayerState& s, std::uint64_t id) {
            main->PostFromAnyThread([weak, s, id] {
                if (auto shared = weak.lock()) shared->OnEngineState(s, id);
            });
        };
        m_Shared->engine->onLooped = [main, weak](std::uint64_t id) {
            main->PostFromAnyThread([weak, id] {
                if (auto shared = weak.lock()) shared->OnLooped(id);
            });
        };
        m_Shared->engine->onCues = [main, weak](std::vector<CuesWithTiming> cues, bool reset, std::uint64_t id, std::uint64_t selection,
                                                       std::optional<CueReplacementBehavior> mode) {
            main->PostFromAnyThread([weak, cues = std::move(cues), reset, id, selection, mode]() mutable {
                auto shared = weak.lock();
                if (!shared || id != shared->loadId || shared->loadId == 0 || selection != shared->textGeneration || shared->streamTextGroup.empty()) return;
                if (mode == CueReplacementBehavior::Replace && !std::holds_alternative<ReplacingCuesResolver>(shared->cueResolver))
                    shared->cueResolver.emplace<ReplacingCuesResolver>();
                else if (mode == CueReplacementBehavior::Merge && !std::holds_alternative<MergingCuesResolver>(shared->cueResolver))
                    shared->cueResolver.emplace<MergingCuesResolver>();
                std::visit([&](auto& resolver) {
                    if (reset) resolver.Clear();
                    for (auto& c : cues) resolver.AddCues(std::move(c), 0);
                }, shared->cueResolver);
                shared->Publish();
            });
        };
        m_Shared->engine->onRenderedFirstFrame = [main, weak](std::uint64_t id) {
            main->PostFromAnyThread([weak, id] {
                auto shared = weak.lock();
                if (!shared || id != shared->loadId || shared->loadId == 0) return;
                shared->Notify([](PlayerListener& l) { if (l.onRenderedFirstFrame) l.onRenderedFirstFrame(); });
            });
        };
    }

    Player::~Player() = default;

    const PlayerState& Player::State() const { return m_Shared->state.Value(); }
    rt::MutableStateFlow<PlayerState>& Player::StateFlow() { return m_Shared->state; }

    void Player::SetMediaUri(std::string uri) {
        if (uri.empty()) {
            ClearMediaItems();
            return;
        }
        SetMediaItem(MediaItem::FromUri(std::move(uri)));
        Prepare();
    }

    // --- the playlist --------------------------------------------------------------------------

    void Player::SetMediaItems(std::vector<MediaItem> items, bool resetPosition) {
        Shared& s = *m_Shared;
        if (resetPosition) {
            s.SetItems(std::move(items), 0, kTimeUnset, /* resetToFirst= */ true);
        } else {
            s.SetItems(std::move(items), kIndexUnset, kTimeUnset);
        }
    }
    void Player::SetMediaItems(std::vector<MediaItem> items, int startIndex, std::int64_t startPositionMs) {
        if (startIndex < kIndexUnset) throw std::out_of_range("media item index out of bounds");
        m_Shared->SetItems(std::move(items), startIndex, startIndex == kIndexUnset ? kTimeUnset : startPositionMs);
    }
    void Player::SetMediaItem(MediaItem item, bool resetPosition) {
        std::vector<MediaItem> v;
        v.push_back(std::move(item));
        SetMediaItems(std::move(v), resetPosition);
    }
    void Player::SetMediaItem(MediaItem item, std::int64_t startPositionMs) {
        std::vector<MediaItem> v;
        v.push_back(std::move(item));
        SetMediaItems(std::move(v), 0, startPositionMs);
    }
    void Player::AddMediaItem(MediaItem item) { AddMediaItem(MediaItemCount(), std::move(item)); }
    void Player::AddMediaItem(int index, MediaItem item) {
        std::vector<MediaItem> v;
        v.push_back(std::move(item));
        AddMediaItems(index, std::move(v));
    }
    void Player::AddMediaItems(std::vector<MediaItem> items) { AddMediaItems(MediaItemCount(), std::move(items)); }
    void Player::AddMediaItems(int index, std::vector<MediaItem> items) { m_Shared->Insert(index, std::move(items)); }
    void Player::MoveMediaItem(int currentIndex, int newIndex) {
        if (currentIndex >= 0 && currentIndex < MediaItemCount() && newIndex >= 0) MoveMediaItems(currentIndex, currentIndex + 1, newIndex);
    }
    void Player::MoveMediaItems(int fromIndex, int toIndex, int newIndex) {
        m_Shared->Move(fromIndex, std::min(toIndex, MediaItemCount()), newIndex);
    }
    void Player::ReplaceMediaItem(int index, MediaItem item) {
        std::vector<MediaItem> v;
        v.push_back(std::move(item));
        ReplaceMediaItems(index, index + 1, std::move(v));
    }
    void Player::ReplaceMediaItems(int fromIndex, int toIndex, std::vector<MediaItem> items) {
        Shared& s = *m_Shared;
        toIndex = std::min(toIndex, s.Count());
        s.CheckRange(fromIndex, toIndex, s.Count());
        // ExoPlayerImpl.replaceMediaItems: an item replaced by one with the same URI keeps playing
        // (its media source updated); otherwise the new ones go in after the range, which is then
        // removed (the current item resolving to the first of them).
        const bool sameSources = int(items.size()) == toIndex - fromIndex &&
            std::equal(items.begin(), items.end(), s.items.begin() + fromIndex, [](const MediaItem& a, const MediaItem& b) {
                return a.uri == b.uri && a.mimeType == b.mimeType && a.clippingConfiguration == b.clippingConfiguration;
            });
        if (sameSources) {
            const bool touchesCurrent = s.current >= fromIndex && s.current < toIndex;
            std::move(items.begin(), items.end(), s.items.begin() + fromIndex);
            if (touchesCurrent) s.Transition(MediaItemTransitionReason::PlaylistChanged);
            s.Publish();
            return;
        }
        s.Insert(toIndex, std::move(items));
        s.Erase(fromIndex, toIndex);
    }
    void Player::RemoveMediaItem(int index) {
        if (index >= 0 && index < MediaItemCount()) RemoveMediaItems(index, index + 1);
    }
    void Player::RemoveMediaItems(int fromIndex, int toIndex) { m_Shared->Erase(fromIndex, toIndex); }
    void Player::ClearMediaItems() { m_Shared->Erase(0, MediaItemCount()); }
    int Player::MediaItemCount() const { return m_Shared->Count(); }
    const MediaItem& Player::MediaItemAt(int index) const { return m_Shared->items.at(std::size_t(index)); }
    int Player::CurrentMediaItemIndex() const { return m_Shared->current; }
    std::optional<MediaItem> Player::CurrentMediaItem() const {
        const Shared& s = *m_Shared;
        return s.current < s.Count() ? std::optional(s.items[std::size_t(s.current)]) : std::nullopt;
    }
    int Player::NextMediaItemIndex() const { return m_Shared->NextIndex(m_Shared->current, m_Shared->NavigationMode()); }
    int Player::PreviousMediaItemIndex() const { return m_Shared->PreviousIndex(m_Shared->current, m_Shared->NavigationMode()); }
    bool Player::HasNextMediaItem() const { return NextMediaItemIndex() != kIndexUnset; }
    bool Player::HasPreviousMediaItem() const { return PreviousMediaItemIndex() != kIndexUnset; }
    void Player::SetPlaylistMetadata(MediaMetadata metadata) {
        Shared& s = *m_Shared;
        if (s.playlistMetadata == metadata) return;
        s.playlistMetadata = std::move(metadata);
        ++s.playlistVersion;
        s.Notify([&](PlayerListener& l) { if (l.onPlaylistMetadataChanged) l.onPlaylistMetadataChanged(s.playlistMetadata); });
        s.Publish();
    }
    const MediaMetadata& Player::PlaylistMetadata() const { return m_Shared->playlistMetadata; }

    void Player::Prepare() {
        Shared& s = *m_Shared;
        if (s.prepared && !s.error) return;
        s.prepared = true;
        if (s.items.empty()) {
            s.ended = true;
            s.error.reset();
        } else {
            s.Load(s.startAtDefault ? kTimeUnset : s.positionMs);
        }
        s.UpdateWithFocus(s.playWhenReady, s.reason);
        s.Publish();
    }
    void Player::Stop() {
        Shared& s = *m_Shared;
        if (!s.prepared) return;
        s.prepared = false;
        s.ended = false;
        s.error.reset();
        s.Unload();
        s.UpdateWithFocus(s.playWhenReady, s.reason);
        s.Publish();
    }
    void Player::Play() { SetPlayWhenReady(true, PlayWhenReadyChangeReason::UserRequest); }
    void Player::Pause() { SetPlayWhenReady(false, PlayWhenReadyChangeReason::UserRequest); }
    void Player::SetPlayWhenReady(bool play, PlayWhenReadyChangeReason reason) { m_Shared->UpdateWithFocus(play, reason); }

    // --- seeking (BasePlayer) ------------------------------------------------------------------

    void Player::SeekTo(std::int64_t ms) { SeekTo(m_Shared->current, ms); }
    void Player::SeekTo(int index, std::int64_t ms) {
        Shared& s = *m_Shared;
        if (index < 0) throw std::out_of_range("media item index out of bounds");
        // ExoPlayerImpl.seekTo: past the end of a non-empty playlist is ignored.
        if (!s.items.empty() && index >= s.Count()) return;
        const PositionInfo was = s.Position();
        const bool itemChanges = index != s.current;
        const std::int64_t pos = ms == kTimeUnset ? 0 : std::max<std::int64_t>(ms, 0);
        if (s.items.empty()) {
            s.positionMs = pos;
            s.Publish();
            return;
        }
        s.current = index;
        if (!s.prepared) {
            s.positionMs = pos;
            s.startAtDefault = ms == kTimeUnset;
        } else if (itemChanges || s.ended || s.error || !s.engine || s.loadId == 0) {
            s.Load(ms);
        } else {
            const MediaItem& m = s.items[std::size_t(s.current)];
            s.positionMs = pos;
            s.engine->SeekTo(Shared::MediaStartMs(m, ms));
        }
        s.Discontinuity(was, DiscontinuityReason::Seek);
        if (itemChanges) s.Transition(MediaItemTransitionReason::Seek);
        s.Publish();
    }
    void Player::PressPlay() {
        if (State().state == PlaybackState::Idle) Prepare();
        else if (State().state == PlaybackState::Ended) SeekToDefaultPosition();
        Play();
    }
    void Player::SeekToDefaultPosition() { SeekTo(m_Shared->current, kTimeUnset); }
    void Player::SeekToDefaultPosition(int index) { SeekTo(index, kTimeUnset); }
    // seekToOffset: clamped to the item.
    void Player::SeekBack() {
        const PlayerState& st = State();
        std::int64_t p = std::max<std::int64_t>(st.positionMs - m_Shared->seekBackMs, 0);
        SeekTo(p);
    }
    void Player::SeekForward() {
        const PlayerState& st = State();
        std::int64_t p = st.positionMs + m_Shared->seekForwardMs;
        if (st.durationMs >= 0) p = std::min(p, st.durationMs);
        SeekTo(std::max<std::int64_t>(p, 0));
    }
    void Player::SeekToNextMediaItem() {
        Shared& s = *m_Shared;
        const int next = NextMediaItemIndex();
        if (next == kIndexUnset) return;
        if (next == s.current) {
            // repeatCurrentMediaItem
            const PositionInfo was = s.Position();
            SeekTo(s.current, kTimeUnset);
            s.Transition(MediaItemTransitionReason::Repeat);
            (void)was;
            return;
        }
        SeekTo(next, kTimeUnset);
    }
    void Player::SeekToPreviousMediaItem() {
        Shared& s = *m_Shared;
        const int previous = PreviousMediaItemIndex();
        if (previous == kIndexUnset) return;
        if (previous == s.current) {
            SeekTo(s.current, kTimeUnset);
            s.Transition(MediaItemTransitionReason::Repeat);
            return;
        }
        SeekTo(previous, kTimeUnset);
    }
    void Player::SeekToNext() {
        if (m_Shared->items.empty()) return;
        if (HasNextMediaItem()) SeekToNextMediaItem();
    }
    void Player::SeekToPrevious() {
        Shared& s = *m_Shared;
        if (s.items.empty()) return;
        if (HasPreviousMediaItem() && State().positionMs <= s.maxSeekToPreviousMs) SeekToPreviousMediaItem();
        else SeekTo(s.current, 0);
    }
    void Player::SetSeekBackIncrementMs(std::int64_t ms) {
        if (ms <= 0) throw std::invalid_argument("seek back increment must be positive");
        m_Shared->seekBackMs = ms;
    }
    void Player::SetSeekForwardIncrementMs(std::int64_t ms) {
        if (ms <= 0) throw std::invalid_argument("seek forward increment must be positive");
        m_Shared->seekForwardMs = ms;
    }
    void Player::SetMaxSeekToPreviousPositionMs(std::int64_t ms) {
        if (ms < 0) throw std::invalid_argument("max seek to previous position must not be negative");
        m_Shared->maxSeekToPreviousMs = ms;
    }
    std::int64_t Player::SeekBackIncrementMs() const { return m_Shared->seekBackMs; }
    std::int64_t Player::SeekForwardIncrementMs() const { return m_Shared->seekForwardMs; }
    std::int64_t Player::MaxSeekToPreviousPositionMs() const { return m_Shared->maxSeekToPreviousMs; }

    void Player::SetRepeatMode(RepeatMode mode) {
        Shared& s = *m_Shared;
        if (s.repeatMode == mode) return;
        s.repeatMode = mode;
        if (s.engine && s.loadId) s.engine->SetRepeat(s.EngineRepeats());
        s.Publish();
    }
    RepeatMode Player::GetRepeatMode() const { return m_Shared->repeatMode; }
    void Player::SetRepeat(bool repeat) { SetRepeatMode(repeat ? RepeatMode::One : RepeatMode::Off); }
    void Player::SetShuffleModeEnabled(bool enabled) {
        Shared& s = *m_Shared;
        if (s.shuffleEnabled == enabled) return;
        s.shuffleEnabled = enabled;
        s.Publish();
    }
    bool Player::ShuffleModeEnabled() const { return m_Shared->shuffleEnabled; }
    void Player::SetShuffleOrder(ShuffleOrder order) {
        if (order.Length() != MediaItemCount()) throw std::invalid_argument("the shuffle order's length must be the playlist's");
        m_Shared->shuffle = std::move(order);
        m_Shared->Publish();
    }

    void Player::SetPlaybackParameters(PlaybackParameters p) {
        if (!(p.speed > 0) || !(p.pitch > 0)) throw std::invalid_argument("playback speed and pitch must be more than 0");
        Shared& s = *m_Shared;
        if (s.parameters == p) return;
        s.RebasePosition();
        s.parameters = p;
        if (s.engine) s.engine->SetPlaybackParameters(p);
        s.Publish();
    }
    bool Player::IsCommandAvailable(PlayerCommand c) const { return State().availableCommands.Contains(c); }
    int Player::BufferedPercentage() const {
        const PlayerState& s = State();
        if (s.durationMs < 0) return 0;
        if (s.durationMs == 0) return 100;
        return int(std::clamp<std::int64_t>(s.bufferedPositionMs * 100 / s.durationMs, 0, 100));
    }
    std::int64_t Player::TotalBufferedDurationMs() const { return std::max<std::int64_t>(State().bufferedPositionMs - State().positionMs, 0); }
    bool Player::IsCurrentMediaItemSeekable() const { return State().isCurrentMediaItemSeekable; }
    bool Player::IsCurrentMediaItemLive() const { return State().isCurrentMediaItemLive; }
    bool Player::IsCurrentMediaItemDynamic() const { return State().isCurrentMediaItemDynamic; }
    std::int64_t Player::CurrentLiveOffsetMs() const {
        const PlayerState& st = State();
        if (!st.isCurrentMediaItemLive || st.windowStartTimeMs == kTimeUnset) return kTimeUnset;
        const std::int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        return nowMs + st.windowClockOffsetMs - st.windowStartTimeMs - st.positionMs;
    }

    void Player::SetTrackSelectionParameters(TrackSelectionParameters p) {
        Shared& s = *m_Shared;
        if (s.trackSelection == p) return;
        s.trackSelection = std::move(p);
        if (s.engine && s.loadId) s.engine->SetTrackSelectionParameters(s.trackSelection);
        s.LoadText();
        s.Publish();
    }
    const TrackSelectionParameters& Player::GetTrackSelectionParameters() const { return m_Shared->trackSelection; }

    void Player::SetPlaybackSpeed(float speed) { SetPlaybackParameters(m_Shared->parameters.WithSpeed(speed)); }
    const PlaybackParameters& Player::GetPlaybackParameters() const { return m_Shared->parameters; }

    void Player::SetVolume(float volume) {
        m_Shared->volume = volume < 0 ? 0 : volume > 1 ? 1 : volume;
        m_Shared->ApplyVolume();
    }
    float Player::Volume() const { return m_Shared->volume; }
    void Player::Mute() {
        if (m_Shared->volume == 0) return;
        m_Shared->unmuteVolume = m_Shared->volume;
        SetVolume(0);
    }
    void Player::Unmute() {
        if (m_Shared->volume != 0) return;
        SetVolume(m_Shared->unmuteVolume);
    }

    int Player::AddListener(PlayerListener listener) {
        const int id = m_Shared->nextListener++;
        m_Shared->listeners.emplace(id, std::move(listener));
        return id;
    }
    void Player::RemoveListener(int id) { m_Shared->listeners.erase(id); }

    void Player::Shared::SetSurface(ui::PlatformSurface surface) {
        // An ordinary view being destroyed may not withdraw a newer protected view.
        if (!surface.nativeWindow && activeProtectedView) return;
        if (activeProtectedView) newestProtectedView = activeProtectedView + 1;
        activeProtectedView = 0;
        if (engine) engine->SetSurface(surface);
    }
    void Player::SetSurface(ui::PlatformSurface surface) { m_Shared->SetSurface(surface); }
    detail::VideoOutput detail::VideoOutputOf(Player& player) {
        return { player.m_Shared->outputId, [weak = std::weak_ptr(player.m_Shared)](ui::PlatformSurface surface) {
            if (const auto p = weak.lock()) p->SetSurface(surface);
        } };
    }

    namespace {
        struct ProtectedOutputRegistration;
        using ProtectedViewMap = std::map<std::uint64_t, std::weak_ptr<ProtectedOutputRegistration>>;
        const auto& ProtectedViews() {
            static const auto views = std::make_shared<ProtectedViewMap>();
            return views;
        }
        struct ProtectedOutputRegistration {
            std::uint64_t id;
            std::shared_ptr<ProtectedViewMap> views = ProtectedViews();
            kiln::Function<bool(std::optional<detail::ProtectedVideoWindow>)> update;
            ~ProtectedOutputRegistration() { views->erase(id); if (update) update(std::nullopt); }
        };
    }

    detail::ProtectedVideoBinding detail::BindProtectedVideoView(Player& player) {
        static std::uint64_t next = 1; // Android view callbacks and bindings run on the main thread.
        auto binding = std::make_shared<ProtectedOutputRegistration>();
        binding->id = next++;
        binding->update = [weak = std::weak_ptr(player.m_Shared), id = binding->id](std::optional<ProtectedVideoWindow> window) {
            const auto p = weak.lock();
            if (!p || !p->engine) return false;
            if (window) {
                if (id < p->newestProtectedView) return false; // a retired view cannot reattach
                p->newestProtectedView = p->activeProtectedView = id;
            } else {
                if (id != p->activeProtectedView) return false;
                p->activeProtectedView = 0;
            }
            p->engine->SetProtectedSurface(std::move(window));
            return true;
        };
        ProtectedViews()->emplace(binding->id, binding);
        return { binding->id, std::move(binding) };
    }

    bool detail::DeliverProtectedVideoWindow(std::uint64_t token, std::optional<ProtectedVideoWindow> surface) {
        const auto it = ProtectedViews()->find(token);
        if (it == ProtectedViews()->end()) return false;
        const auto binding = it->second.lock();
        return binding && binding->update(std::move(surface));
    }
    void Player::SetDeviceVolumeControlEnabled(bool enabled) {
        Shared& s = *m_Shared;
        if (enabled == bool(s.deviceVolume)) return;
        if (!enabled) s.deviceVolume.reset();
        else {
            std::weak_ptr<Shared> weak = s.self;
            auto changed = [weak](auto&&...) { if (auto shared = weak.lock()) shared->Publish(); };
            s.deviceVolume = std::make_unique<StreamVolumeManager>(VolumeControlStream(s.audioAttributes), changed, changed);
        }
        s.Publish();
    }
    void Player::SetDeviceVolume(int volume, int flags) { if (m_Shared->deviceVolume) m_Shared->deviceVolume->SetVolume(volume, flags); }
    void Player::IncreaseDeviceVolume(int flags) { if (m_Shared->deviceVolume) m_Shared->deviceVolume->IncreaseVolume(flags); }
    void Player::DecreaseDeviceVolume(int flags) { if (m_Shared->deviceVolume) m_Shared->deviceVolume->DecreaseVolume(flags); }
    void Player::SetDeviceMuted(bool muted, int flags) { if (m_Shared->deviceVolume) m_Shared->deviceVolume->SetMuted(muted, flags); }
    void Player::SetWakeMode(WakeMode mode) {
        m_Shared->wakeMode = mode;
        m_Shared->Publish();
    }
    void Player::SetStuckDetectionTimeoutsMs(int buffering, int playing, int notEnding, int suppressed) {
        Shared& s = *m_Shared;
        s.stuckBufferingMs = buffering;
        s.stuckPlayingMs = playing;
        s.stuckNotEndingMs = notEnding;
        s.stuckSuppressedMs = suppressed;
        for (auto* d : { &s.stuckBuffering, &s.stuckPlaying, &s.stuckNotEnding, &s.stuckSuppressed }) {
            d->timer.Cancel();
            d->active = false;
        }
        s.Publish();
    }

    void Player::SetAudioAttributes(AudioAttributes attributes, bool handleAudioFocus) {
        m_Shared->audioAttributes = attributes;
        if (m_Shared->deviceVolume) m_Shared->deviceVolume->SetStreamType(VolumeControlStream(attributes));
        m_Shared->focus.SetAudioAttributes(handleAudioFocus ? std::optional(attributes) : std::nullopt);
        if (m_Shared->engine) m_Shared->engine->SetAudioAttributes(attributes);
        m_Shared->UpdateWithFocus(m_Shared->playWhenReady, m_Shared->reason);
    }
    void Player::SetHandleAudioBecomingNoisy(bool handle) { m_Shared->noisy.SetEnabled(handle); }

    FrameRelease DecideFrameRelease(const FrameTiming& t) {
        // shouldForceRelease: the first frame always shows (even paused); later, a late frame
        // shows when none has for 100 ms (MediaCodecVideoRenderer.shouldForceRenderOutputBuffer).
        if (!t.firstFrameRendered) return FrameRelease::Immediately;
        if (!t.started) return FrameRelease::TryAgainLater;
        if (t.earlyUs < kLateThresholdUs && t.sinceLastReleaseUs > 100'000) return FrameRelease::Immediately;
        if (t.earlyUs < kLateThresholdUs && !t.lastFrame) return FrameRelease::Drop;
        if (t.earlyUs > kEarlySchedulingThresholdUs) return FrameRelease::TryAgainLater;
        return FrameRelease::Scheduled;
    }

}
