#include "kiln/media/stream/CeaTrackBuffer.h"

#include "kiln/media/Cea608.h"
#include "kiln/media/Cea708.h"
#include "kiln/media/stream/StreamUtil.h"

#include <map>

namespace kiln::media::stream {

    struct CeaTrackBuffer::Impl {
        struct Track {
            std::unique_ptr<Cea608Decoder> cea608;
            std::unique_ptr<Cea708Decoder> cea708;
            std::optional<CuesWithTiming> current;
            bool mp4 = false;
            void Reset() {
                if (cea608) cea608->Reset();
                if (cea708) cea708->Reset();
                current.reset();
            }
            void Queue(std::int64_t time, std::span<const std::uint8_t> packet) {
                if (cea608) cea608->Queue(time, packet);
                if (cea708) cea708->Queue(time, packet);
            }
            bool Advance(std::int64_t time) {
                bool changed = false;
                for (;;) {
                    auto out = cea608 ? cea608->Dequeue(time) : cea708 ? cea708->Dequeue(time) : std::nullopt;
                    if (!out || out->endOfStream) return changed;
                    current = std::move(out->cues);
                    changed = true;
                }
            }
        };
        std::vector<Track> tracks;
        // nullopt: a period/discontinuity boundary, ordered among the samples. Do not
        // flush the old service when reading ahead across that boundary.
        struct Packet {
            std::optional<std::size_t> track;
            std::vector<std::uint8_t> bytes;
        };
        std::multimap<std::int64_t, std::optional<Packet>> events;
    };

    CeaTrackBuffer::CeaTrackBuffer(const std::vector<Format>& formats) : m_Impl(std::make_unique<Impl>()) {
        for (const auto& f : formats) {
            auto& track = m_Impl->tracks.emplace_back();
            if (f.sampleMimeType == MimeTypes::APPLICATION_CEA608)
                track.cea608 = std::make_unique<Cea608Decoder>(f.accessibilityChannel);
            else if (f.sampleMimeType == MimeTypes::APPLICATION_MP4CEA608) {
                track.mp4 = true;
                track.cea608 = std::make_unique<Cea608Decoder>(f.accessibilityChannel, true);
            } else if (f.sampleMimeType == MimeTypes::APPLICATION_CEA708)
                track.cea708 = std::make_unique<Cea708Decoder>(f.accessibilityChannel);
        }
    }
    CeaTrackBuffer::~CeaTrackBuffer() = default;

    void CeaTrackBuffer::Queue(std::int64_t timeUs, std::span<const std::uint8_t> ccData) {
        if (!ccData.empty()) m_Impl->events.emplace(timeUs, Impl::Packet{ {}, { ccData.begin(), ccData.end() } });
    }
    void CeaTrackBuffer::QueueMp4(std::size_t track, std::int64_t timeUs, std::span<const std::uint8_t> pairs) {
        if (track < m_Impl->tracks.size() && m_Impl->tracks[track].mp4 && !pairs.empty())
            m_Impl->events.emplace(timeUs, Impl::Packet{ track, { pairs.begin(), pairs.end() } });
    }
    void CeaTrackBuffer::Discontinuity(std::int64_t timeUs) {
        // Drop decode-ahead samples from the old rendition beyond the boundary.
        auto& events = m_Impl->events;
        events.erase(events.lower_bound(timeUs), events.end());
        events.emplace(timeUs, std::nullopt);
    }
    void CeaTrackBuffer::Reset() {
        m_Impl->events.clear();
        for (auto& track : m_Impl->tracks) track.Reset();
    }
    std::optional<CuesWithTiming> CeaTrackBuffer::Current(int track) const {
        return track >= 0 && std::size_t(track) < m_Impl->tracks.size() ? m_Impl->tracks[track].current : std::nullopt;
    }
    std::optional<CuesWithTiming> CeaTrackBuffer::Advance(std::int64_t now, int selected) {
        auto& state = *m_Impl;
        bool changed = false;
        const auto drain = [&] {
            for (std::size_t i = 0; i < state.tracks.size(); ++i)
                if (state.tracks[i].Advance(now) && int(i) == selected) changed = true;
        };
        while (!state.events.empty() && state.events.begin()->first <= now) {
            auto event = state.events.extract(state.events.begin());
            if (event.mapped()) {
                const auto& packet = *event.mapped();
                if (packet.track) state.tracks[*packet.track].Queue(event.key(), packet.bytes);
                else for (auto& track : state.tracks) if (!track.mp4) track.Queue(event.key(), packet.bytes);
            } else {
                for (auto& track : state.tracks) {
                    track.Reset();
                    track.current.emplace(std::vector<Cue>{}, event.key(), kTimeUnset);
                }
                changed = true;
            }
        }
        drain();
        return changed ? Current(selected) : std::nullopt;
    }

}
