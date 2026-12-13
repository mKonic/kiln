#pragma once

#include <cstdint>
#include <limits>

namespace kiln::media::detail {
    // Convert a source clock timestamp to the codec's slow-motion presentation clock.
    // Android's surface encoder already does this for video; use it only for audio and
    // recorder actions in the original source clock. Round as CameraX/GraphicBufferSource do.
    constexpr std::int64_t RecordingPresentationTime(std::int64_t sourceUs, int captureFps, int encodeFps) {
        if (captureFps <= encodeFps || encodeFps <= 0 || sourceUs < 0) return sourceUs;
        constexpr auto max = std::numeric_limits<std::int64_t>::max();
        const auto whole = sourceUs / encodeFps;
        const auto fraction = (sourceUs % encodeFps * captureFps + encodeFps / 2) / encodeFps;
        if (whole > (max - fraction) / captureFps) return max;
        return whole * captureFps + fraction;
    }
}
