#pragma once

// 3GPP timed text (tx3g, the MP4 subtitle track format): media3's Tx3gParser. A sample is a
// 16-bit text length, the text (UTF-8, or UTF-16 after a byte order mark), then boxes: styl
// (bold / italic / underline and colour over character ranges) and tbox (vertical placement,
// when the sample description allows it). The sample description (initialization data, 48 or
// 53 bytes) gives the defaults: font face, colour, serif or sans-serif, placement.

#include "kiln/media/Cue.h"

#include <cstdint>
#include <vector>

namespace kiln::media {

    class Tx3gParser final : public SubtitleParser {
    public:
        static constexpr CueReplacementBehavior kCueReplacementBehavior = CueReplacementBehavior::Replace;
        // initializationData: the track's sample description entries (Format.initializationData).
        explicit Tx3gParser(const std::vector<std::vector<std::uint8_t>>& initializationData = {});
        CueReplacementBehavior GetCueReplacementBehavior() const override { return kCueReplacementBehavior; }
        // Every sample gives one CuesWithTiming with unset times (the container times it): one
        // cue, or none for an empty sample.
        void Parse(std::span<const std::uint8_t> data, const SubtitleOutputOptions& options,
                   const kiln::Function<void(CuesWithTiming)>& output) override;

    private:
        bool m_CustomVerticalPlacement = false;
        int m_DefaultFontFace = 0;
        std::uint32_t m_DefaultColorRgba = 0xFFFFFFFFu;
        bool m_DefaultSerif = false;
        float m_DefaultVerticalPlacement = 0.85f;
        int m_CalculatedVideoTrackHeight = -1;
    };

}
