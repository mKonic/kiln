#pragma once

#include <cstdint>
#include <limits>

namespace kiln::media::detail {
    // AudioStreamImpl.generatePresentationTimeNs: a missing timestamp is transient, but
    // a timestamp too far from the recording clock disqualifies that source until restart.
    class RecordingAudioClock {
    public:
        bool UseTimestamp() const { return !fallback; }

        std::int64_t PresentationNs(std::int64_t now, std::int64_t framesRead, int sampleRate,
                                    bool available, std::int64_t position, std::int64_t timestamp) {
            if (fallback || !available) return now;
            constexpr std::int64_t second = 1'000'000'000;
            constexpr auto max = std::numeric_limits<std::int64_t>::max();
            // A malformed platform position must not overflow the interpolation.
            if (position >= 0 && timestamp >= 0 && framesRead >= 0 && sampleRate > 0) {
                const auto delta = framesRead - position;
                if (delta >= -max / second && delta <= max / second) {
                    const auto correction = delta * second / sampleRate;
                    if (correction <= max - timestamp) {
                        const auto time = timestamp + correction < 0 ? 0 : timestamp + correction;
                        const auto drift = time > now ? time - now : now - time;
                        if (drift <= second / 2) return time;
                    }
                }
            }
            fallback = true;
            return now;
        }

    private:
        bool fallback = false;
    };
}
