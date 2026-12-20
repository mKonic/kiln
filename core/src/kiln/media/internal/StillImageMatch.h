#pragma once

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace kiln::media::detail {

    // A regular still completes only with its capture result and the JPEG at that
    // exposure timestamp. Camera2 orders sensor timestamps; keep only the newest
    // candidate if the reader delivers before the result. Old images are not FIFO.
    class StillImageMatch {
    public:
        using Bytes = std::vector<std::uint8_t>;

        // A routed physical output may be stamped with either exposure time from the same
        // Camera2 result. Accept no other frame, regardless of the order the callbacks arrive.
        void SetResult(std::int64_t timestamp, std::int64_t alternate = 0) {
            m_Result = timestamp;
            m_Alternate = alternate;
            if (m_Image && !Matches(m_Image->first)) m_Image.reset();
        }

        void AddImage(std::int64_t timestamp, Bytes bytes) {
            if (timestamp <= 0 || (m_Result && !Matches(timestamp)) ||
                (m_Image && m_Image->first >= timestamp)) return;
            m_Image.emplace(timestamp, std::move(bytes));
        }

        std::optional<Bytes> Take() {
            if (!m_Result || !m_Image) return std::nullopt;
            auto image = std::exchange(m_Image, std::nullopt);
            return std::move(image->second);
        }

    private:
        bool Matches(std::int64_t timestamp) const { return m_Result == timestamp || m_Alternate == timestamp; }
        std::optional<std::int64_t> m_Result;
        std::int64_t m_Alternate = 0;
        std::optional<std::pair<std::int64_t, Bytes>> m_Image;
    };

}
