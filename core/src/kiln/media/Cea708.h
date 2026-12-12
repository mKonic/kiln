#pragma once

#include "kiln/media/CeaDecoder.h"

#include <memory>

namespace kiln::media {

    // Stateful CEA-708 decoder for three-byte cc_data packets. Each output is a
    // replacement group of the selected DTVCC service's visible windows.
    class Cea708Decoder {
    public:
        explicit Cea708Decoder(int accessibilityChannel = 1);
        ~Cea708Decoder();
        void Queue(std::int64_t timeUs, std::span<const std::uint8_t> data);
        void QueueEndOfStream(std::int64_t timeUs = kTimeEndOfSource);
        std::optional<CeaDecoderOutput> Dequeue(std::int64_t playbackPositionUs);
        void Reset();

    private:
        struct Impl;
        std::unique_ptr<Impl> m_Impl;
    };

}
