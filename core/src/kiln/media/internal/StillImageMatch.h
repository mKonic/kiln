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

        void SetResult(std::int64_t timestamp) {
            m_Result = timestamp;
            if (m_Image && m_Image->first != timestamp) m_Image.reset();
        }

        void AddImage(std::int64_t timestamp, Bytes bytes) {
            if (timestamp <= 0 || (m_Result && *m_Result != timestamp) ||
                (m_Image && m_Image->first >= timestamp)) return;
            m_Image.emplace(timestamp, std::move(bytes));
        }

        std::optional<Bytes> Take() {
            if (!m_Result || !m_Image) return std::nullopt;
            auto image = std::exchange(m_Image, std::nullopt);
            return std::move(image->second);
        }

    private:
        std::optional<std::int64_t> m_Result;
        std::optional<std::pair<std::int64_t, Bytes>> m_Image;
    };

}
