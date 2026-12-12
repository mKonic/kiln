#pragma once

#include "kiln/media/Cue.h"

#include <memory>

namespace kiln::media {

    // Media3's stateful DVB subtitle parser (ETSI EN 300 743). The first initialization
    // block holds the composition and ancillary page IDs, two big-endian bytes each.
    class DvbParser final : public SubtitleParser {
    public:
        static constexpr CueReplacementBehavior kCueReplacementBehavior = CueReplacementBehavior::Replace;
        explicit DvbParser(const std::vector<std::vector<std::uint8_t>>& initializationData);
        ~DvbParser() override;
        CueReplacementBehavior GetCueReplacementBehavior() const override { return kCueReplacementBehavior; }
        void Reset() override;
        void Parse(std::span<const std::uint8_t> data, const SubtitleOutputOptions& options,
                   const kiln::Function<void(CuesWithTiming)>& output) override;

    private:
        struct Service;
        std::unique_ptr<Service> m_Service;
    };

}
