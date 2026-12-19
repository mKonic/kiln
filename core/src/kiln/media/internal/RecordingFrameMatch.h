#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace kiln::media::detail {
    // One per Camera2 encoder attachment. Old encoded buffers can outlive the camera that
    // submitted them. A timestamp merely greater than the first new timestamp isn't proof
    // of ownership: different sensors need not even share an epoch.
    class RecordingFrameMatch {
    public:
        void Started(std::int64_t sensorNs, std::int64_t recordingUs) {
            if (sensorNs <= 0) return;
            // Preserve the first clock sample across subsequent capture callback jitter.
            if (!offset) offset = recordingUs - sensorNs / 1000;
            starts[next] = sensorNs;
            next = (next + 1) % starts.size();
        }
        std::optional<std::int64_t> OffsetFor(std::int64_t ptsUs) const {
            for (const auto ns : starts) {
                // Surface codecs truncate or round nanoseconds to whole microseconds.
                if (ns > 0 && (ptsUs == ns / 1000 || ptsUs == ns / 1000 + (ns % 1000 >= 500))) return offset;
            }
            return {};
        }
    private:
        // Eviction only defers admission until a newer, verifiable keyframe.
        std::array<std::int64_t, 64> starts{};
        std::size_t next = 0;
        std::optional<std::int64_t> offset;
    };
}
