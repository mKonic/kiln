#include "kiln/media/internal/SubtitleText.h"

#include "kiln/media/Cue.h"
#include "kiln/text/TextStyle.h"

#include <climits>
#include <cmath>
#include <cstdlib>
#include <stdexcept>

namespace kiln::media::detail {

    // Long.parseLong / Integer.parseInt: an optional sign and decimal digits.
    std::int64_t JavaParseLong(std::string_view s, std::int64_t min, std::int64_t max) {
        std::size_t i = 0;
        bool negative = false;
        if (!s.empty() && (s[0] == '-' || s[0] == '+')) { negative = s[0] == '-'; i = 1; }
        if (i == s.size()) throw std::invalid_argument("not a number");
        unsigned long long v = 0;
        for (; i < s.size(); ++i) {
            if (s[i] < '0' || s[i] > '9') throw std::invalid_argument("not a number");
            v = v * 10 + unsigned(s[i] - '0');
            if (v > 9223372036854775808ULL) throw std::invalid_argument("out of range");
        }
        const long double value = negative ? -static_cast<long double>(v) : static_cast<long double>(v);
        if (value < static_cast<long double>(min) || value > static_cast<long double>(max)) throw std::invalid_argument("out of range");
        return negative ? static_cast<std::int64_t>(0 - v) : static_cast<std::int64_t>(v);
    }
    int JavaParseInt(std::string_view s) { return int(JavaParseLong(s, INT32_MIN, INT32_MAX)); }

    // Float.parseFloat: trimmed; a signed decimal with an optional exponent and f / d suffix,
    // NaN or Infinity.
    float JavaParseFloat(std::string_view raw) {
        const std::string_view s = JavaTrim(raw);
        std::size_t i = 0;
        if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
        const std::string_view body = s.substr(i);
        if (body == "NaN") return NAN;
        if (body == "Infinity") return s[0] == '-' ? -INFINITY : INFINITY;
        std::size_t digits = 0;
        std::size_t j = i;
        while (j < s.size() && s[j] >= '0' && s[j] <= '9') { ++j; ++digits; }
        if (j < s.size() && s[j] == '.') {
            ++j;
            while (j < s.size() && s[j] >= '0' && s[j] <= '9') { ++j; ++digits; }
        }
        if (digits == 0) throw std::invalid_argument("not a float");
        if (j < s.size() && (s[j] == 'e' || s[j] == 'E')) {
            ++j;
            if (j < s.size() && (s[j] == '+' || s[j] == '-')) ++j;
            std::size_t e = 0;
            while (j < s.size() && s[j] >= '0' && s[j] <= '9') { ++j; ++e; }
            if (e == 0) throw std::invalid_argument("not a float");
        }
        const std::size_t numberEnd = j;
        if (j < s.size() && (s[j] == 'f' || s[j] == 'F' || s[j] == 'd' || s[j] == 'D')) ++j;
        if (j != s.size()) throw std::invalid_argument("not a float");
        return std::strtof(std::string(s.substr(0, numberEnd)).c_str(), nullptr);
    }

    // Util.split(value, regex) for a one-character separator: String.split with limit -1.
    std::vector<std::string> SplitAll(std::string_view s, char sep) {
        std::vector<std::string> parts;
        std::size_t from = 0;
        for (;;) {
            const std::size_t at = s.find(sep, from);
            if (at == std::string_view::npos) { parts.emplace_back(s.substr(from)); break; }
            parts.emplace_back(s.substr(from, at - from));
            from = at + 1;
        }
        return parts;
    }

    // The spans as an AnnotatedString, drawn as Android draws them.
    text::AnnotatedString ToAnnotatedString(const Spannable& s) {
        text::AnnotatedStringBuilder b;
        b.Append(detail::Utf16To8(s.text));
        std::vector<std::pair<int, int>> underlines, strikes;
        for (const Span& span : s.spans) {
            if (span.start >= span.end) continue;   // emptied (by ruby text moving out)
            text::SpanStyle style;
            switch (span.kind) {
                case Span::Kind::Style:
                    if (span.style & Span::kStyleBold) style.fontWeight = text::FontWeight::Bold();
                    if (span.style & Span::kStyleItalic) style.fontStyle = text::FontStyle::Italic;
                    break;
                case Span::Kind::Underline:
                    style.textDecoration = text::TextDecoration::Underline;
                    underlines.emplace_back(span.start, span.end);
                    break;
                case Span::Kind::Strikethrough:
                    style.textDecoration = text::TextDecoration::LineThrough;
                    strikes.emplace_back(span.start, span.end);
                    break;
                case Span::Kind::Foreground: style.color = ui::Color(span.color); break;
                case Span::Kind::Background: style.background = ui::Color(span.color); break;
                case Span::Kind::Typeface:
                    // TypefaceSpan: the generic names, else an installed family by name.
                    if (span.value == "cursive") style.fontFamily = text::FontFamily::Cursive();
                    else if (span.value == "monospace") style.fontFamily = text::FontFamily::Monospace();
                    else if (span.value == "sans-serif") style.fontFamily = text::FontFamily::SansSerif();
                    else if (span.value == "serif") style.fontFamily = text::FontFamily::Serif();
                    else style.fontFamily = text::FontFamily::Of({ text::Font::Device(span.value) });
                    break;
                case Span::Kind::AbsoluteSize: style.fontSize = text::Sp(span.size); break;
                case Span::Kind::RelativeSize: style.fontSize = text::Em(span.size); break;
                case Span::Kind::TextCombine: b.AddStringAnnotation(kTextCombineUprightAnnotation, "", span.start, span.end); continue;
                case Span::Kind::TextEmphasis: {
                    static const char* const shapes[] = { "none", "circle", "dot", "sesame" };
                    static const char* const fills[] = { "unknown", "filled", "open" };
                    const std::string value = std::string(span.markShape >= 0 && span.markShape <= 3 ? shapes[span.markShape] : "none") + " " +
                                              (span.markFill >= 0 && span.markFill <= 2 ? fills[span.markFill] : "unknown") + " " +
                                              (span.position == kTextAnnotationPositionAfter    ? "after"
                                               : span.position == kTextAnnotationPositionBefore ? "before"
                                                                                                 : "unknown");
                    b.AddStringAnnotation(kTextEmphasisAnnotation, value, span.start, span.end);
                    continue;
                }
                case Span::Kind::DeleteText: continue;   // TTML's marker, removed before this
                case Span::Kind::Voice: b.AddStringAnnotation(kVoiceAnnotation, span.value, span.start, span.end); continue;
                case Span::Kind::Ruby:
                    b.AddStringAnnotation(kRubyAnnotation, span.value, span.start, span.end);
                    b.AddStringAnnotation(kRubyPositionAnnotation, span.position == kTextAnnotationPositionAfter ? "under" : "over", span.start, span.end);
                    continue;
            }
            b.AddStyle(style, span.start, span.end);
        }
        // Android draws an underline and a strikethrough together; a SpanStyle has one.
        for (auto [us, ue] : underlines)
            for (auto [ss, se] : strikes) {
                const int start = std::max(us, ss), end = std::min(ue, se);
                if (start < end) b.AddStyle(text::SpanStyle{ .textDecoration = text::TextDecoration::Both }, start, end);
            }
        return b.ToAnnotatedString();
    }

}
