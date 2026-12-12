#pragma once

#include "kiln/media/Cue.h"

#include <array>
#include <limits>

namespace kiln::media::detail {

    using SubtitleBytes = std::span<const std::uint8_t>;
    using Rgba = std::array<std::uint8_t, 4>;
    static_assert(sizeof(Rgba) == 4);

    inline int BigEndianU16(SubtitleBytes data, std::size_t offset) {
        return (data[offset] << 8) | data[offset + 1];
    }

    // Media3's Util.maybeInflate: use the original sample when inflation fails. VobSub can
    // additionally use the SPU's 16-bit packet size to bound the inflated bytes.
    bool MaybeInflate(SubtitleBytes input, std::vector<std::uint8_t>& output,
                      std::size_t maxBytes = std::numeric_limits<int>::max());

    Rgba YCrCbToRgba(int y, int cr, int cb, std::uint8_t alpha);

    Cue MakeBitmapCue(std::span<const Rgba> rgba, int width, int height, int x, int y, int planeWidth, int planeHeight,
                      bool premultiplied = false);

}
