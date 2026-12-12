#pragma once

#include "kiln/media/Cue.h"

namespace kiln::media {

    // Media3's Presentation Graphics (Blu-ray) sample parser. A sample contains zlib-compressed
    // or plain palette, picture and placement segments, with the timing supplied by the container.
    class PgsParser final : public SubtitleParser {
    public:
        static constexpr CueReplacementBehavior kCueReplacementBehavior = CueReplacementBehavior::Replace;
        CueReplacementBehavior GetCueReplacementBehavior() const override { return kCueReplacementBehavior; }
        void Parse(std::span<const std::uint8_t> data, const SubtitleOutputOptions& options,
                   const kiln::Function<void(CuesWithTiming)>& output) override;
    };

}
