#pragma once

#include "kiln/media/TrackSelection.h"

#include <kiln/Function.h>

#include <span>

namespace kiln::media::stream {

    // Read ATSC caption_service_descriptor entries on the first program's video
    // elementary stream. nullopt: no complete valid video PMT yet. An empty result
    // means the PMT is valid but contains no services. HLS's default CC1 fallback
    // applies only when the playlist and PMT omit the caption configuration.
    std::optional<std::vector<Format>> ReadTsCaptionServices(std::span<const std::uint8_t> bytes, bool defaultCc1);
    using TsReadAt = kiln::Function<std::size_t(std::uint64_t, std::span<std::uint8_t>)>;
    // Progressive TS: scan for the first program's current PMT in blocks, without
    // reading the whole source into memory. Media3 doesn't guess CC1 in this mode.
    std::optional<std::vector<Format>> ReadTsCaptionServices(std::uint64_t size, const TsReadAt& read);

}
