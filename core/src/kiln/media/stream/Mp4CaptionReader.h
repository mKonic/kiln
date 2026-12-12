#pragma once

#include "kiln/media/TrackSelection.h"

#include <kiln/Function.h>

#include <span>

namespace kiln::media::stream {

    using Mp4CaptionReadAt = kiln::Function<std::size_t(std::uint64_t offset, void* data, std::size_t length)>;
    struct Mp4CaptionSample {
        std::int64_t timeUs;
        std::uint64_t fileOffset;
        std::uint32_t size;
    };
    struct Mp4CaptionTrack {
        Format format;
        std::vector<Mp4CaptionSample> samples;
        std::uint64_t trackBoxTypeOffset = 0;   // position of the 'trak' type, not its size
    };

    // QuickTime c608 tracks from a seekable progressive MP4/MOV. Reads the container
    // headers and caption sample tables, not audio/video data or the caption payloads.
    std::vector<Mp4CaptionTrack> ReadMp4CaptionTracks(std::uint64_t length, const Mp4CaptionReadAt& readAt);

    // Media3's c608/cdat transformation. Returns the two-byte (field-one) CEA-608 pairs.
    std::span<const std::uint8_t> Mp4CaptionPairs(std::span<const std::uint8_t> sample);

}
