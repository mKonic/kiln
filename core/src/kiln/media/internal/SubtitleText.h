#pragma once

// What media3's subtitle parsers share from the platform: Android's SpannableStringBuilder with
// the spans they set (positions in UTF-16 units, as Java's), drawn into an AnnotatedString as
// Android draws them, and Java's number parsing as they rely on it. Internal to kiln's parsers.

#include "kiln/media/Webvtt.h"
#include "kiln/text/AnnotatedString.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace kiln::media::detail {

    // Long.parseLong / Integer.parseInt: an optional sign and decimal digits (std::invalid_argument
    // for NumberFormatException).
    std::int64_t JavaParseLong(std::string_view s, std::int64_t min = INT64_MIN, std::int64_t max = INT64_MAX);
    int JavaParseInt(std::string_view s);
    // Float.parseFloat: trimmed; a signed decimal with an optional exponent and f / d suffix, NaN
    // or Infinity.
    float JavaParseFloat(std::string_view raw);
    // ColorParser.parseColorInternal: #RRGGBB, #RRGGBBAA, rgb(), rgba() (alpha 0 to 1 when
    // alphaHasFloatFormat, CSS; else 0 to 255, TTML) or a colour name; std::invalid_argument.
    std::uint32_t ParseColorInternal(std::string_view expression, bool alphaHasFloatFormat);
    // Util.split(value, regex) for a one-character separator: String.split with limit -1.
    std::vector<std::string> SplitAll(std::string_view s, char sep);

    // SpannableStringBuilder with the spans media3 sets (UTF-16, so positions are Java's).
    struct Span {
        enum class Kind { Style, Underline, Strikethrough, Foreground, Background, Typeface, AbsoluteSize, RelativeSize, TextCombine, Ruby, Voice,
                              TextEmphasis, DeleteText };
        Kind kind;
        int start = 0, end = 0;
        static constexpr int kStyleBold = 1, kStyleItalic = 2;   // Typeface.BOLD, ITALIC
        int style = 0;                 // Style: kStyleBold | kStyleItalic
        std::uint32_t color = 0;
        float size = 0;                // AbsoluteSize (px, dip), RelativeSize
        std::string value;             // Typeface family, ruby text, voice
        int position = kTextAnnotationPositionUnknown;   // Ruby, TextEmphasis
        int markShape = 0, markFill = 0;                  // TextEmphasis (TextEmphasisSpan's constants)
    };
    struct Spannable {
        std::u16string text;
        std::vector<Span> spans;
        int Length() const { return int(text.size()); }
        void Append(const Spannable& tail) {
            const int offset = Length();
            text += tail.text;
            for (const auto& span : tail.spans) SetSpan(span, span.start + offset, span.end + offset);
        }
        void SetSpan(Span s, int start, int end) {
            s.start = start;
            s.end = end;
            spans.push_back(std::move(s));
        }
        // SpanUtil.addOrReplaceSpan: spans of the same kind on exactly this range go first.
        void AddOrReplaceSpan(Span s, int start, int end) {
            std::erase_if(spans, [&](const Span& o) { return o.kind == s.kind && o.start == start && o.end == end; });
            SetSpan(std::move(s), start, end);
        }
        // delete(start, end): spans after it move back, those inside shrink to it.
        void Delete(int start, int end) {
            const int n = end - start;
            text.erase(std::size_t(start), std::size_t(n));
            auto adjust = [&](int p) { return p <= start ? p : p >= end ? p - n : start; };
            for (Span& s : spans) {
                s.start = adjust(s.start);
                s.end = adjust(s.end);
            }
        }
    };

    // The spans as an AnnotatedString, drawn as Android draws them.
    text::AnnotatedString ToAnnotatedString(const Spannable& s);

}
