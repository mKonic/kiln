#pragma once

// SubStation Alpha (.ssa / .ass) subtitles: media3's SsaParser, SsaStyle and SsaDialogueFormat.
// [Script Info] gives the script's resolution (PlayResX / PlayResY), [V4+ Styles] the named
// styles (colours, size, bold / italic / underline / strikeout, alignment, box border), and
// [Events] the Dialogue lines in the order its Format line names. A dialogue's {\an1}..{\an9}
// overrides its alignment and {\pos(x,y)} or {\move(x1,y1,x2,y2)} its position; other override
// tags are dropped. Overlapping dialogues show together; times are in hundredths of a second.

#include "kiln/media/Cue.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kiln::media {

    // SsaStyle: a [V4+ Styles] line.
    struct SsaStyle {
        // SsaAlignment: numpad positions, 1 (bottom left) to 9 (top right).
        static constexpr int kAlignmentUnknown = -1;
        static constexpr int kBorderStyleUnknown = -1, kBorderStyleOutline = 1, kBorderStyleBox = 3;
        std::string name;
        int alignment = kAlignmentUnknown;
        std::optional<std::uint32_t> primaryColor, outlineColor;   // ARGB
        float fontSize = Cue::kDimenUnset;
        bool bold = false, italic = false, underline = false, strikeout = false;
        int borderStyle = kBorderStyleUnknown;
        // An "&HAABBGGRR" (alpha flipped) or decimal colour as ARGB, nullopt when malformed.
        static std::optional<std::uint32_t> ParseColor(std::string_view ssaColorExpression);
    };

    class SsaParser final : public SubtitleParser {
    public:
        static constexpr CueReplacementBehavior kCueReplacementBehavior = CueReplacementBehavior::Merge;
        // initializationData (Matroska's codec private data): the dialogue Format line, then the
        // header ([Script Info], styles). Empty: the file carries its own header.
        explicit SsaParser(const std::vector<std::vector<std::uint8_t>>& initializationData = {});
        CueReplacementBehavior GetCueReplacementBehavior() const override { return kCueReplacementBehavior; }
        void Parse(std::span<const std::uint8_t> data, const SubtitleOutputOptions& options,
                   const kiln::Function<void(CuesWithTiming)>& output) override;

        struct DialogueFormat {
            int layerIndex = -1, startTimeIndex = -1, endTimeIndex = -1, styleIndex = -1, textIndex = -1, length = 0;
        };

    private:
        void ParseHeader(SubtitleLineReader& reader);
        void ParseScriptInfo(SubtitleLineReader& reader);
        void ParseStyles(SubtitleLineReader& reader);
        void ParseDialogueLine(const std::string& line, const DialogueFormat& format, std::vector<std::vector<Cue>>& cues,
                               std::vector<std::int64_t>& cueTimesUs) const;

        bool m_HaveInitializationData = false;
        std::optional<DialogueFormat> m_DialogueFormatFromInitializationData;
        std::optional<std::map<std::string, SsaStyle>> m_Styles;
        float m_ScreenWidth = Cue::kDimenUnset, m_ScreenHeight = Cue::kDimenUnset;
    };

}
