#include "kiln/media/stream/Mp4CaptionPlayback.h"

#include <utility>

namespace kiln::media::stream {

    Mp4CaptionPlayback::Mp4CaptionPlayback(const Mp4CaptionTrack& track)
        : m_Samples(track.samples), m_Decoder(track.format.accessibilityChannel, true) {}

    void Mp4CaptionPlayback::Reset() {
        m_Next = 0;
        m_Decoder.Reset();
        m_Latest.reset();
    }

    bool Mp4CaptionPlayback::Due(std::int64_t positionUs) const {
        return m_Next < m_Samples.size() && m_Samples[m_Next].timeUs <= positionUs;
    }

    std::optional<CuesWithTiming> Mp4CaptionPlayback::Advance(std::int64_t positionUs, const Mp4CaptionReadAt& read, bool publish) {
        for (int count = 0; count < 64 && Due(positionUs); ++count) {
            const auto& sample = m_Samples[m_Next++];
            m_Bytes.resize(sample.size);
            std::size_t have = 0;
            while (have < m_Bytes.size()) {
                const auto got = read(sample.fileOffset + have, m_Bytes.data() + have, m_Bytes.size() - have);
                if (!got || got > m_Bytes.size() - have) break;
                have += got;
            }
            if (have != m_Bytes.size()) continue;
            const auto payload = Mp4CaptionPairs(m_Bytes);
            if (payload.empty()) continue;
            m_Decoder.Queue(sample.timeUs, payload);
            if (auto out = m_Decoder.Dequeue(sample.timeUs)) m_Latest = std::move(out->cues);
        }
        if (Due(positionUs) || !publish) return {};
        if (auto timeout = m_Decoder.Dequeue(positionUs)) m_Latest = std::move(timeout->cues);
        return std::exchange(m_Latest, {});
    }

}
