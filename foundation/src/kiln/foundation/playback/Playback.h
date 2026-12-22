#pragma once

// The player as plain values and callbacks, for languages other than C++ (kiln_player.h): playing,
// playlists, tracks, subtitles, the media session and licences kept on the device. C++ apps use
// kiln/media/Player.h, MediaSession.h and kiln/foundation/Subtitles.h.

#include "kiln/Internal.h"
#include "kiln/LongLived.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Subtitles.h"
#include "kiln/foundation/VideoSurface.h"
#include "kiln/media/MediaSession.h"
#include "kiln/media/OfflineDrmLicenses.h"
#include "kiln/media/Player.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace kiln::foundation::playback {

    // --- What to play -----------------------------------------------------------------------------

    struct LicenseHeader { std::string name, value; };
    // How a protected item gets its keys.
    struct License {
        std::string scheme;                 // "widevine", "clearkey", "playready", or the scheme's UUID
        std::string url;
        std::vector<LicenseHeader> headers;        // of the request
        bool forceUrl = false;              // `url` even if the media names one of its own
        std::optional<std::vector<std::uint8_t>> keySetId;     // a licence kept on the device, instead of a request
        bool multiSession = false;          // keys that change while it plays, each in a session of its own
    };
    struct MediaItem {
        std::string uri;
        std::string id;
        std::string mimeType;               // a hint, for a URI without an extension
        media::MediaMetadata metadata;
        media::MediaItem::ClippingConfiguration clip;
        std::vector<media::MediaItem::SubtitleConfiguration> subtitles;
        media::MediaItem::LiveConfiguration live;
        std::optional<License> license;
        std::string requestUri, searchQuery;    // what a controller asked for (RequestMetadata)
    };
    KILN_INTERNAL media::MediaItem ToMediaItem(const MediaItem& item);

    // What is known of an item or a playlist. A text that is not known is empty.
    class MediaDetails {
    public:
        explicit MediaDetails(media::MediaMetadata m) : m_M(std::move(m)) {}
        std::string Title() const { return m_M.title; }
        std::string Artist() const { return m_M.artist; }
        std::string AlbumTitle() const { return m_M.albumTitle; }
        std::string AlbumArtist() const { return m_M.albumArtist; }
        std::string DisplayTitle() const { return m_M.displayTitle; }
        std::string Subtitle() const { return m_M.subtitle; }
        std::string Description() const { return m_M.description; }
        std::string Writer() const { return m_M.writer; }
        std::string Composer() const { return m_M.composer; }
        std::string Conductor() const { return m_M.conductor; }
        std::string Author() const { return m_M.author; }
        std::string DiscSubtitle() const { return m_M.discSubtitle; }
        std::string Genre() const { return m_M.genre; }
        std::string Compilation() const { return m_M.compilation; }
        std::string Station() const { return m_M.station; }
        std::string ArtworkUri() const { return m_M.artworkUri; }
        std::vector<std::uint8_t> Artwork() const { return m_M.artworkData; }     // an encoded image
        std::optional<int> ArtworkType() const { return m_M.artworkDataType; }     // PICTURE_TYPE_*: 3 is the front cover
        std::optional<std::int64_t> DurationMs() const { return m_M.durationMs; }
        std::optional<int> TrackNumber() const { return m_M.trackNumber; }
        std::optional<int> TotalTrackCount() const { return m_M.totalTrackCount; }
        std::optional<int> DiscNumber() const { return m_M.discNumber; }
        std::optional<int> TotalDiscCount() const { return m_M.totalDiscCount; }
        std::optional<int> RecordingYear() const { return m_M.recordingYear; }
        std::optional<int> RecordingMonth() const { return m_M.recordingMonth; }
        std::optional<int> RecordingDay() const { return m_M.recordingDay; }
        std::optional<int> ReleaseYear() const { return m_M.releaseYear; }
        std::optional<int> ReleaseMonth() const { return m_M.releaseMonth; }
        std::optional<int> ReleaseDay() const { return m_M.releaseDay; }
        std::optional<bool> IsBrowsable() const { return m_M.isBrowsable; }
        std::optional<bool> IsPlayable() const { return m_M.isPlayable; }
        std::optional<int> Type() const { return m_M.mediaType ? std::optional(int(*m_M.mediaType)) : std::nullopt; }   // MediaMetadata.MEDIA_TYPE_*
        // Not rated: isRated false.
        media::Rating UserRating() const { return m_M.userRating.value_or(media::Rating{}); }
        media::Rating OverallRating() const { return m_M.overallRating.value_or(media::Rating{}); }
    private:
        media::MediaMetadata m_M;
    };
    class MediaItemDetails {
    public:
        explicit MediaItemDetails(media::MediaItem i) : m_I(std::move(i)) {}
        std::string Uri() const { return m_I.uri; }
        std::string Id() const { return m_I.mediaId; }
        std::string MimeType() const { return m_I.mimeType; }
        std::string RequestUri() const { return m_I.requestMetadata.mediaUri; }
        std::string SearchQuery() const { return m_I.requestMetadata.searchQuery; }
        bool IsProtected() const { return m_I.drmConfiguration.has_value(); }
        media::MediaItem::ClippingConfiguration Clip() const { return m_I.clippingConfiguration; }
        media::MediaItem::LiveConfiguration Live() const { return m_I.liveConfiguration; }
        MediaDetails About() const { return MediaDetails(m_I.mediaMetadata); }
        KILN_INTERNAL const media::MediaItem& Get() const { return m_I; }
    private:
        media::MediaItem m_I;
    };

    struct SeekSteps {
        std::int64_t backMs = 5000, forwardMs = 15000;
        std::int64_t previousWithinMs = 3000;      // "previous" goes to the item before this far into one, and to its start later
    };
    // How long it may make no progress before that is an error.
    struct StuckTimeouts { int bufferingMs = 600'000, playingMs = 10'000, notEndingMs = 60'000, suppressedMs = 600'000; };
    // How it is now.
    struct PlayerState {
        media::PlaybackState state = media::PlaybackState::Idle;
        bool playWhenReady = false;            // Play was called, and not Pause since
        bool isPlaying = false;
        bool isLoading = false, isSeekable = false;
        bool isSuppressed = false;             // another app has the sound for a moment
        media::PlayWhenReadyChangeReason playWhenReadyReason = media::PlayWhenReadyChangeReason::UserRequest;
        std::int64_t positionMs = 0;
        std::int64_t durationMs = -1;          // -1: not known
        std::int64_t bufferedPositionMs = 0, totalBufferedMs = 0;
        int bufferedPercentage = 0;
        // The playlist: which plays, and how many there are.
        int itemIndex = 0, itemCount = 0;
        std::string itemId, title;             // of what plays; the title may be the media's own
        bool hasNextItem = false, hasPreviousItem = false;
        media::RepeatMode repeatMode = media::RepeatMode::Off;
        bool shuffleEnabled = false;
        float speed = 1, pitch = 1;
        bool hasVideo = false, hasAudio = false;
        int videoWidth = 0, videoHeight = 0, videoRotationDegrees = 0;
        float videoPixelRatio = 1;             // width of a pixel to its height
        std::string subtitles;                 // those of the moment, one to a line
        int errorCode = 0;                     // PlaybackException.ERROR_CODE_*, 0: none
        std::string error;                     // empty unless it failed
        std::int64_t errorTimeMs = 0;          // SystemClock.elapsedRealtime
        int deviceVolume = 0, minDeviceVolume = 0, maxDeviceVolume = 0;
        bool isDeviceMuted = false, isDeviceRemote = false;
        // Of a live stream: whether it is one, whether its window moves, how far behind the live edge it
        // plays, where the window starts (Unix time), and the server's clock less this one's.
        bool isLive = false, isDynamic = false;
        std::optional<std::int64_t> liveOffsetMs, windowStartTimeMs;
        std::int64_t windowClockOffsetMs = 0, positionInFirstPeriodMs = 0;
    };

    // --- Tracks -----------------------------------------------------------------------------------

    struct TrackNumbers {      // -1: not known
        int bitrate = -1, averageBitrate = -1, peakBitrate = -1;
        int channelCount = -1, sampleRate = -1, pcmEncoding = -1;
        int width = -1, height = -1;
        float frameRate = -1, pixelWidthHeightRatio = 1;
        int colorSpace = -1, colorRange = -1, colorTransfer = -1;
        int tileCountHorizontal = -1, tileCountVertical = -1;
        int selectionFlags = 0, roleFlags = 0;      // C.SELECTION_FLAG_*, C.ROLE_FLAG_*
        int accessibilityChannel = -1;
        bool isProtected = false;
    };
    class TrackFormat {
    public:
        explicit TrackFormat(media::Format f) : m_F(std::move(f)) {}
        std::string Id() const { return m_F.id; }
        std::string Label() const { return m_F.label; }
        std::string Language() const { return m_F.language; }
        std::string MimeType() const { return m_F.sampleMimeType; }
        std::string ContainerMimeType() const { return m_F.containerMimeType; }
        std::string Codecs() const { return m_F.codecs; }
        // Its name in other languages.
        int LabelCount() const { return int(m_F.labels.size()); }
        std::string LabelLanguage(int index) const { return m_F.labels.at(std::size_t(index)).language; }
        std::string LabelText(int index) const { return m_F.labels.at(std::size_t(index)).value; }
        TrackNumbers Numbers() const;
    private:
        media::Format m_F;
    };
    // The tracks of what plays: groups of tracks that are the same but for their quality.
    class TrackGroups {
    public:
        explicit TrackGroups(media::Tracks t) : m_T(std::move(t)) {}
        int Count() const { return int(m_T.groups.size()); }
        std::string Id(int group) const { return At(group).id; }       // for TrackSelectionOverride
        media::TrackType Type(int group) const { return At(group).type; }
        int TrackCount(int group) const { return int(At(group).formats.size()); }
        TrackFormat Format(int group, int track) const { return TrackFormat(At(group).formats.at(std::size_t(track))); }
        bool IsSelected(int group) const { return At(group).IsSelected(); }
        bool IsTrackSelected(int group, int track) const { return At(group).trackSelected.at(std::size_t(track)); }
        bool IsTrackSupported(int group, int track) const { return At(group).trackSupported.at(std::size_t(track)); }
        bool HasType(media::TrackType type) const { return m_T.ContainsType(type); }
        bool IsTypeSelected(media::TrackType type) const { return m_T.IsTypeSelected(type); }
        bool IsTypeSupported(media::TrackType type, bool allowExceedsCapabilities = false) const { return m_T.IsTypeSupported(type, allowExceedsCapabilities); }
    private:
        const media::Tracks::Group& At(int group) const { return m_T.groups.at(std::size_t(group)); }
        media::Tracks m_T;
    };
    // --- What happens ----------------------------------------------------------------------------

    struct CuePlace {       // media3's Cue: unset numbers are -FLT_MAX, unset kinds INT32_MIN
        float line = media::Cue::kDimenUnset, position = media::Cue::kDimenUnset, size = media::Cue::kDimenUnset;
        int lineType = media::Cue::kTypeUnset, lineAnchor = media::Cue::kTypeUnset, positionAnchor = media::Cue::kTypeUnset;
        int textSizeType = media::Cue::kTypeUnset, verticalType = media::Cue::kTypeUnset;
        float textSize = media::Cue::kDimenUnset, bitmapHeight = media::Cue::kDimenUnset, shearDegrees = 0;
        int zIndex = 0;
        std::optional<ui::Color> windowColor;
    };
    // The subtitles of a moment.
    class CueList {
    public:
        explicit CueList(media::CueGroup g) : m_G(std::move(g)) {}
        int Count() const { return int(m_G.cues.size()); }
        std::int64_t TimeUs() const { return m_G.presentationTimeUs; }
        std::string Text(int index) const { return At(index).text.Text(); }
        std::optional<gfx::ImageBitmap> Image(int index) const { return At(index).bitmap.Pixels() ? std::optional(At(index).bitmap) : std::nullopt; }
        CuePlace Place(int index) const;
    private:
        const media::Cue& At(int index) const { return m_G.cues.at(std::size_t(index)); }
        media::CueGroup m_G;
    };
    // The position jumped: items by index, places in ms.
    struct PlayerJump {
        int fromIndex = 0;
        std::int64_t fromMs = 0;
        int toIndex = 0;
        std::int64_t toMs = 0;
        media::DiscontinuityReason reason = media::DiscontinuityReason::AutoTransition;
    };
    struct PlayerEvents {
        // Another item plays, or the same again; -1: none is left.
        kiln::Function<void(int index, media::MediaItemTransitionReason reason)> onItem;
        kiln::Function<void(const PlayerJump& jump)> onJump;
        kiln::Function<void(int errorCode, const std::string& message)> onError;
        kiln::Function<void(const MediaDetails& details)> onPlaylistDetails;
        kiln::Function<void()> onFirstFrame;           // the video's first picture is on the screen
        kiln::Function<void(const CueList& cues)> onCues;
        kiln::Function<void(media::PlaybackState state)> onState;      // it waits for media, can play, or reached the end
        kiln::Function<void(bool playing)> onPlaying;  // sound or pictures go on, or stand still
    };
    // --- The player ------------------------------------------------------------------------------

    class Player : public LongLived {
    public:
        void Play() { m_P.Play(); }
        void Pause() { m_P.Pause(); }
        // What one button for both does: it pauses what plays, and else plays, from the start when it had
        // reached the end, and reading what was not prepared.
        void PlayOrPause() { m_P.PlayOrPause(); }
        // Whether that button says "play" now. Content that asks runs again when it changes.
        bool ShowsPlayButton() {
            const PlayerState s = Status();
            return !s.playWhenReady || s.state == media::PlaybackState::Idle || s.state == media::PlaybackState::Ended;
        }
        // Reads what plays without starting it.
        void Prepare() { m_P.Prepare(); }
        // Stops and lets go of what it read; the playlist stays.
        void Stop() { m_P.Stop(); }
        // Content that asks runs again when it changes.
        PlayerState Status();

        // --- What plays
        // This address alone.
        void SetUri(const std::string& uri) { m_P.SetMediaUri(uri); }
        // The playlist instead of the one there is. startIndex -1: from its first item, or as a
        // shuffled list begins; startMs -1: from the item's own start.
        void SetItems(const std::vector<MediaItem>& items, int startIndex = -1, std::int64_t startMs = -1);
        // The same, going on at the index and position that play now.
        void SwapItems(const std::vector<MediaItem>& items);
        // index -1: at the end.
        void AddItems(const std::vector<MediaItem>& items, int index = -1);
        // Those from `from` up to `to`, to where the first of them is at `newIndex`.
        void MoveItems(int from, int to, int newIndex) { m_P.MoveMediaItems(from, to, newIndex); }
        void RemoveItems(int from, int to) { m_P.RemoveMediaItems(from, to); }
        // Instead of the items from `from` up to `to`.
        void ReplaceItems(int from, int to, const std::vector<MediaItem>& items);
        void ClearItems() { m_P.ClearMediaItems(); }
        int ItemCount();
        std::optional<MediaItemDetails> ItemAt(int index);
        std::optional<MediaItemDetails> CurrentItem();
        // What plays after and before this one, by the repeat mode and the shuffled order; -1: nothing.
        int NextIndex();
        int PreviousIndex();
        void SetPlaylistDetails(const media::MediaMetadata& details) { m_P.SetPlaylistMetadata(details); }
        MediaDetails PlaylistDetails();
        // Of what plays: what its item says, and then what the media says.
        MediaDetails Details();

        // --- Where
        void SeekTo(std::int64_t positionMs) { m_P.SeekTo(positionMs); }
        void SeekToItem(int index, std::int64_t positionMs = 0) { m_P.SeekTo(index, positionMs); }
        // The start, or a live stream's edge. index -1: of what plays.
        void SeekToStart(int index = -1) { index < 0 ? m_P.SeekToDefaultPosition() : m_P.SeekToDefaultPosition(index); }
        // As a "next" and a "previous" button do: see SeekSteps.
        void SeekToNext() { m_P.SeekToNext(); }
        void SeekToPrevious() { m_P.SeekToPrevious(); }
        void SeekToNextItem() { m_P.SeekToNextMediaItem(); }
        void SeekToPreviousItem() { m_P.SeekToPreviousMediaItem(); }
        void SeekBack() { m_P.SeekBack(); }
        void SeekForward() { m_P.SeekForward(); }
        void SetSeekSteps(const SeekSteps& steps);
        SeekSteps GetSeekSteps() const { return { m_P.SeekBackIncrementMs(), m_P.SeekForwardIncrementMs(), m_P.MaxSeekToPreviousPositionMs() }; }

        // --- How
        void SetRepeatMode(media::RepeatMode mode) { m_P.SetRepeatMode(mode); }
        void SetShuffleEnabled(bool enabled) { m_P.SetShuffleModeEnabled(enabled); }
        // The order a shuffled playlist plays in: every index once. The seed decides where items that
        // are added later go.
        void SetShuffleOrder(const std::vector<int>& order, std::uint64_t seed = 0);
        void SetSpeed(float speed, float pitch = 1) { m_P.SetPlaybackParameters({ speed, pitch }); }
        // 0..1, of this player alone.
        void SetVolume(float volume) { m_P.SetVolume(volume); }
        float Volume() const { return m_P.Volume(); }
        void SetMuted(bool muted) { muted ? m_P.Mute() : m_P.Unmute(); }      // false: as loud as before
        void SetAudioAttributes(const media::AudioAttributes& attributes, bool handleAudioFocus = true) { m_P.SetAudioAttributes(attributes, handleAudioFocus); }
        // Pauses when headphones are pulled out.
        void SetPausesWhenNoisy(bool enabled) { m_P.SetHandleAudioBecomingNoisy(enabled); }
        // The device's own volume, which the player only reads and changes when it is allowed to. The
        // flags are AudioManager.FLAG_*: 1 shows the volume panel.
        void SetDeviceVolumeControl(bool enabled) { m_P.SetDeviceVolumeControlEnabled(enabled); }
        void SetDeviceVolume(int volume, int flags = 0) { m_P.SetDeviceVolume(volume, flags); }
        void StepDeviceVolume(bool up, int flags = 0) { up ? m_P.IncreaseDeviceVolume(flags) : m_P.DecreaseDeviceVolume(flags); }
        void SetDeviceMuted(bool muted, int flags = 0) { m_P.SetDeviceMuted(muted, flags); }
        // Keeps the device awake while it plays with the screen off: Network for media that is streamed.
        void SetWakeMode(media::WakeMode mode) { m_P.SetWakeMode(mode); }
        void SetStuckTimeouts(const StuckTimeouts& t) { m_P.SetStuckDetectionTimeoutsMs(t.bufferingMs, t.playingMs, t.notEndingMs, t.suppressedMs); }
        // A window of the app's own to show the video in (an ANativeWindow*, see external_surface); none
        // without one.
        void SetVideoWindow(void* window) { m_P.SetSurface({ window }); }
        // Whether it can now.
        bool Can(media::PlayerCommand command);
        // How a live stream keeps up: what the item asks for, with what the stream itself does.
        media::MediaItem::LiveConfiguration LiveSettings();

        // --- Tracks
        TrackGroups Tracks();
        // Which tracks play, all of it at once: change what TrackSelection gives.
        void SetTrackSelection(const media::TrackSelectionParameters& parameters) { m_P.SetTrackSelectionParameters(parameters); }
        media::TrackSelectionParameters TrackSelection() const { return m_P.GetTrackSelectionParameters(); }
        // Or a part of it. This track of a group, instead of the one it would choose.
        void SelectTrack(media::TrackType type, const std::string& groupId, int track);
        // It chooses again.
        void ClearSelectedTrack(media::TrackType type);
        void SetTrackTypeEnabled(media::TrackType type, bool enabled);
        // "en", "pt-BR": the best first.
        void SetPreferredAudioLanguages(const std::vector<std::string>& languages);
        void SetPreferredTextLanguages(const std::vector<std::string>& languages);
        CueList Cues();

        // --- What happens
        // Until RemoveListener, with what this gives. OnPlayerEvents does it for as long as content shows.
        int AddListener(PlayerEvents events);
        void RemoveListener(int listener) { m_P.RemoveListener(listener); }

        // One that OpenPlayer gave, when it is no longer used. Close its media session first.
        void Close() { delete this; }

        KILN_INTERNAL media::Player& Get() { return m_P; }
    private:
        const media::PlayerState& Read();
        media::Player m_P;
    };
    // It plays while the content shows, and is let go then.
    Player& RememberPlayer(rt::Key key = {});
    // The app's own, until Close: it plays on when its screen goes, and in the background with
    // OpenMediaSession. Content may use it like a remembered one.
    Player& OpenPlayer();
    void OnPlayerEvents(Player& player, PlayerEvents events, rt::Key key = {});
    // "ERROR_CODE_IO_NETWORK_CONNECTION_FAILED"
    std::string PlayerErrorName(int errorCode);

    // The player's video, with its subtitles. protectedPlayback: for media whose keys ask for a secure decoder.
    void VideoSurface(const ui::Modifier& modifier, Player& player, const VideoSurfaceOptions& options = {}, rt::Key key = {});

    // --- Subtitles -------------------------------------------------------------------------------

    // The player's subtitles where this is: over a video that is shown some other way than in a video
    // surface, or beside it.
    void Subtitles(const ui::Modifier& modifier, Player& player, const SubtitleViewOptions& look = {}, rt::Key key = {});
    // Subtitles of the app's own.
    struct CueOptions { std::vector<media::Cue> cues; };
    void CueSubtitles(const ui::Modifier& modifier, const CueOptions& shown, const SubtitleViewOptions& look = {}, rt::Key key = {});
    // What the user set for captions in the system's settings.
    media::CaptionStyle UserCaptionStyle();
    float UserCaptionScale();
    std::optional<std::string> UserCaptionLanguage();

    // --- The media session -----------------------------------------------------------------------

    // The items a controller asked for, to answer before the callback ends with those to play.
    class MediaItemsWanted {
    public:
        explicit MediaItemsWanted(std::vector<media::MediaItem> wanted) : m_Wanted(std::move(wanted)) {}
        int Count() const { return int(m_Wanted.size()); }
        MediaItemDetails At(int index) const { return MediaItemDetails(m_Wanted.at(std::size_t(index))); }
        void Answer(const MediaItem& item) { m_Answer.push_back(ToMediaItem(item)); }
        KILN_INTERNAL std::vector<media::MediaItem> Take() { return std::move(m_Answer); }
    private:
        std::vector<media::MediaItem> m_Wanted, m_Answer;
    };
    struct MediaSessionOptions {
        // What the "previous" and "next" buttons do instead of the player's own; they show when these are given.
        kiln::Function<void()> onSkipToPrevious, onSkipToNext;
        std::string activityUri;               // the address the notification opens; empty: the app's first screen
        bool notification = true;              // false: no notification, and it stops with the app
        kiln::Function<void(const std::string& action)> onCustomCommand;       // a button's custom action
        kiln::Function<void(const media::Rating& rating)> onRating;            // the user rated what plays
        // Another device or the system asks for items. Without it, or an answer, they are refused.
        kiln::Function<void(MediaItemsWanted& wanted)> onItemsWanted;
    };
    struct MediaSessionExtra { std::string name, value; };
    // What the notification, the lock screen, headphones and other devices show and control.
    class MediaSession : public LongLived {
    public:
        MediaSession(Player& player, const MediaSessionOptions& options);
        // Instead of the item's own.
        void SetDetails(const media::MediaMetadata& details) { m_S.SetMetadata(details); }
        // Besides play and pause, the most important first.
        void SetButtons(const std::vector<media::CommandButton>& buttons) { m_S.SetMediaButtonPreferences(buttons); }
        void SetExtras(const std::vector<MediaSessionExtra>& extras);
        void SetActivity(const std::string& uri) { m_S.SetSessionActivity(uri); }
        // One that OpenMediaSession gave: its notification and the media controls go.
        void Close() { delete this; }
        KILN_INTERNAL media::MediaSession& Get() { return m_S; }
    private:
        media::MediaSession m_S;
    };
    MediaSession& RememberMediaSession(Player& player, const MediaSessionOptions& options = {}, rt::Key key = {});
    // The app's own, until Close, for a player of OpenPlayer.
    MediaSession& OpenMediaSession(Player& player, const MediaSessionOptions& options = {});

    // --- Licences kept on the device ---------------------------------------------------------------

    class OfflineLicenseAnswer {
    public:
        bool IsOk() const { return m_Code == 0; }
        int ErrorCode() const { return m_Code; }           // PlaybackException.ERROR_CODE_*, 0: none
        std::string Error() const { return m_Error; }
        // Of Acquire and Renew: keep it, for License::keySetId.
        std::vector<std::uint8_t> KeySetId() const { return m_Id; }
        // Of Query. Seconds that are left, when it says.
        bool IsExpired() const { return m_Status.expired; }
        std::optional<std::int64_t> LicenseSeconds() const { return m_Status.licenseSeconds; }
        std::optional<std::int64_t> PlaybackSeconds() const { return m_Status.playbackSeconds; }
        KILN_INTERNAL int m_Code = 0;
        KILN_INTERNAL std::string m_Error;
        KILN_INTERNAL std::vector<std::uint8_t> m_Id;
        KILN_INTERNAL media::OfflineDrmStatus m_Status;
    };
    // Its functions wait for the server: call them on a thread of the app's, one after another.
    class OfflineLicenses : public LongLived {
    public:
        // Whether the device has the scheme, and why not.
        bool IsOk() const { return m_L != nullptr; }
        std::string Error() const { return m_Error; }
        // drmData: the media's, for this scheme. licenseUrl: the manifest's, for when the media names none.
        OfflineLicenseAnswer Acquire(const std::vector<std::uint8_t>& drmData, const std::string& mimeType, const std::string& licenseUrl = {});
        OfflineLicenseAnswer Renew(const std::vector<std::uint8_t>& keySetId);
        OfflineLicenseAnswer Release(const std::vector<std::uint8_t>& keySetId);
        OfflineLicenseAnswer Query(const std::vector<std::uint8_t>& keySetId);
        // From another thread: the one that waits fails.
        void Cancel();
        // When it is no longer used; not while one waits.
        void Close() { delete this; }
        KILN_INTERNAL explicit OfflineLicenses(const License& license);
    private:
        template<typename F> OfflineLicenseAnswer Run(F&& f);
        std::unique_ptr<media::OfflineDrmLicenses> m_L;
        std::string m_Error;
        std::mutex m_Mutex;
        std::shared_ptr<net::HttpCall> m_Call;
    };
    // The license's keySetId and multiSession do not count.
    OfflineLicenses& OpenOfflineLicenses(const License& license);

}
