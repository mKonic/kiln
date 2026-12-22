#pragma once

// Playing audio and video: a Player in media3's model (Player, ExoPlayer's renderers), decoding
// on its own thread. On Android it reads with AMediaExtractor, decodes with AMediaCodec into the
// surface of a VideoSurface (kiln/foundation/VideoSurface.h) and plays sound through AAudio, the
// video's frames released against the audio clock the way media3's VideoFrameReleaseControl
// releases them.
//
//   auto& player = c.RememberNew<media::Player>({}, {});   // released when it leaves the composition
//   player.SetMediaUri("asset:///intro.mp4");
//   player.Play();
//   VideoSurface(FillMax(Modifier{}, Axis::Horizontal), player);
//   const media::PlayerState& s = rt::CollectAsState(player.StateFlow(), ...);
//
// Sources: asset:///path, file:///path or an absolute path, content:// URIs, http(s):// URLs
// (android.permission.INTERNET). Where there is no engine (the desktop), the state reports an
// error.
//
// A playlist follows media3's Player: SetMediaItems, then Prepare (SetMediaUri is one item,
// prepared); the items play one after another, with repeat and shuffle modes, next / previous
// as BasePlayer has them, and playback speed.

#include "kiln/media/AudioFocus.h"
#include "kiln/media/Cue.h"
#include "kiln/media/MediaItem.h"
#include "kiln/media/TrackSelection.h"
#include "kiln/runtime/Flow.h"
#include "kiln/ui/ExternalSurface.h"
#include "kiln/media/internal/ProtectedVideoOutput.h"
#include <kiln/Function.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace kiln::media {

    // Player.STATE_*.
    enum class PlaybackState {
        Idle,        // no media, or it failed (error)
        Buffering,   // preparing, or catching up after a seek
        Ready,       // can play at once
        Ended,       // played to the end
    };

    // Player.PLAYBACK_SUPPRESSION_REASON_*: why a player that would play does not.
    enum class PlaybackSuppression { None, TransientAudioFocusLoss };

    // Player.PLAY_WHEN_READY_CHANGE_REASON_*: what last changed playWhenReady.
    enum class PlayWhenReadyChangeReason { UserRequest, AudioFocusLoss, AudioBecomingNoisy };

    // Player.REPEAT_MODE_*.
    enum class RepeatMode { Off, One, All };
    // Player.MEDIA_ITEM_TRANSITION_REASON_*.
    enum class MediaItemTransitionReason { Repeat, Auto, Seek, PlaylistChanged };
    // Player.DISCONTINUITY_REASON_*.
    enum class DiscontinuityReason { AutoTransition, Seek, SeekAdjustment, Skip, Remove, Internal, SilenceSkip };

    // Player.PositionInfo: where playback was or is.
    struct PositionInfo {
        int mediaItemIndex = 0;
        std::int64_t positionMs = 0;
        std::string mediaId;
        bool operator==(const PositionInfo&) const = default;
    };

    // Player.Command (media3's numbers): what the player can do now.
    enum class PlayerCommand {
        PlayPause = 1, Prepare = 2, Stop = 3, SeekToDefaultPosition = 4, SeekInCurrentMediaItem = 5, SeekToPreviousMediaItem = 6,
        SeekToPrevious = 7, SeekToNextMediaItem = 8, SeekToNext = 9, SeekToMediaItem = 10, SeekBack = 11, SeekForward = 12,
        SetSpeedAndPitch = 13, SetShuffleMode = 14, SetRepeatMode = 15, GetCurrentMediaItem = 16, GetTimeline = 17, GetMetadata = 18,
        SetPlaylistMetadata = 19, ChangeMediaItems = 20, GetAudioAttributes = 21, GetVolume = 22, SetVolume = 24, SetVideoSurface = 27,
        GetText = 28, SetTrackSelectionParameters = 29, GetTracks = 30, SetMediaItem = 31, Release = 32, SetAudioAttributes = 35,
        GetDeviceVolume = 23, SetDeviceVolume = 25, AdjustDeviceVolume = 26, SetDeviceVolumeWithFlags = 33, AdjustDeviceVolumeWithFlags = 34,
    };
    // C.WAKE_MODE_*: what the player keeps awake while it plays (or is about to): nothing, the CPU
    // (a partial wake lock), or the CPU and Wi-Fi (for streams). Needs android.permission.WAKE_LOCK.
    enum class WakeMode { None = 0, Local = 1, Network = 2 };
    // DeviceInfo: where the sound plays and its volume range (local playback: the stream's).
    struct DeviceInfo {
        enum class PlaybackType { Local = 0, Remote = 1 };
        PlaybackType playbackType = PlaybackType::Local;
        int minVolume = 0, maxVolume = 0;
        bool operator==(const DeviceInfo&) const = default;
    };
    // Player.Commands.
    struct Commands {
        std::uint64_t bits = 0;
        bool Contains(PlayerCommand c) const { return (bits >> int(c)) & 1; }
        void Add(PlayerCommand c, bool add = true) { if (add) bits |= std::uint64_t(1) << int(c); }
        bool operator==(const Commands&) const = default;
    };

    struct PlayerState {
        PlaybackState state = PlaybackState::Idle;
        bool playWhenReady = false;   // Play() was called (and not Pause(), nor lost to another app)
        PlayWhenReadyChangeReason playWhenReadyChangeReason = PlayWhenReadyChangeReason::UserRequest;
        PlaybackSuppression suppression = PlaybackSuppression::None;
        bool isPlaying = false;       // ready, playing and not suppressed
        std::int64_t positionMs = 0;
        std::int64_t durationMs = -1; // unknown
        bool hasVideo = false, hasAudio = false;
        int videoWidth = 0, videoHeight = 0;
        int rotationDegrees = 0;      // how the video is meant to be turned (clockwise)
        // As shown (getVideoSize): the decoded size, turned as the surface shows it, with the
        // pixel aspect ratio; 0 x 0 until a frame is shown. A video's shape is
        // width * pixelWidthHeightRatio / height.
        VideoSize videoSize;
        std::string error;            // why playback stopped, when it failed (playerError's message)
        std::optional<PlaybackException> playerError;
        bool isLoading = false;               // the source is being read
        std::int64_t bufferedPositionMs = 0;  // how far it is read ahead (in the current item)
        // The playlist (getCurrentMediaItemIndex, getMediaItemCount ...).
        int currentMediaItemIndex = 0;
        int mediaItemCount = 0;
        std::uint32_t playlistVersion = 0;    // changes with the playlist or its metadata (onTimelineChanged, onPlaylistMetadataChanged)
        std::string currentMediaId;
        MediaMetadata mediaMetadata;          // the current item's (getMediaMetadata)
        bool hasNextMediaItem = false, hasPreviousMediaItem = false;
        RepeatMode repeatMode = RepeatMode::Off;
        bool shuffleModeEnabled = false;
        PlaybackParameters playbackParameters;
        // getCurrentCues: the subtitles showing now (the selected text track's, at the position).
        CueGroup currentCues;
        // getCurrentTracks: the current item's tracks and which play (the media's, then its
        // subtitles').
        Tracks tracks;
        // getAvailableCommands (Util.getAvailableCommands over ExoPlayer's permanent ones).
        Commands availableCommands;
        bool isCurrentMediaItemSeekable = false;   // its window's duration is known
        // Timeline.Window's live fields: a live stream (isLive: it has a live configuration), one
        // whose window moves (isDynamic), the configuration it plays with (the item's with the
        // media's values filled in), the wall-clock time of the window's start (kTimeUnset: not
        // known) and the server's clock less the device's.
        bool isCurrentMediaItemLive = false, isCurrentMediaItemDynamic = false;
        std::optional<MediaItem::LiveConfiguration> currentLiveConfiguration;
        std::int64_t windowStartTimeMs = kTimeUnset;
        std::int64_t windowClockOffsetMs = 0;
        // Timeline.Window.getPositionInFirstPeriodMs: where the window starts in its period (an
        // adaptive stream's live window moves along it); positions are in the window.
        std::int64_t positionInFirstPeriodMs = 0;
        // getDeviceInfo / getDeviceVolume / isDeviceMuted (with device volume control on).
        DeviceInfo deviceInfo;
        int deviceVolume = 0;
        bool deviceMuted = false;
        bool operator==(const PlayerState&) const = default;
    };

    // Player.Listener's discrete events (the rest of its callbacks are PlayerState changes).
    struct PlayerListener {
        kiln::Function<void(const std::optional<MediaItem>& item, MediaItemTransitionReason reason)> onMediaItemTransition;
        kiln::Function<void(const PositionInfo& oldPosition, const PositionInfo& newPosition, DiscontinuityReason reason)> onPositionDiscontinuity;
        kiln::Function<void(const PlaybackException& error)> onPlayerError;
        kiln::Function<void(const MediaMetadata& metadata)> onPlaylistMetadataChanged;
        // The first frame since the item loaded, a seek or a new surface is on the surface.
        kiln::Function<void()> onRenderedFirstFrame;
        // The subtitles showing changed (onCues).
        kiln::Function<void(const CueGroup& cues)> onCues;
        kiln::Function<void(PlaybackState state)> onPlaybackStateChanged;
        kiln::Function<void(bool isPlaying)> onIsPlayingChanged;
    };

    // One item for the engine to play (empty uri: stop and release).
    struct EngineLoad {
        std::string uri, mimeType;
        std::int64_t startPositionMs = 0;                 // where to start (in the media; kTimeUnset: the default position)
        std::int64_t clipStartMs = 0;                     // where a repeat starts again
        std::int64_t endPositionMs = kTimeEndOfSource;   // the clipped end
        std::uint64_t loadId = 0;                         // reported back with its states
        TrackSelectionParameters trackSelection;          // which of its tracks to play
        MediaItem::LiveConfiguration liveConfiguration;   // the item's, for a live stream
        std::optional<MediaItem::DrmConfiguration> drmConfiguration;
    };

    // What decodes: the platform's engine. Its methods are called on the main thread; it reports
    // its state from any thread.
    class PlayerEngine {
    public:
        virtual ~PlayerEngine() = default;
        // The player is going away. False: the engine is still busy (connecting), and is destroyed
        // on another thread, so that its player does not hold up the app.
        virtual bool Quit() { return true; }
        virtual void Load(EngineLoad load) = 0;
        virtual void SetPlayWhenReady(bool play) = 0;
        // kTimeUnset: the default position (a live stream's live edge less its target offset).
        virtual void SeekTo(std::int64_t positionMs) = 0;
        virtual void SetRepeat(bool repeat) = 0;
        virtual void SetVolume(float volume) = 0;
        // The stream's usage and content type (AAudio's), before it opens.
        virtual void SetAudioAttributes(AudioAttributes) {}
        // The video's output; nativeWindow null: none (frames are decoded and dropped).
        virtual void SetSurface(ui::PlatformSurface surface) = 0;
        // A separate lease for Android's secure SurfaceView, never a property of an app surface.
        virtual void SetProtectedSurface(std::optional<detail::ProtectedVideoWindow>) {}
        // Speed (the audio time-stretched, its pitch kept unless pitch says otherwise).
        virtual void SetPlaybackParameters(PlaybackParameters) {}
        // New track preferences for the current load (it reports its Tracks with what plays).
        virtual void SetTrackSelectionParameters(TrackSelectionParameters) {}
        // The text track of the media's own (one of its Text groups) the player chose; "" none.
        // Its cues come through onCues, timed on the period's timeline and tagged with the selection.
        virtual void SetTextTrack(std::string /*groupId*/, int /*track*/, std::uint64_t /*selection*/) {}
        // The state of the load it belongs to; looped: repeat started the item again.
        kiln::Function<void(const PlayerState&, std::uint64_t loadId)> onState;
        kiln::Function<void(std::uint64_t loadId)> onLooped;
        kiln::Function<void(std::uint64_t loadId)> onRenderedFirstFrame;
        // Cues of the chosen text track as they load; reset: forget the ones before (a seek, a
        // new track). The detected mode can override what the manifest declared (HLS WebVTT
        // can be a standalone text file or an MP4 sample).
        kiln::Function<void(std::vector<CuesWithTiming> cues, bool reset, std::uint64_t loadId, std::uint64_t selection,
                            std::optional<CueReplacementBehavior> mode)> onCues;
    };
    // The platform's engines (Android installs one; tests install their own). Gives the one before.
    kiln::Function<std::unique_ptr<PlayerEngine>()> SetPlayerEngineFactory(kiln::Function<std::unique_ptr<PlayerEngine>()> factory);

    class Player {
    public:
        Player();
        ~Player();
        Player(const Player&) = delete;
        Player& operator=(const Player&) = delete;

        // One item, prepared (setMediaItem + prepare); empty clears the playlist.
        void SetMediaUri(std::string uri);

        // --- the playlist (Player's) ---------------------------------------------------------
        // resetPosition: start at the first item's default position; otherwise keep the current
        // index and position.
        void SetMediaItems(std::vector<MediaItem> items, bool resetPosition = true);
        // startIndex kIndexUnset with startPositionMs kTimeUnset: as resetPosition false.
        void SetMediaItems(std::vector<MediaItem> items, int startIndex, std::int64_t startPositionMs);
        void SetMediaItem(MediaItem item, bool resetPosition = true);
        void SetMediaItem(MediaItem item, std::int64_t startPositionMs);
        void AddMediaItem(MediaItem item);
        void AddMediaItem(int index, MediaItem item);
        void AddMediaItems(std::vector<MediaItem> items);
        void AddMediaItems(int index, std::vector<MediaItem> items);
        void MoveMediaItem(int currentIndex, int newIndex);
        void MoveMediaItems(int fromIndex, int toIndex, int newIndex);
        void ReplaceMediaItem(int index, MediaItem item);
        void ReplaceMediaItems(int fromIndex, int toIndex, std::vector<MediaItem> items);
        void RemoveMediaItem(int index);
        void RemoveMediaItems(int fromIndex, int toIndex);
        void ClearMediaItems();
        int MediaItemCount() const;
        const MediaItem& MediaItemAt(int index) const;
        int CurrentMediaItemIndex() const;
        std::optional<MediaItem> CurrentMediaItem() const;
        int NextMediaItemIndex() const;       // kIndexUnset at the end (with the repeat mode)
        int PreviousMediaItemIndex() const;
        bool HasNextMediaItem() const;
        bool HasPreviousMediaItem() const;
        void SetPlaylistMetadata(MediaMetadata metadata);
        const MediaMetadata& PlaylistMetadata() const;

        // Loads the playlist (Idle to Buffering; Ended when it is empty); Stop goes back to Idle,
        // keeping the playlist and the position.
        void Prepare();
        void Stop();
        void Play();
        void Pause();
        // Util.handlePlayButtonAction, shouldShowPlayButton and handlePlayPauseButtonAction: a play button
        // prepares what is idle and starts again what has ended.
        void PressPlay();
        static bool ShouldShowPlayButton(const PlayerState& s) {
            return !s.playWhenReady || s.state == PlaybackState::Idle || s.state == PlaybackState::Ended;
        }
        void PlayOrPause() { ShouldShowPlayButton(State()) ? PressPlay() : Pause(); }

        // --- seeking (BasePlayer's) ----------------------------------------------------------
        void SeekTo(std::int64_t positionMs);
        void SeekTo(int mediaItemIndex, std::int64_t positionMs);
        void SeekToDefaultPosition();
        void SeekToDefaultPosition(int mediaItemIndex);
        void SeekBack();
        void SeekForward();
        void SeekToNextMediaItem();
        void SeekToPreviousMediaItem();
        // The next item, or nothing at the end.
        void SeekToNext();
        // The previous item within the first MaxSeekToPreviousPositionMs of this one; otherwise
        // the start of this one.
        void SeekToPrevious();
        void SetSeekBackIncrementMs(std::int64_t ms);       // 5000
        void SetSeekForwardIncrementMs(std::int64_t ms);    // 15000
        void SetMaxSeekToPreviousPositionMs(std::int64_t ms);   // 3000
        std::int64_t SeekBackIncrementMs() const;
        std::int64_t SeekForwardIncrementMs() const;
        std::int64_t MaxSeekToPreviousPositionMs() const;

        void SetRepeatMode(RepeatMode mode);
        RepeatMode GetRepeatMode() const;
        // Starts again at the end: RepeatMode One, or Off.
        void SetRepeat(bool repeat);
        void SetShuffleModeEnabled(bool enabled);
        bool ShuffleModeEnabled() const;
        // ExoPlayer.setShuffleOrder: its length must be the playlist's.
        void SetShuffleOrder(ShuffleOrder order);

        void SetPlaybackParameters(PlaybackParameters parameters);
        void SetPlaybackSpeed(float speed);
        const PlaybackParameters& GetPlaybackParameters() const;

        bool IsCommandAvailable(PlayerCommand command) const;

        // ExoPlayer.Builder.setDeviceVolumeControlEnabled (off by default): the device's volume
        // for the player's stream (from its audio attributes), changed with C.VOLUME_FLAG_*.
        void SetDeviceVolumeControlEnabled(bool enabled);
        void SetDeviceVolume(int volume, int flags = 0);
        void IncreaseDeviceVolume(int flags = 0);
        void DecreaseDeviceVolume(int flags = 0);
        void SetDeviceMuted(bool muted, int flags = 0);
        // setWakeMode (Local by default, as ExoPlayer's).
        void SetWakeMode(WakeMode mode);
        // ExoPlayer.Builder's stuck-player detection: playback that makes no progress for these
        // long fails with PlaybackException::Timeout (INT_MAX: never).
        void SetStuckDetectionTimeoutsMs(int buffering = 600'000, int playing = 10'000, int playingNotEnding = 60'000, int suppressed = 600'000);
        // BasePlayer.getBufferedPercentage (0 to 100) and getTotalBufferedDuration.
        int BufferedPercentage() const;
        std::int64_t TotalBufferedDurationMs() const;
        bool IsCurrentMediaItemSeekable() const;
        // A live HLS or DASH stream: isCurrentMediaItemLive / isCurrentMediaItemDynamic.
        bool IsCurrentMediaItemLive() const;
        bool IsCurrentMediaItemDynamic() const;
        // getCurrentLiveOffset: how far behind the live edge playback is (kTimeUnset: not live, or
        // the window's wall-clock start is not known).
        std::int64_t CurrentLiveOffsetMs() const;

        // Which tracks play, chosen as DefaultTrackSelector does: the media's audio track (by
        // language, role, label, format, then the system's languages and quality) and video, and a
        // text track among each item's subtitleConfigurations (WebVTT and SubRip, by mimeType or a
        // .vtt / .srt uri). Overrides name groups by Tracks::Group::id.
        void SetTrackSelectionParameters(TrackSelectionParameters parameters);
        const TrackSelectionParameters& GetTrackSelectionParameters() const;

        // 0 to 1.
        void SetVolume(float volume);
        float Volume() const;
        void Mute();     // volume 0, remembering it
        void Unmute();   // the volume before Mute

        int AddListener(PlayerListener listener);
        void RemoveListener(int id);
        void SetSurface(ui::PlatformSurface surface);
        // What the sound is; with handleAudioFocus the player asks for audio focus before it
        // plays and follows its changes (ExoPlayer.setAudioAttributes). Only media and game
        // usages can be handled.
        void SetAudioAttributes(AudioAttributes attributes, bool handleAudioFocus);
        // Pauses when audio would come out of the speaker (headphones unplugged).
        void SetHandleAudioBecomingNoisy(bool handle);

        // The engine's state, updated on the main thread (the position about four times a second
        // while it plays).
        const PlayerState& State() const;
        rt::MutableStateFlow<PlayerState>& StateFlow();
        // Play() / Pause() from elsewhere (a media session's buttons): the reason they report.
        void SetPlayWhenReady(bool playWhenReady, PlayWhenReadyChangeReason reason);

    private:
        friend detail::ProtectedVideoBinding detail::BindProtectedVideoView(Player&);
        friend detail::VideoOutput detail::VideoOutputOf(Player&);
        struct Shared;
        std::shared_ptr<Shared> m_Shared;
    };

    // VideoFrameReleaseControl.getFrameReleaseAction with MediaCodecVideoRenderer's thresholds:
    // what to do with a decoded frame that is earlyUs ahead of the clock (negative: late).
    enum class FrameRelease {
        Immediately,     // show it now (the first frame, or long without one)
        Scheduled,       // show it at now + earlyUs
        Drop,            // too late
        TryAgainLater,   // too early (or paused after the first frame)
    };
    inline constexpr std::int64_t kEarlySchedulingThresholdUs = 50'000;
    inline constexpr std::int64_t kLateThresholdUs = -30'000;
    struct FrameTiming {
        std::int64_t earlyUs = 0;
        bool started = false;              // the clock runs (playing)
        bool firstFrameRendered = false;   // since the media was set or seeked
        bool lastFrame = false;            // the stream's last (never dropped)
        std::int64_t sinceLastReleaseUs = 0;
    };
    FrameRelease DecideFrameRelease(const FrameTiming& t);

}
