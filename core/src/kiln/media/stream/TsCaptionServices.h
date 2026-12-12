#pragma once

#include "kiln/media/TrackSelection.h"

#include <span>

namespace kiln::media::stream {

    // Read ATSC caption_service_descriptor entries on the first program's video
    // elementary stream. nullopt: no complete valid video PMT yet. An empty result
    // means the PMT is valid but contains no services. HLS's default CC1 fallback
    // applies only when the playlist and PMT omit the caption configuration.
    std::optional<std::vector<Format>> ReadTsCaptionServices(std::span<const std::uint8_t> bytes, bool defaultCc1);

}
