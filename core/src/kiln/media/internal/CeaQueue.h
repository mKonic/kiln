#pragma once

#include "kiln/media/CeaDecoder.h"

#include <map>

namespace kiln::media::detail {

    // CEA inputs are decoded at playback time, in media-time order and FIFO for ties.
    // EOS follows all queued samples, regardless of its timestamp.
    class CeaQueue {
    public:
        void Queue(std::int64_t timeUs, std::span<const std::uint8_t> bytes) {
            m_Packets.emplace(timeUs, std::vector<std::uint8_t>(bytes.begin(), bytes.end()));
        }
        void QueueEndOfStream(std::int64_t timeUs) { m_Eos = timeUs; }

        template <class Decode>
        std::optional<CeaDecoderOutput> Dequeue(std::int64_t positionUs, Decode&& decode) {
            while (!m_Packets.empty() && m_Packets.begin()->first <= positionUs) {
                auto sample = m_Packets.extract(m_Packets.begin());
                if (auto change = decode(std::span<const std::uint8_t>(sample.mapped())))
                    return CeaDecoderOutput{ CuesWithTiming(std::move(*change), sample.key(), kTimeUnset) };
            }
            if (m_Packets.empty() && m_Eos && *m_Eos <= positionUs) {
                m_Eos.reset();
                return CeaDecoderOutput{ .endOfStream = true };
            }
            return std::nullopt;
        }

    private:
        std::multimap<std::int64_t, std::vector<std::uint8_t>> m_Packets;
        std::optional<std::int64_t> m_Eos;
    };

}
