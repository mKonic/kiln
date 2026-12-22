#include "kiln/foundation/playback/Playback.h"

#include "kiln/media/stream/DrmInitData.h"
#include "kiln/runtime/Composition.h"
#include "kiln/runtime/State.h"

#include <algorithm>
#include <map>
#include <memory>
#include <stdexcept>

namespace kiln::foundation::playback {

    namespace {
        media::stream::Uuid SchemeOf(const std::string& scheme) {
            return scheme == "widevine" ? media::stream::kWidevineUuid : scheme == "clearkey" ? media::stream::kClearkeyUuid
                : scheme == "playready" ? media::stream::kPlayreadyUuid : media::stream::ParseUuid(scheme);
        }
        media::MediaItem::DrmConfiguration ToDrm(const License& in) {
            media::MediaItem::DrmConfiguration drm;
            drm.scheme = SchemeOf(in.scheme);
            drm.licenseUri = in.url;
            for (const auto& h : in.headers) drm.licenseRequestHeaders.emplace_back(h.name, h.value);
            drm.forceDefaultLicenseUri = in.forceUrl;
            return drm;
        }
        std::vector<media::MediaItem> ToMediaItems(const std::vector<MediaItem>& items) {
            std::vector<media::MediaItem> out;
            out.reserve(items.size());
            for (const auto& i : items) out.push_back(ToMediaItem(i));
            return out;
        }
        media::PlayerListener ListenerOf(media::Player& player, PlayerEvents e) {
            media::PlayerListener l;
            if (e.onItem)
                l.onMediaItemTransition = [f = std::move(e.onItem), &player](const std::optional<media::MediaItem>& item, media::MediaItemTransitionReason reason) {
                    f(item ? player.CurrentMediaItemIndex() : -1, reason);
                };
            if (e.onJump)
                l.onPositionDiscontinuity = [f = std::move(e.onJump)](const media::PositionInfo& a, const media::PositionInfo& b, media::DiscontinuityReason reason) {
                    f({ a.mediaItemIndex, a.positionMs, b.mediaItemIndex, b.positionMs, reason });
                };
            if (e.onError) l.onPlayerError = [f = std::move(e.onError)](const media::PlaybackException& x) { f(x.errorCode, x.message); };
            if (e.onPlaylistDetails) l.onPlaylistMetadataChanged = [f = std::move(e.onPlaylistDetails)](const media::MediaMetadata& m) { f(MediaDetails(m)); };
            l.onPlaybackStateChanged = std::move(e.onState);
            l.onIsPlayingChanged = std::move(e.onPlaying);
            l.onRenderedFirstFrame = std::move(e.onFirstFrame);
            if (e.onCues) l.onCues = [f = std::move(e.onCues)](const media::CueGroup& g) { f(CueList(g)); };
            return l;
        }
    }

    media::MediaItem ToMediaItem(const MediaItem& in) {
        media::MediaItem out = media::MediaItem::FromUri(in.uri);
        out.mediaId = in.id;
        out.mimeType = in.mimeType;
        out.mediaMetadata = in.metadata;
        out.clippingConfiguration = in.clip;
        out.subtitleConfigurations = in.subtitles;
        out.liveConfiguration = in.live;
        out.requestMetadata = { in.requestUri, in.searchQuery };
        if (in.license) {
            auto drm = ToDrm(*in.license);
            drm.offlineLicenseKeySetId = in.license->keySetId;
            drm.multiSession = in.license->multiSession;
            if (drm.multiSession && drm.offlineLicenseKeySetId) throw std::invalid_argument("a License kept on the device has one session");
            out.drmConfiguration = std::move(drm);
        }
        return out;
    }

    namespace {
        // A part of the player's state; content that asks runs again when that part changes.
        template<typename F>
        auto Part(media::Player& p, F part) {
            return rt::Composition::Current() ? rt::CollectPartAsState(p.StateFlow(), part).Get() : part(p.State());
        }
        // The playlist, and where it is in it.
        void FollowPlaylist(media::Player& p) {
            (void)Part(p, [](const media::PlayerState& s) {
                return std::tuple(s.playlistVersion, s.mediaItemCount, s.currentMediaItemIndex, s.currentMediaId, s.repeatMode, s.shuffleModeEnabled);
            });
        }
    }
    bool Player::ShowsPlayButton() {
        return Part(m_P, [](const media::PlayerState& s) {
            return !s.playWhenReady || s.state == media::PlaybackState::Idle || s.state == media::PlaybackState::Ended;
        });
    }
    PlayerState Player::Status() {
        const media::PlayerState& s = rt::Composition::Current() ? rt::CollectAsState(m_P.StateFlow()).Get() : m_P.State();
        PlayerState o;
        o.state = s.state;
        o.playWhenReady = s.playWhenReady;
        o.isPlaying = s.isPlaying;
        o.isLoading = s.isLoading;
        o.isSeekable = s.isCurrentMediaItemSeekable;
        o.isSuppressed = s.suppression != media::PlaybackSuppression::None;
        o.playWhenReadyReason = s.playWhenReadyChangeReason;
        o.positionMs = s.positionMs;
        o.durationMs = s.durationMs;
        o.bufferedPositionMs = s.bufferedPositionMs;
        o.totalBufferedMs = m_P.TotalBufferedDurationMs();
        o.bufferedPercentage = m_P.BufferedPercentage();
        o.itemIndex = s.currentMediaItemIndex;
        o.itemCount = s.mediaItemCount;
        o.itemId = s.currentMediaId;
        o.title = s.mediaMetadata.title;
        o.hasNextItem = s.hasNextMediaItem;
        o.hasPreviousItem = s.hasPreviousMediaItem;
        o.repeatMode = s.repeatMode;
        o.shuffleEnabled = s.shuffleModeEnabled;
        o.speed = s.playbackParameters.speed;
        o.pitch = s.playbackParameters.pitch;
        o.hasVideo = s.hasVideo;
        o.hasAudio = s.hasAudio;
        o.videoWidth = s.videoWidth;
        o.videoHeight = s.videoHeight;
        o.videoRotationDegrees = s.rotationDegrees;
        o.videoPixelRatio = s.videoSize.pixelWidthHeightRatio;
        for (const auto& cue : s.currentCues.cues) o.subtitles += (o.subtitles.empty() ? "" : "\n") + cue.text.Text();
        o.error = s.error;
        if (s.playerError) { o.errorCode = s.playerError->errorCode; o.errorTimeMs = s.playerError->timestampMs; }
        o.deviceVolume = s.deviceVolume;
        o.minDeviceVolume = s.deviceInfo.minVolume;
        o.maxDeviceVolume = s.deviceInfo.maxVolume;
        o.isDeviceMuted = s.deviceMuted;
        o.isDeviceRemote = s.deviceInfo.playbackType == media::DeviceInfo::PlaybackType::Remote;
        o.isLive = s.isCurrentMediaItemLive;
        o.isDynamic = s.isCurrentMediaItemDynamic;
        if (const auto offset = m_P.CurrentLiveOffsetMs(); offset != media::kTimeUnset) o.liveOffsetMs = offset;
        if (s.windowStartTimeMs != media::kTimeUnset) o.windowStartTimeMs = s.windowStartTimeMs;
        o.windowClockOffsetMs = s.windowClockOffsetMs;
        o.positionInFirstPeriodMs = s.positionInFirstPeriodMs;
        return o;
    }

    void Player::SetItems(const std::vector<MediaItem>& items, int startIndex, std::int64_t startMs) {
        if (startIndex < 0 && startMs < 0) return m_P.SetMediaItems(ToMediaItems(items), true);
        m_P.SetMediaItems(ToMediaItems(items), std::max(startIndex, 0), startMs < 0 ? media::kTimeUnset : startMs);
    }
    void Player::SwapItems(const std::vector<MediaItem>& items) { m_P.SetMediaItems(ToMediaItems(items), false); }
    void Player::AddItems(const std::vector<MediaItem>& items, int index) {
        if (index < 0) m_P.AddMediaItems(ToMediaItems(items));
        else m_P.AddMediaItems(index, ToMediaItems(items));
    }
    void Player::ReplaceItems(int from, int to, const std::vector<MediaItem>& items) { m_P.ReplaceMediaItems(from, to, ToMediaItems(items)); }
    int Player::ItemCount() { return Part(m_P, [](const media::PlayerState& s) { return s.mediaItemCount; }); }
    std::optional<MediaItemDetails> Player::ItemAt(int index) {
        FollowPlaylist(m_P);
        if (index < 0 || index >= m_P.MediaItemCount()) return std::nullopt;
        return MediaItemDetails(m_P.MediaItemAt(index));
    }
    std::optional<MediaItemDetails> Player::CurrentItem() {
        FollowPlaylist(m_P);
        auto item = m_P.CurrentMediaItem();
        return item ? std::optional(MediaItemDetails(std::move(*item))) : std::nullopt;
    }
    int Player::NextIndex() { return FollowPlaylist(m_P), m_P.NextMediaItemIndex(); }
    int Player::PreviousIndex() { return FollowPlaylist(m_P), m_P.PreviousMediaItemIndex(); }
    MediaDetails Player::PlaylistDetails() { return FollowPlaylist(m_P), MediaDetails(m_P.PlaylistMetadata()); }
    MediaDetails Player::Details() { return MediaDetails(Part(m_P, [](const media::PlayerState& s) { return s.mediaMetadata; })); }

    void Player::SetSeekSteps(const SeekSteps& s) {
        m_P.SetSeekBackIncrementMs(s.backMs);
        m_P.SetSeekForwardIncrementMs(s.forwardMs);
        m_P.SetMaxSeekToPreviousPositionMs(s.previousWithinMs);
    }
    void Player::SetShuffleOrder(const std::vector<int>& order, std::uint64_t seed) {
        std::vector<int> sorted = order;
        std::ranges::sort(sorted);
        for (std::size_t i = 0; i < sorted.size(); ++i)
            if (sorted[i] != int(i)) throw std::invalid_argument("a shuffle order has every index once");
        if (int(order.size()) != m_P.MediaItemCount()) throw std::invalid_argument("a shuffle order is as long as the playlist");
        m_P.SetShuffleOrder(media::ShuffleOrder(order, seed));
    }
    bool Player::Can(media::PlayerCommand command) { return Part(m_P, [command](const media::PlayerState& s) { return s.availableCommands.Contains(command); }); }
    media::MediaItem::LiveConfiguration Player::LiveSettings() { return Part(m_P, [](const media::PlayerState& s) { return s.currentLiveConfiguration.value_or(media::MediaItem::LiveConfiguration{}); }); }

    TrackGroups Player::Tracks() { return TrackGroups(Part(m_P, [](const media::PlayerState& s) { return s.tracks; })); }
    void Player::SelectTrack(media::TrackType type, const std::string& groupId, int track) {
        auto p = TrackSelection();
        p.SetOverrideForType({ .type = type, .groupId = groupId, .trackIndices = track < 0 ? std::vector<int>{} : std::vector<int>{ track } });
        m_P.SetTrackSelectionParameters(std::move(p));
    }
    void Player::ClearSelectedTrack(media::TrackType type) {
        auto p = TrackSelection();
        p.ClearOverridesOfType(type);
        m_P.SetTrackSelectionParameters(std::move(p));
    }
    void Player::SetTrackTypeEnabled(media::TrackType type, bool enabled) {
        auto p = TrackSelection();
        p.SetTrackTypeDisabled(type, !enabled);
        m_P.SetTrackSelectionParameters(std::move(p));
    }
    void Player::SetPreferredAudioLanguages(const std::vector<std::string>& languages) {
        auto p = TrackSelection();
        p.preferredAudioLanguages = languages;
        m_P.SetTrackSelectionParameters(std::move(p));
    }
    void Player::SetPreferredTextLanguages(const std::vector<std::string>& languages) {
        auto p = TrackSelection();
        p.preferredTextLanguages = languages;
        m_P.SetTrackSelectionParameters(std::move(p));
    }
    CueList Player::Cues() { return CueList(Part(m_P, [](const media::PlayerState& s) { return s.currentCues; })); }
    int Player::AddListener(PlayerEvents events) { return m_P.AddListener(ListenerOf(m_P, std::move(events))); }

    Player& RememberPlayer(rt::Key key) { return rt::Composition::Current()->RememberNew<Player>({}, key); }
    Player& OpenPlayer() { return *new Player; }
    void OnPlayerEvents(Player& player, PlayerEvents events, rt::Key key) {
        auto& c = *rt::Composition::Current();
        c.Section([&] {
            auto& latest = c.Remember<std::shared_ptr<PlayerEvents>>([] { return std::make_shared<PlayerEvents>(); });
            *latest = std::move(events);
            c.DisposableEffect(rt::Keys(&player), [latest, &player]() -> kiln::Function<void()> {
                PlayerEvents e;
                e.onItem = [latest](int i, media::MediaItemTransitionReason r) { if (latest->onItem) latest->onItem(i, r); };
                e.onJump = [latest](const PlayerJump& jump) { if (latest->onJump) latest->onJump(jump); };
                e.onError = [latest](int code, const std::string& m) { if (latest->onError) latest->onError(code, m); };
                e.onPlaylistDetails = [latest](const MediaDetails& d) { if (latest->onPlaylistDetails) latest->onPlaylistDetails(d); };
                e.onState = [latest](media::PlaybackState s) { if (latest->onState) latest->onState(s); };
                e.onPlaying = [latest](bool playing) { if (latest->onPlaying) latest->onPlaying(playing); };
                e.onFirstFrame = [latest] { if (latest->onFirstFrame) latest->onFirstFrame(); };
                e.onCues = [latest](const CueList& q) { if (latest->onCues) latest->onCues(q); };
                const int id = player.AddListener(std::move(e));
                return [&player, id] { player.RemoveListener(id); };
            });
        }, key);
    }
    std::string PlayerErrorName(int errorCode) { return media::PlaybackException::ErrorCodeName(errorCode); }
    void VideoSurface(const ui::Modifier& modifier, Player& player, const VideoSurfaceOptions& options, rt::Key key) {
        rt::Composition::Current()->Section([&] { foundation::VideoSurface(modifier, player.Get(), options); }, key);
    }

    TrackNumbers TrackFormat::Numbers() const {
        TrackNumbers n;
        n.bitrate = m_F.bitrate; n.averageBitrate = m_F.averageBitrate; n.peakBitrate = m_F.peakBitrate;
        n.channelCount = m_F.channelCount; n.sampleRate = m_F.sampleRate; n.pcmEncoding = m_F.pcmEncoding;
        n.width = m_F.width; n.height = m_F.height;
        n.frameRate = m_F.frameRate; n.pixelWidthHeightRatio = m_F.pixelWidthHeightRatio;
        n.colorSpace = m_F.colorSpace; n.colorRange = m_F.colorRange; n.colorTransfer = m_F.colorTransfer;
        n.tileCountHorizontal = m_F.tileCountHorizontal; n.tileCountVertical = m_F.tileCountVertical;
        n.selectionFlags = m_F.selectionFlags; n.roleFlags = m_F.roleFlags;
        n.accessibilityChannel = m_F.accessibilityChannel;
        n.isProtected = m_F.drmInitData.has_value();
        return n;
    }
    CuePlace CueList::Place(int index) const {
        const media::Cue& c = At(index);
        CuePlace p;
        p.line = c.line; p.position = c.position; p.size = c.size;
        p.lineType = c.lineType; p.lineAnchor = c.lineAnchor; p.positionAnchor = c.positionAnchor;
        p.textSizeType = c.textSizeType; p.verticalType = c.verticalType;
        p.textSize = c.textSize; p.bitmapHeight = c.bitmapHeight; p.shearDegrees = c.shearDegrees;
        p.zIndex = c.zIndex;
        if (c.windowColorSet) p.windowColor = ui::Color(c.windowColor);
        return p;
    }

    void Subtitles(const ui::Modifier& modifier, Player& player, const SubtitleViewOptions& look, rt::Key key) {
        rt::Composition::Current()->Section([&] { foundation::Subtitles(modifier, player.Get(), look); }, key);
    }
    void CueSubtitles(const ui::Modifier& modifier, const CueOptions& shown, const SubtitleViewOptions& look, rt::Key key) {
        rt::Composition::Current()->Section([&] { foundation::Subtitles(modifier, media::CueGroup{ shown.cues, 0 }, look); }, key);
    }
    media::CaptionStyle UserCaptionStyle() { return media::UserCaptionStyle(); }
    float UserCaptionScale() { return media::CaptioningFontScale(); }
    std::optional<std::string> UserCaptionLanguage() { return media::CaptioningPreferredLanguage(); }

    // --- The media session --------------------------------------------------------------------------

    namespace {
        media::MediaSessionOptions ToSession(const MediaSessionOptions& in) {
            media::MediaSessionOptions out{ .onSkipToPrevious = in.onSkipToPrevious, .onSkipToNext = in.onSkipToNext, .sessionActivityUri = in.activityUri,
                                            .notification = in.notification, .onCustomCommand = in.onCustomCommand, .onSetRating = in.onRating };
            if (in.onItemsWanted)
                out.onAddMediaItems = [answer = in.onItemsWanted](std::vector<media::MediaItem> requested) -> std::optional<std::vector<media::MediaItem>> {
                    MediaItemsWanted wanted(std::move(requested));
                    answer(wanted);
                    auto items = wanted.Take();
                    return items.empty() ? std::nullopt : std::optional(std::move(items));
                };
            return out;
        }
    }
    MediaSession::MediaSession(Player& player, const MediaSessionOptions& options) : m_S(player.Get(), ToSession(options)) {}
    void MediaSession::SetExtras(const std::vector<MediaSessionExtra>& extras) {
        std::map<std::string, std::string> all;
        for (const auto& e : extras) all[e.name] = e.value;
        m_S.SetSessionExtras(std::move(all));
    }
    MediaSession& RememberMediaSession(Player& player, const MediaSessionOptions& options, rt::Key key) {
        return rt::Composition::Current()->RememberNew<MediaSession>(rt::Keys(&player), key, player, options);
    }
    MediaSession& OpenMediaSession(Player& player, const MediaSessionOptions& options) { return *new MediaSession(player, options); }

    // --- Licences kept on the device ------------------------------------------------------------------

    OfflineLicenses::OfflineLicenses(const License& license) {
        auto made = media::OfflineDrmLicenses::Create(ToDrm(license));
        if (made) m_L = std::move(*made);
        else m_Error = made.error().message.empty() ? media::PlaybackException::ErrorCodeName(made.error().errorCode) : made.error().message;
    }
    template<typename F> OfflineLicenseAnswer OfflineLicenses::Run(F&& f) {
        OfflineLicenseAnswer a;
        if (!m_L) {
            a.m_Code = media::PlaybackException::DrmSystemError;
            a.m_Error = m_Error;
            return a;
        }
        const auto call = std::make_shared<net::HttpCall>();
        { std::lock_guard lock(m_Mutex); m_Call = call; }
        f(a, *call);
        { std::lock_guard lock(m_Mutex); m_Call = nullptr; }
        return a;
    }
    namespace {
        void Refuse(OfflineLicenseAnswer& a, const media::PlaybackException& e) { a.m_Code = e.errorCode; a.m_Error = e.message; }
    }
    OfflineLicenseAnswer OfflineLicenses::Acquire(const std::vector<std::uint8_t>& data, const std::string& mimeType, const std::string& url) {
        return Run([&](OfflineLicenseAnswer& a, net::HttpCall& call) {
            if (auto id = m_L->Acquire(data, mimeType, call, url)) a.m_Id = std::move(*id); else Refuse(a, id.error());
        });
    }
    OfflineLicenseAnswer OfflineLicenses::Renew(const std::vector<std::uint8_t>& keySetId) {
        return Run([&](OfflineLicenseAnswer& a, net::HttpCall& call) {
            if (auto id = m_L->Renew(keySetId, call)) a.m_Id = std::move(*id); else Refuse(a, id.error());
        });
    }
    OfflineLicenseAnswer OfflineLicenses::Release(const std::vector<std::uint8_t>& keySetId) {
        return Run([&](OfflineLicenseAnswer& a, net::HttpCall& call) {
            if (auto done = m_L->Release(keySetId, call); !done) Refuse(a, done.error());
        });
    }
    OfflineLicenseAnswer OfflineLicenses::Query(const std::vector<std::uint8_t>& keySetId) {
        return Run([&](OfflineLicenseAnswer& a, net::HttpCall& call) {
            if (auto status = m_L->Query(keySetId, call)) a.m_Status = *status; else Refuse(a, status.error());
        });
    }
    void OfflineLicenses::Cancel() {
        std::shared_ptr<net::HttpCall> call;
        { std::lock_guard lock(m_Mutex); call = m_Call; }
        if (call) call->Cancel();
    }
    OfflineLicenses& OpenOfflineLicenses(const License& license) { return *new OfflineLicenses(license); }

}
