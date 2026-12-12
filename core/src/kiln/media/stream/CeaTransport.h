#pragma once

#include <kiln/Function.h>

#include <cstdint>
#include <span>

namespace kiln::media::stream {

    enum class CeaVideoCodec { Avc, Hevc, Mpeg2 };
    using CeaDataOutput = kiln::Function<void(std::span<const std::uint8_t>)>;

    // ATSC cc_data carried in registered user-data SEI messages (AVC/HEVC) or
    // MPEG-2 user_data. A zero nalLengthSize means start codes (Annex B); 1–4
    // selects the big-endian NAL length field used in raw MP4 video samples.
    // Call once per clear access unit, using its presentation time for the outputs.
    // Each callback receives the caption triplets of one message, valid until it returns.
    void ReadCeaVideoSample(std::span<const std::uint8_t> sample, CeaVideoCodec codec,
                            const CeaDataOutput& output, int nalLengthSize = 0);

}
