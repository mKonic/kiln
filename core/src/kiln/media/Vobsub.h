#pragma once

#include "kiln/media/Cue.h"

namespace kiln::media {

    // Media3's VobSub sample parser. The first initialization block is UTF-8 IDX text
    // (video plane and palette); samples contain DVD subpicture (SPU) packets.
    class VobsubParser final : public SubtitleParser {
    public:
        static constexpr CueReplacementBehavior kCueReplacementBehavior = CueReplacementBehavior::Replace;
        explicit VobsubParser(const std::vector<std::vector<std::uint8_t>>& initializationData);
        CueReplacementBehavior GetCueReplacementBehavior() const override { return kCueReplacementBehavior; }
        void Parse(std::span<const std::uint8_t> data, const SubtitleOutputOptions& options,
                   const kiln::Function<void(CuesWithTiming)>& output) override;

    private:
        int m_PlaneWidth = 0, m_PlaneHeight = 0;
        std::vector<std::uint32_t> m_Palette;
    };

}
