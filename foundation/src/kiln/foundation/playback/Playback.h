#pragma once

// All of the player as plain values and callbacks, for languages other than C++ (kiln_playback.h,
// kpp::playback and kiln::playback): what kiln.h's kiln_player_* functions leave out. C++ apps use
// kiln/media/Player.h, MediaSession.h and kiln/foundation/Subtitles.h.

#include "kiln/Internal.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Subtitles.h"
#include "kiln/media/MediaSession.h"
#include "kiln/media/Player.h"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace kiln::foundation::playback {

    // --- What to play -----------------------------------------------------------------------------

    struct Header { std::string name, value; };
    // How a protected item gets its keys.
    struct License {
        std::string scheme;                 // "widevine", "clearkey", "playready", or the scheme's UUID
        std::string url;
        std::vector<Header> headers;        // of the request
        bool forceUrl = false;              // `url` even if the media names one of its own
        std::optional<std::vector<std::uint8_t>> keySetId;     // a licence kept on the device, instead of a request
        bool multiSession = false;          // keys that change while it plays, each in a session of its own
    };
    struct Item {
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
    KILN_INTERNAL media::MediaItem ToMediaItem(const Item& item);

    // What is known of an item or a playlist. A text that is not known is empty.
    class Details {
    public:
        explicit Details(media::MediaMetadata m) : m_M(std::move(m)) {}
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
    class ItemInfo {
    public:
        explicit ItemInfo(media::MediaItem i) : m_I(std::move(i)) {}
        std::string Uri() const { return m_I.uri; }
        std::string Id() const { return m_I.mediaId; }
        std::string MimeType() const { return m_I.mimeType; }
        std::string RequestUri() const { return m_I.requestMetadata.mediaUri; }
        std::string SearchQuery() const { return m_I.requestMetadata.searchQuery; }
        bool IsProtected() const { return m_I.drmConfiguration.has_value(); }
        media::MediaItem::ClippingConfiguration Clip() const { return m_I.clippingConfiguration; }
        media::MediaItem::LiveConfiguration Live() const { return m_I.liveConfiguration; }
        Details About() const { return Details(m_I.mediaMetadata); }
        KILN_INTERNAL const media::MediaItem& Get() const { return m_I; }
    private:
        media::MediaItem m_I;
    };

    // The playlist instead of the one there is. startIndex -1: from its first item, or as a
    // shuffled list begins; startMs -1: from the item's own start.
    void SetItems(media::Player& player, const std::vector<Item>& items, int startIndex = -1, std::int64_t startMs = -1);
    // The same, going on at the index and position that play now.
    void SwapItems(media::Player& player, const std::vector<Item>& items);
    // index -1: at the end.
    void AddItems(media::Player& player, const std::vector<Item>& items, int index = -1);
    // Instead of the items from `from` up to `to`.
    void ReplaceItems(media::Player& player, int from, int to, const std::vector<Item>& items);
    void ClearItems(media::Player& player);
    int ItemCount(media::Player& player);
    std::optional<ItemInfo> ItemAt(media::Player& player, int index);
    std::optional<ItemInfo> CurrentItem(media::Player& player);
    // What plays after and before this one, by the repeat mode and the shuffled order; -1: nothing.
    int NextIndex(media::Player& player);
    int PreviousIndex(media::Player& player);
    void SetPlaylistDetails(media::Player& player, const media::MediaMetadata& details);
    Details PlaylistDetails(media::Player& player);
    // Of what plays: what its item says, and then what the media says.
    Details CurrentDetails(media::Player& player);

    // --- How it plays -----------------------------------------------------------------------------

    void SeekToNextItem(media::Player& player);
    void SeekToPreviousItem(media::Player& player);
    void SeekToItemDefaultPosition(media::Player& player, int index);
    struct SeekSteps {
        std::int64_t backMs = 5000, forwardMs = 15000;
        std::int64_t previousWithinMs = 3000;      // "previous" goes to the item before this far into one, and to its start later
    };
    void SetSeekSteps(media::Player& player, const SeekSteps& steps);
    SeekSteps SeekStepsOf(media::Player& player);
    // The order a shuffled playlist plays in: every index once. The seed decides where items that
    // are added later go.
    void SetShuffleOrder(media::Player& player, const std::vector<int>& order, std::uint64_t seed = 0);
    bool Can(media::Player& player, media::PlayerCommand command);
    float Volume(media::Player& player);
    void Mute(media::Player& player);
    void Unmute(media::Player& player);     // as loud as before Mute
    void SetAttributes(media::Player& player, const media::AudioAttributes& attributes, bool handleAudioFocus);
    // The device's own volume, which the player only reads and changes when it is allowed to. The
    // flags are AudioManager.FLAG_*: 1 shows the volume panel.
    void SetDeviceVolumeControl(media::Player& player, bool enabled);
    void SetDeviceVolume(media::Player& player, int volume, int flags = 0);
    void StepDeviceVolume(media::Player& player, bool up, int flags = 0);
    void SetDeviceMuted(media::Player& player, bool muted, int flags = 0);
    // Keeps the device awake while it plays with the screen off: Network for media that is streamed.
    void SetWakeMode(media::Player& player, media::WakeMode mode);
    // How long it may make no progress before that is an error.
    struct StuckTimeouts { int bufferingMs = 600'000, playingMs = 10'000, notEndingMs = 60'000, suppressedMs = 600'000; };
    void SetStuckTimeouts(media::Player& player, const StuckTimeouts& timeouts);
    // A window of the app's own to show the video in (an ANativeWindow*, see external_surface); none
    // without one.
    void SetVideoWindow(media::Player& player, void* window);

    // What kiln_player_state does not say. Content that asks runs again when it changes.
    struct Status {
        bool isLoading = false, isSeekable = false;
        media::PlayWhenReadyChangeReason playWhenReadyReason = media::PlayWhenReadyChangeReason::UserRequest;
        bool isSuppressed = false;             // another app has the sound for a moment
        int errorCode = 0;                     // PlaybackException.ERROR_CODE_*, 0: none
        std::int64_t errorTimeMs = 0;          // SystemClock.elapsedRealtime
        int bufferedPercentage = 0;
        std::int64_t totalBufferedMs = 0;
        float speed = 1, pitch = 1;
        int deviceVolume = 0, minDeviceVolume = 0, maxDeviceVolume = 0;
        bool isDeviceMuted = false, isDeviceRemote = false;
        // Of a live stream: where its window starts (Unix time, ms), and the server's clock less this one's.
        std::optional<std::int64_t> windowStartTimeMs;
        std::int64_t windowClockOffsetMs = 0, positionInFirstPeriodMs = 0;
        bool isLive = false;
    };
    Status StatusOf(media::Player& player);
    // How a live stream keeps up: what the item asks for, with what the stream itself does.
    media::MediaItem::LiveConfiguration LiveSettingsOf(media::Player& player);
    // "ERROR_CODE_IO_NETWORK_CONNECTION_FAILED"
    std::string ErrorName(int errorCode);

    // --- Tracks -----------------------------------------------------------------------------------

    struct FormatNumbers {      // -1: not known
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
    class FormatInfo {
    public:
        explicit FormatInfo(media::Format f) : m_F(std::move(f)) {}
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
        FormatNumbers Numbers() const;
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
        FormatInfo Format(int group, int track) const { return FormatInfo(At(group).formats.at(std::size_t(track))); }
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
    TrackGroups TracksOf(media::Player& player);
    // Which tracks play, all of it at once: change what TrackSelectionOf gives.
    void SetTrackSelection(media::Player& player, const media::TrackSelectionParameters& parameters);
    media::TrackSelectionParameters TrackSelectionOf(media::Player& player);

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
        std::optional<gfx::ImageBitmap> Picture(int index) const { return At(index).bitmap.Pixels() ? std::optional(At(index).bitmap) : std::nullopt; }
        CuePlace Place(int index) const;
    private:
        const media::Cue& At(int index) const { return m_G.cues.at(std::size_t(index)); }
        media::CueGroup m_G;
    };
    CueList CuesOf(media::Player& player);

    struct Events {
        // Another item plays, or the same again; -1: none is left.
        kiln::Function<void(int index, media::MediaItemTransitionReason reason)> onItem;
        // The position jumped: items by index, places in ms.
        kiln::Function<void(int fromIndex, std::int64_t fromMs, int toIndex, std::int64_t toMs, media::DiscontinuityReason reason)> onJump;
        kiln::Function<void(int errorCode, const std::string& message)> onError;
        kiln::Function<void(const Details& details)> onPlaylistDetails;
        kiln::Function<void()> onFirstFrame;           // the video's first picture is on the screen
        kiln::Function<void(const CueList& cues)> onCues;
    };
    // Until StopListening, with what this gives.
    int Listen(media::Player& player, Events events);
    void StopListening(media::Player& player, int listener);
    // The same while the content shows.
    void WhilePlaying(media::Player& player, Events events, rt::Key key = {});

    // --- Subtitles -------------------------------------------------------------------------------

    // The player's subtitles where this is: over a video that is shown some other way than in a video
    // surface, or beside it.
    void Subtitles(const ui::Modifier& modifier, media::Player& player, const SubtitleViewOptions& look = {}, rt::Key key = {});
    // Subtitles of the app's own.
    struct CueOptions { std::vector<media::Cue> cues; };
    void CueSubtitles(const ui::Modifier& modifier, const CueOptions& shown, const SubtitleViewOptions& look = {}, rt::Key key = {});
    // What the user set for captions in the system's settings.
    media::CaptionStyle UserCaptionStyle();
    float UserCaptionScale();
    std::optional<std::string> UserCaptionLanguage();

    // --- The media session -----------------------------------------------------------------------

    void SetSessionDetails(media::MediaSession& session, const media::MediaMetadata& details);
    // The address the notification opens.
    void SetSessionActivity(media::MediaSession& session, const std::string& uri);
    // The items a controller asked for, to answer before the callback ends with those to play.
    class ItemsWanted {
    public:
        explicit ItemsWanted(std::vector<media::MediaItem> wanted) : m_Wanted(std::move(wanted)) {}
        int Count() const { return int(m_Wanted.size()); }
        ItemInfo At(int index) const { return ItemInfo(m_Wanted.at(std::size_t(index))); }
        void Add(const Item& item) { m_Answer.push_back(ToMediaItem(item)); }
        KILN_INTERNAL std::vector<media::MediaItem> Take() { return std::move(m_Answer); }
    private:
        std::vector<media::MediaItem> m_Wanted, m_Answer;
    };
    // A whole playlist for one request, which a session's own on_media_request cannot give: an
    // answer without items refuses it.
    void AnswerRequests(media::MediaSession& session, kiln::Function<void(ItemsWanted& wanted)> answer);

}
