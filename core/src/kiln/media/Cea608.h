#pragma once

#include "kiln/media/CeaDecoder.h"

#include <memory>

namespace kiln::media {

    // Stateful CEA-608 decoder, following Media3. Raw cc_data uses three-byte packets;
    // MP4 c608 samples have two bytes per packet and implicitly use field 1.
    class Cea608Decoder {
    public:
        static constexpr std::int64_t kMinDataChannelTimeoutMs = 16'000;
        explicit Cea608Decoder(int accessibilityChannel = 1, bool mp4 = false,
                               std::int64_t validDataChannelTimeoutMs = kMinDataChannelTimeoutMs);
        ~Cea608Decoder();
        void Queue(std::int64_t timeUs, std::span<const std::uint8_t> data);
        void QueueEndOfStream(std::int64_t timeUs = kTimeEndOfSource);
        std::optional<CeaDecoderOutput> Dequeue(std::int64_t playbackPositionUs);
        void Reset();

    private:
        struct Impl;
        std::unique_ptr<Impl> m_Impl;
    };

}
