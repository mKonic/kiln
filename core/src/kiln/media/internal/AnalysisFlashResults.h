#pragma once

#include "kiln/media/internal/CameraFlashState.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace kiln::media::detail {
    // Result and ImageReader callbacks are independent. Match only equal sensor timestamps.
    // External synchronization belongs to the reader; Unknown is a result, not an empty slot.
    class AnalysisFlashResults {
    public:
        explicit AnalysisFlashResults(std::size_t capacity) : m_Results(capacity) {}

        void Put(std::int64_t timestamp, FlashState state) {
            if (timestamp <= m_LastDelivered || m_Results.empty()) return;
            if (auto found = Find(timestamp); found != m_Results.end()) {
                found->state = state;
                return;
            }
            auto oldest = std::ranges::min_element(m_Results, {}, &Entry::timestamp);
            if (oldest->timestamp < timestamp) *oldest = { timestamp, state };
        }

        bool Contains(std::int64_t timestamp) const {
            return timestamp > m_LastDelivered && Find(timestamp) != m_Results.end();
        }

        FlashState Take(std::int64_t timestamp) {
            if (timestamp <= m_LastDelivered) return FlashState::Unknown;
            auto it = Find(timestamp);
            const auto state = it != m_Results.end() ? it->state : FlashState::Unknown;
            m_LastDelivered = timestamp;
            for (auto& entry : m_Results) if (entry.timestamp <= timestamp) entry.timestamp = 0;
            return state;
        }

    private:
        struct Entry { std::int64_t timestamp = 0; FlashState state = FlashState::Unknown; };
        std::vector<Entry>::iterator Find(std::int64_t timestamp) {
            return std::ranges::find(m_Results, timestamp, &Entry::timestamp);
        }
        std::vector<Entry>::const_iterator Find(std::int64_t timestamp) const {
            return std::ranges::find(m_Results, timestamp, &Entry::timestamp);
        }
        std::int64_t m_LastDelivered = 0;
        std::vector<Entry> m_Results;
    };
}
