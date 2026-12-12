#pragma once

#include "kiln/media/Cue.h"

namespace kiln::media::stream {

    // A clear fragmented ISO BMFF subtitle track. `mediaOffset` is the byte position of the
    // first byte of `media` in its source (for absolute tfhd data offsets). An empty `init`
    // means the moov is part of `media`. The input spans need only live through the call.
    // `timeOffsetUs` maps the MP4 media timeline to the presentation timeline; stpp's TTML
    // timestamps are absolute on that media timeline, while wvtt/tx3g are sample-relative.
    std::vector<CuesWithTiming> ParseMp4Text(std::span<const std::uint8_t> init,
                                            std::span<const std::uint8_t> media,
                                            std::int64_t mediaOffset, std::int64_t timeOffsetUs,
                                            std::string_view sampleMimeType);

}
