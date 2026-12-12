#pragma once

// TTML subtitles (W3C Timed Text, IMSC, EBU-TT, SMPTE-TT): media3's TtmlParser with its node,
// style, region and render classes. Supported: timing (clock and offset times, frame / tick
// rates), nested p / span / br with styles inline, by id or chained, regions (origin, extent,
// displayAlign, writingMode) in percent or pixels of tts:extent, colours, font family / size /
// weight / style, text decoration, alignment, multiRowAlign, textCombine, shear, rubies, text
// emphasis and images (div backgroundImage over base64 metadata). Cues show per region.

#include "kiln/media/Cue.h"
#include "kiln/media/Webvtt.h"

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kiln::media {

    // Text emphasis shows as kTextEmphasisAnnotation (Webvtt.h) over the text.

    class TtmlParser final : public SubtitleParser {
    public:
        static constexpr CueReplacementBehavior kCueReplacementBehavior = CueReplacementBehavior::Merge;
        CueReplacementBehavior GetCueReplacementBehavior() const override { return kCueReplacementBehavior; }
        // Throws std::logic_error when the XML can't be read (IllegalStateException), and lets a
        // malformed tt parameter or font size through as std::invalid_argument, as upstream.
        void Parse(std::span<const std::uint8_t> data, const SubtitleOutputOptions& options,
                   const kiln::Function<void(CuesWithTiming)>& output) override;
    };

    // The parser's pieces (visible for tests, as in media3).
    namespace ttml {

        // TextEmphasis: tts:textEmphasis parsed.
        struct TextEmphasis {
            static constexpr int kMarkShapeAuto = -1, kMarkShapeNone = 0, kMarkShapeCircle = 1, kMarkShapeDot = 2, kMarkShapeSesame = 3;
            static constexpr int kMarkFillUnknown = 0, kMarkFillFilled = 1, kMarkFillOpen = 2;
            static constexpr int kPositionOutside = -2;   // else kTextAnnotationPosition*
            int markShape = kMarkShapeAuto, markFill = kMarkFillUnknown, position = 0;
            static std::optional<TextEmphasis> Parse(std::optional<std::string_view> value);
            bool operator==(const TextEmphasis&) const = default;
        };

        // TtmlStyle: shared and mutated in place by chaining, as upstream's objects are.
        class TtmlStyle {
        public:
            static constexpr int kUnspecified = -1;
            static constexpr float kUnspecifiedShear = 3.40282347e+38f;   // Float.MAX_VALUE
            static constexpr int kStyleNormal = 0, kStyleBold = 1, kStyleItalic = 2, kStyleBoldItalic = 3;
            static constexpr int kFontSizeUnitPixel = 1, kFontSizeUnitEm = 2, kFontSizeUnitPercent = 3;
            static constexpr int kRubyTypeContainer = 1, kRubyTypeBase = 2, kRubyTypeText = 3, kRubyTypeDelimiter = 4;

            int GetStyle() const;
            bool IsLinethrough() const { return m_Linethrough == 1; }
            TtmlStyle& SetLinethrough(bool v) { m_Linethrough = v ? 1 : 0; return *this; }
            bool IsUnderline() const { return m_Underline == 1; }
            TtmlStyle& SetUnderline(bool v) { m_Underline = v ? 1 : 0; return *this; }
            TtmlStyle& SetBold(bool v) { m_Bold = v ? 1 : 0; return *this; }
            TtmlStyle& SetItalic(bool v) { m_Italic = v ? 1 : 0; return *this; }
            const std::optional<std::string>& GetFontFamily() const { return m_FontFamily; }
            TtmlStyle& SetFontFamily(std::optional<std::string> v) { m_FontFamily = std::move(v); return *this; }
            std::uint32_t GetFontColor() const;   // throws std::logic_error when unset
            TtmlStyle& SetFontColor(std::uint32_t c) { m_FontColor = c; m_HasFontColor = true; return *this; }
            bool HasFontColor() const { return m_HasFontColor; }
            std::uint32_t GetBackgroundColor() const;
            TtmlStyle& SetBackgroundColor(std::uint32_t c) { m_BackgroundColor = c; m_HasBackgroundColor = true; return *this; }
            bool HasBackgroundColor() const { return m_HasBackgroundColor; }
            TtmlStyle& SetShearPercentage(float v) { m_Shear = v; return *this; }
            float GetShearPercentage() const { return m_Shear; }
            // chain: the ancestor's values where this has none, background and ruby type included;
            // inherit: the same without those two.
            TtmlStyle& Chain(const TtmlStyle* ancestor) { return Inherit(ancestor, true); }
            TtmlStyle& Inherit(const TtmlStyle* ancestor) { return Inherit(ancestor, false); }
            TtmlStyle& SetId(std::optional<std::string> id) { m_Id = std::move(id); return *this; }
            const std::optional<std::string>& GetId() const { return m_Id; }
            TtmlStyle& SetRubyType(int v) { m_RubyType = v; return *this; }
            int GetRubyType() const { return m_RubyType; }
            TtmlStyle& SetRubyPosition(int v) { m_RubyPosition = v; return *this; }
            int GetRubyPosition() const { return m_RubyPosition; }
            const std::optional<Cue::Alignment>& GetTextAlign() const { return m_TextAlign; }
            TtmlStyle& SetTextAlign(std::optional<Cue::Alignment> v) { m_TextAlign = v; return *this; }
            const std::optional<Cue::Alignment>& GetMultiRowAlign() const { return m_MultiRowAlign; }
            TtmlStyle& SetMultiRowAlign(std::optional<Cue::Alignment> v) { m_MultiRowAlign = v; return *this; }
            bool GetTextCombine() const { return m_TextCombine == 1; }
            TtmlStyle& SetTextCombine(bool v) { m_TextCombine = v ? 1 : 0; return *this; }
            const std::optional<TextEmphasis>& GetTextEmphasis() const { return m_TextEmphasis; }
            TtmlStyle& SetTextEmphasis(std::optional<TextEmphasis> v) { m_TextEmphasis = v; return *this; }
            TtmlStyle& SetFontSize(float v) { m_FontSize = v; return *this; }
            float GetFontSize() const { return m_FontSize; }
            TtmlStyle& SetFontSizeUnit(int v) { m_FontSizeUnit = v; return *this; }
            int GetFontSizeUnit() const { return m_FontSizeUnit; }
            TtmlStyle& SetOrigin(std::optional<std::string> v) { m_Origin = std::move(v); return *this; }
            const std::optional<std::string>& GetOrigin() const { return m_Origin; }
            TtmlStyle& SetExtent(std::optional<std::string> v) { m_Extent = std::move(v); return *this; }
            const std::optional<std::string>& GetExtent() const { return m_Extent; }
            TtmlStyle& SetDisplayAlign(std::optional<std::string> v) { m_DisplayAlign = std::move(v); return *this; }
            const std::optional<std::string>& GetDisplayAlign() const { return m_DisplayAlign; }

        private:
            TtmlStyle& Inherit(const TtmlStyle* ancestor, bool chaining);
            std::optional<std::string> m_FontFamily;
            std::uint32_t m_FontColor = 0;
            bool m_HasFontColor = false;
            std::uint32_t m_BackgroundColor = 0;
            bool m_HasBackgroundColor = false;
            int m_Linethrough = kUnspecified, m_Underline = kUnspecified, m_Bold = kUnspecified, m_Italic = kUnspecified;
            int m_FontSizeUnit = kUnspecified;
            float m_FontSize = 0;
            std::optional<std::string> m_Id;
            int m_RubyType = kUnspecified;
            int m_RubyPosition = -1;   // kTextAnnotationPositionUnknown
            std::optional<Cue::Alignment> m_TextAlign, m_MultiRowAlign;
            int m_TextCombine = kUnspecified;
            std::optional<TextEmphasis> m_TextEmphasis;
            float m_Shear = kUnspecifiedShear;
            std::optional<std::string> m_Origin, m_Extent, m_DisplayAlign;
        };
        using StylePtr = std::shared_ptr<TtmlStyle>;
        using StyleMap = std::map<std::string, StylePtr>;

        // TtmlRenderUtil.resolveStyle: the node's own style chained with its referenced ones
        // (mutating it, as upstream), or the referenced ones.
        StylePtr ResolveStyle(const StylePtr& style, const std::optional<std::vector<std::string>>& styleIds, const StyleMap& globalStyles);
        // applyTextElementSpacePolicy: line breaks and runs of white space as single spaces.
        std::string ApplyTextElementSpacePolicy(std::string_view in);
        // ColorParser.parseTtmlColor: #RRGGBB, #RRGGBBAA, rgb(), rgba() with an integer alpha,
        // or a colour name; throws std::invalid_argument.
        std::uint32_t ParseTtmlColor(std::string_view expression);
    }

}
