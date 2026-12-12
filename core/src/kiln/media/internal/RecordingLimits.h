#pragma once

#include <cstdint>
#include <limits>
#include <optional>

namespace kiln::media::detail {
    // The pinned CameraX Recorder budgets 95% of the file size for encoded payloads. Its
    // duration test includes the muxer's estimate for the final sample (the previous interval
    // of that track). The first sample in a track has no previous interval.
    class RecordingLimits {
    public:
        constexpr RecordingLimits(std::int64_t fileBytes, std::int64_t durationMs)
            : m_payloadBudget(fileBytes > 0 ? fileBytes / 20 * 19 + (fileBytes % 20 * 19 + 10) / 20 : kUnlimited),
              m_durationUs(durationMs > 0 && durationMs <= kUnlimited / 1000 ? durationMs * 1000 : kUnlimited) {}

        // Inputs are nonnegative. Check startup audio and the keyframe together, before the
        // muxer starts, and later samples against the bytes that were successfully written.
        constexpr bool FitsPayload(std::int64_t written, std::int64_t additional) const {
            return written <= m_payloadBudget && additional <= m_payloadBudget - written;
        }
        constexpr bool FitsTime(std::int64_t timeUs, std::optional<std::int64_t> previousTrackTimeUs) const {
            if (!previousTrackTimeUs || m_durationUs == kUnlimited) return true;
            const auto sampleDuration = timeUs > *previousTrackTimeUs ? timeUs - *previousTrackTimeUs : 0;
            return timeUs <= m_durationUs && sampleDuration <= m_durationUs - timeUs;
        }

    private:
        static constexpr auto kUnlimited = std::numeric_limits<std::int64_t>::max();
        std::int64_t m_payloadBudget, m_durationUs;
    };

    // Recorder's output-volume budget. An unsupported/unknown volume must not block a
    // recording; actual failures can still identify a full volume independently.
    class RecordingStorage {
    public:
        static constexpr std::int64_t kReserve = 50 * 1024 * 1024;
        static constexpr bool Insufficient(std::optional<std::int64_t> available) {
            return available && *available < kReserve;
        }
        constexpr bool Update(std::optional<std::int64_t> available) {
            if (Insufficient(available)) return false;
            m_headroom = available ? *available - kReserve : std::numeric_limits<std::int64_t>::max();
            return true;
        }
        constexpr bool NeedsRefresh(std::int64_t bytesWritten) const { return bytesWritten > m_headroom; }

    private:
        std::int64_t m_headroom = std::numeric_limits<std::int64_t>::max();
    };
}
