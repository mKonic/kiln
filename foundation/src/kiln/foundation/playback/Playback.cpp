#include "kiln/foundation/playback/Playback.h"

#include "kiln/media/stream/DrmInitData.h"
#include "kiln/runtime/Composition.h"
#include "kiln/runtime/State.h"

#include <algorithm>
#include <memory>
#include <stdexcept>

namespace kiln::foundation::playback {

    namespace {
        // The state now; content that asks runs again when it changes.
        const media::PlayerState& Read(media::Player& player) {
            return rt::Composition::Current() ? rt::CollectAsState(player.StateFlow()).Get() : player.State();
        }
        media::stream::Uuid SchemeOf(const std::string& scheme) {
            return scheme == "widevine" ? media::stream::kWidevineUuid : scheme == "clearkey" ? media::stream::kClearkeyUuid
                : scheme == "playready" ? media::stream::kPlayreadyUuid : media::stream::ParseUuid(scheme);
        }
        std::vector<media::MediaItem> ToMediaItems(const std::vector<Item>& items) {
            std::vector<media::MediaItem> out;
            out.reserve(items.size());
            for (const auto& i : items) out.push_back(ToMediaItem(i));
            return out;
        }
        media::PlayerListener ListenerOf(media::Player& player, Events e) {
            media::PlayerListener l;
            if (e.onItem)
                l.onMediaItemTransition = [f = std::move(e.onItem), &player](const std::optional<media::MediaItem>& item, media::MediaItemTransitionReason reason) {
                    f(item ? player.CurrentMediaItemIndex() : -1, reason);
                };
            if (e.onJump)
                l.onPositionDiscontinuity = [f = std::move(e.onJump)](const media::PositionInfo& a, const media::PositionInfo& b, media::DiscontinuityReason reason) {
                    f(a.mediaItemIndex, a.positionMs, b.mediaItemIndex, b.positionMs, reason);
                };
            if (e.onError) l.onPlayerError = [f = std::move(e.onError)](const media::PlaybackException& x) { f(x.errorCode, x.message); };
            if (e.onPlaylistDetails) l.onPlaylistMetadataChanged = [f = std::move(e.onPlaylistDetails)](const media::MediaMetadata& m) { f(Details(m)); };
            l.onRenderedFirstFrame = std::move(e.onFirstFrame);
            if (e.onCues) l.onCues = [f = std::move(e.onCues)](const media::CueGroup& g) { f(CueList(g)); };
            return l;
        }
    }

    media::MediaItem ToMediaItem(const Item& in) {
        media::MediaItem out = media::MediaItem::FromUri(in.uri);
        out.mediaId = in.id;
        out.mimeType = in.mimeType;
        out.mediaMetadata = in.metadata;
        out.clippingConfiguration = in.clip;
        out.subtitleConfigurations = in.subtitles;
        out.liveConfiguration = in.live;
        out.requestMetadata = { in.requestUri, in.searchQuery };
        if (in.license) {
            media::MediaItem::DrmConfiguration drm;
            drm.scheme = SchemeOf(in.license->scheme);
            drm.licenseUri = in.license->url;
            for (const auto& h : in.license->headers) drm.licenseRequestHeaders.emplace_back(h.name, h.value);
            drm.forceDefaultLicenseUri = in.license->forceUrl;
            drm.offlineLicenseKeySetId = in.license->keySetId;
            drm.multiSession = in.license->multiSession;
            if (drm.multiSession && drm.offlineLicenseKeySetId) throw std::invalid_argument("a License kept on the device has one session");
            out.drmConfiguration = std::move(drm);
        }
        return out;
    }

    void SetItems(media::Player& player, const std::vector<Item>& items, int startIndex, std::int64_t startMs) {
        if (startIndex < 0 && startMs < 0) return player.SetMediaItems(ToMediaItems(items), true);
        player.SetMediaItems(ToMediaItems(items), std::max(startIndex, 0), startMs < 0 ? media::kTimeUnset : startMs);
    }
    void SwapItems(media::Player& player, const std::vector<Item>& items) { player.SetMediaItems(ToMediaItems(items), false); }
    void AddItems(media::Player& player, const std::vector<Item>& items, int index) {
        if (index < 0) player.AddMediaItems(ToMediaItems(items));
        else player.AddMediaItems(index, ToMediaItems(items));
    }
    void ReplaceItems(media::Player& player, int from, int to, const std::vector<Item>& items) { player.ReplaceMediaItems(from, to, ToMediaItems(items)); }
    void ClearItems(media::Player& player) { player.ClearMediaItems(); }
    int ItemCount(media::Player& player) { return Read(player).mediaItemCount; }
    std::optional<ItemInfo> ItemAt(media::Player& player, int index) {
        (void)Read(player);
        if (index < 0 || index >= player.MediaItemCount()) return std::nullopt;
        return ItemInfo(player.MediaItemAt(index));
    }
    std::optional<ItemInfo> CurrentItem(media::Player& player) {
        (void)Read(player);
        auto item = player.CurrentMediaItem();
        return item ? std::optional(ItemInfo(std::move(*item))) : std::nullopt;
    }
    int NextIndex(media::Player& player) { return (void)Read(player), player.NextMediaItemIndex(); }
    int PreviousIndex(media::Player& player) { return (void)Read(player), player.PreviousMediaItemIndex(); }
    void SetPlaylistDetails(media::Player& player, const media::MediaMetadata& details) { player.SetPlaylistMetadata(details); }
    Details PlaylistDetails(media::Player& player) { return (void)Read(player), Details(player.PlaylistMetadata()); }
    Details CurrentDetails(media::Player& player) { return Details(Read(player).mediaMetadata); }

    void SeekToNextItem(media::Player& player) { player.SeekToNextMediaItem(); }
    void SeekToPreviousItem(media::Player& player) { player.SeekToPreviousMediaItem(); }
    void SeekToItemDefaultPosition(media::Player& player, int index) { player.SeekToDefaultPosition(index); }
    void SetSeekSteps(media::Player& player, const SeekSteps& s) {
        player.SetSeekBackIncrementMs(s.backMs);
        player.SetSeekForwardIncrementMs(s.forwardMs);
        player.SetMaxSeekToPreviousPositionMs(s.previousWithinMs);
    }
    SeekSteps SeekStepsOf(media::Player& player) { return { player.SeekBackIncrementMs(), player.SeekForwardIncrementMs(), player.MaxSeekToPreviousPositionMs() }; }
    void SetShuffleOrder(media::Player& player, const std::vector<int>& order, std::uint64_t seed) {
        std::vector<int> sorted = order;
        std::ranges::sort(sorted);
        for (std::size_t i = 0; i < sorted.size(); ++i)
            if (sorted[i] != int(i)) throw std::invalid_argument("a shuffle order has every index once");
        if (int(order.size()) != player.MediaItemCount()) throw std::invalid_argument("a shuffle order is as long as the playlist");
        player.SetShuffleOrder(media::ShuffleOrder(order, seed));
    }
    bool Can(media::Player& player, media::PlayerCommand command) { return Read(player).availableCommands.Contains(command); }
    float Volume(media::Player& player) { return player.Volume(); }
    void Mute(media::Player& player) { player.Mute(); }
    void Unmute(media::Player& player) { player.Unmute(); }
    void SetAttributes(media::Player& player, const media::AudioAttributes& attributes, bool handleAudioFocus) { player.SetAudioAttributes(attributes, handleAudioFocus); }
    void SetDeviceVolumeControl(media::Player& player, bool enabled) { player.SetDeviceVolumeControlEnabled(enabled); }
    void SetDeviceVolume(media::Player& player, int volume, int flags) { player.SetDeviceVolume(volume, flags); }
    void StepDeviceVolume(media::Player& player, bool up, int flags) { up ? player.IncreaseDeviceVolume(flags) : player.DecreaseDeviceVolume(flags); }
    void SetDeviceMuted(media::Player& player, bool muted, int flags) { player.SetDeviceMuted(muted, flags); }
    void SetWakeMode(media::Player& player, media::WakeMode mode) { player.SetWakeMode(mode); }
    void SetStuckTimeouts(media::Player& player, const StuckTimeouts& t) { player.SetStuckDetectionTimeoutsMs(t.bufferingMs, t.playingMs, t.notEndingMs, t.suppressedMs); }
    void SetVideoWindow(media::Player& player, void* window) { player.SetSurface({ window }); }

    Status StatusOf(media::Player& player) {
        const media::PlayerState& s = Read(player);
        Status o;
        o.isLoading = s.isLoading;
        o.isSeekable = s.isCurrentMediaItemSeekable;
        o.playWhenReadyReason = s.playWhenReadyChangeReason;
        o.isSuppressed = s.suppression != media::PlaybackSuppression::None;
        if (s.playerError) { o.errorCode = s.playerError->errorCode; o.errorTimeMs = s.playerError->timestampMs; }
        o.bufferedPercentage = player.BufferedPercentage();
        o.totalBufferedMs = player.TotalBufferedDurationMs();
        o.speed = s.playbackParameters.speed;
        o.pitch = s.playbackParameters.pitch;
        o.deviceVolume = s.deviceVolume;
        o.minDeviceVolume = s.deviceInfo.minVolume;
        o.maxDeviceVolume = s.deviceInfo.maxVolume;
        o.isDeviceMuted = s.deviceMuted;
        o.isDeviceRemote = s.deviceInfo.playbackType == media::DeviceInfo::PlaybackType::Remote;
        if (s.windowStartTimeMs != media::kTimeUnset) o.windowStartTimeMs = s.windowStartTimeMs;
        o.windowClockOffsetMs = s.windowClockOffsetMs;
        o.positionInFirstPeriodMs = s.positionInFirstPeriodMs;
        o.isLive = s.currentLiveConfiguration.has_value();
        return o;
    }
    media::MediaItem::LiveConfiguration LiveSettingsOf(media::Player& player) { return Read(player).currentLiveConfiguration.value_or(media::MediaItem::LiveConfiguration{}); }
    std::string ErrorName(int errorCode) { return media::PlaybackException::ErrorCodeName(errorCode); }

    FormatNumbers FormatInfo::Numbers() const {
        FormatNumbers n;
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
    TrackGroups TracksOf(media::Player& player) { return TrackGroups(Read(player).tracks); }
    void SetTrackSelection(media::Player& player, const media::TrackSelectionParameters& parameters) { player.SetTrackSelectionParameters(parameters); }
    media::TrackSelectionParameters TrackSelectionOf(media::Player& player) { return player.GetTrackSelectionParameters(); }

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
    CueList CuesOf(media::Player& player) { return CueList(Read(player).currentCues); }

    int Listen(media::Player& player, Events events) { return player.AddListener(ListenerOf(player, std::move(events))); }
    void StopListening(media::Player& player, int listener) { player.RemoveListener(listener); }
    void WhilePlaying(media::Player& player, Events events, rt::Key key) {
        auto& c = *rt::Composition::Current();
        auto& latest = c.Remember<std::shared_ptr<Events>>([] { return std::make_shared<Events>(); }, {}, key);
        *latest = std::move(events);
        c.DisposableEffect(rt::Keys(&player), [latest, &player]() -> kiln::Function<void()> {
            Events e;
            e.onItem = [latest](int i, media::MediaItemTransitionReason r) { if (latest->onItem) latest->onItem(i, r); };
            e.onJump = [latest](int a, std::int64_t b, int x, std::int64_t y, media::DiscontinuityReason r) { if (latest->onJump) latest->onJump(a, b, x, y, r); };
            e.onError = [latest](int code, const std::string& m) { if (latest->onError) latest->onError(code, m); };
            e.onPlaylistDetails = [latest](const Details& d) { if (latest->onPlaylistDetails) latest->onPlaylistDetails(d); };
            e.onFirstFrame = [latest] { if (latest->onFirstFrame) latest->onFirstFrame(); };
            e.onCues = [latest](const CueList& q) { if (latest->onCues) latest->onCues(q); };
            const int id = Listen(player, std::move(e));
            return [&player, id] { player.RemoveListener(id); };
        }, key);
    }

    void Subtitles(const ui::Modifier& modifier, media::Player& player, const SubtitleViewOptions& look, rt::Key key) {
        rt::Composition::Current()->Section([&] { foundation::Subtitles(modifier, player, look); }, key);
    }
    void CueSubtitles(const ui::Modifier& modifier, const CueOptions& shown, const SubtitleViewOptions& look, rt::Key key) {
        rt::Composition::Current()->Section([&] { foundation::Subtitles(modifier, media::CueGroup{ shown.cues, 0 }, look); }, key);
    }
    media::CaptionStyle UserCaptionStyle() { return media::UserCaptionStyle(); }
    float UserCaptionScale() { return media::CaptioningFontScale(); }
    std::optional<std::string> UserCaptionLanguage() { return media::CaptioningPreferredLanguage(); }

    void SetSessionDetails(media::MediaSession& session, const media::MediaMetadata& details) { session.SetMetadata(details); }
    void SetSessionActivity(media::MediaSession& session, const std::string& uri) { session.SetSessionActivity(uri); }
    void AnswerRequests(media::MediaSession& session, kiln::Function<void(ItemsWanted&)> answer) {
        if (!answer) return session.SetOnAddMediaItems({});
        session.SetOnAddMediaItems([answer = std::move(answer)](std::vector<media::MediaItem> requested) -> std::optional<std::vector<media::MediaItem>> {
            ItemsWanted wanted(std::move(requested));
            answer(wanted);
            auto items = wanted.Take();
            return items.empty() ? std::nullopt : std::optional(std::move(items));
        });
    }

}
