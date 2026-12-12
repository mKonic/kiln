#pragma once

#include "kiln/media/Cea608.h"
#include "kiln/media/stream/Mp4CaptionReader.h"

namespace kiln::media::stream {

    // A reset replays stateful CEA commands from the start. Publish only the
    // state at the target position, not intermediate updates during preroll.
    class Mp4CaptionPlayback {
    public:
        explicit Mp4CaptionPlayback(const Mp4CaptionTrack& track);
        void Reset();
        bool Due(std::int64_t positionUs) const;
        std::optional<CuesWithTiming> Advance(std::int64_t positionUs, const Mp4CaptionReadAt& read, bool publish = true);

    private:
        const std::vector<Mp4CaptionSample>& m_Samples;
        Cea608Decoder m_Decoder;
        std::size_t m_Next = 0;
        std::vector<std::uint8_t> m_Bytes;
        std::optional<CuesWithTiming> m_Latest;
    };

}
