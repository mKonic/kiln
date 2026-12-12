#include "kiln/media/Ssa.h"

#include "kiln/media/internal/SubtitleText.h"

#include <regex>
#include <stdexcept>

namespace kiln::media {

    namespace {
        constexpr std::string_view kFormatLinePrefix = "Format:", kStyleLinePrefix = "Style:", kDialogueLinePrefix = "Dialogue:";
        constexpr float kDefaultMargin = 0.05f;

        std::string AsciiLower(std::string_view s) {
            std::string out(s);
            for (char& c : out) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
            return out;
        }
        bool EqualsIgnoreCase(std::string_view a, std::string_view b) { return AsciiLower(a) == AsciiLower(b); }

        // TextUtils.split(text, ","): String.split with limit -1, but nothing for an empty text.
        std::vector<std::string> TextUtilsSplit(std::string_view s) {
            if (s.empty()) return {};
            return detail::SplitAll(s, ',');
        }
        // String.split(",", limit) with limit > 0: at most `limit` parts, the last one the rest.
        std::vector<std::string> SplitLimit(std::string_view s, int limit) {
            std::vector<std::string> parts;
            std::size_t from = 0;
            while (int(parts.size()) < limit - 1) {
                const std::size_t at = s.find(',', from);
                if (at == std::string_view::npos) break;
                parts.emplace_back(s.substr(from, at - from));
                from = at + 1;
            }
            parts.emplace_back(s.substr(from));
            return parts;
        }

        bool IsValidAlignment(int a) { return a >= 1 && a <= 9; }
        int ParseAlignment(std::string_view s) {
            try {
                const int a = detail::JavaParseInt(JavaTrim(s));
                if (IsValidAlignment(a)) return a;
            } catch (const std::invalid_argument&) {
            }
            return SsaStyle::kAlignmentUnknown;
        }
        int ParseBorderStyle(std::string_view s) {
            try {
                const int b = detail::JavaParseInt(JavaTrim(s));
                if (b == SsaStyle::kBorderStyleOutline || b == SsaStyle::kBorderStyleBox) return b;
            } catch (const std::invalid_argument&) {
            }
            return SsaStyle::kBorderStyleUnknown;
        }
        float ParseFontSize(std::string_view s) {
            try {
                return detail::JavaParseFloat(s);
            } catch (const std::invalid_argument&) {
                return Cue::kDimenUnset;
            }
        }
        bool ParseBooleanValue(std::string_view s) {
            try {
                const int v = detail::JavaParseInt(s);
                return v == 1 || v == -1;
            } catch (const std::invalid_argument&) {
                return false;
            }
        }

        // SsaStyle.Format: which column of a Style line holds what.
        struct StyleFormat {
            int name = -1, alignment = -1, primaryColor = -1, outlineColor = -1, fontSize = -1, bold = -1, italic = -1, underline = -1,
                strikeout = -1, borderStyle = -1, length = 0;
        };
        std::optional<StyleFormat> StyleFormatFromLine(std::string_view line) {
            StyleFormat f;
            const auto keys = TextUtilsSplit(line.substr(kFormatLinePrefix.size()));
            for (int i = 0; i < int(keys.size()); ++i) {
                const std::string key = AsciiLower(JavaTrim(keys[std::size_t(i)]));
                if (key == "name") f.name = i;
                else if (key == "alignment") f.alignment = i;
                else if (key == "primarycolour") f.primaryColor = i;
                else if (key == "outlinecolour") f.outlineColor = i;
                else if (key == "fontsize") f.fontSize = i;
                else if (key == "bold") f.bold = i;
                else if (key == "italic") f.italic = i;
                else if (key == "underline") f.underline = i;
                else if (key == "strikeout") f.strikeout = i;
                else if (key == "borderstyle") f.borderStyle = i;
            }
            f.length = int(keys.size());
            if (f.name == -1) return std::nullopt;
            return f;
        }
        std::optional<SsaStyle> StyleFromLine(std::string_view line, const StyleFormat& f) {
            const auto values = TextUtilsSplit(line.substr(kStyleLinePrefix.size()));
            if (int(values.size()) != f.length) return std::nullopt;   // malformed: skipped
            auto at = [&](int i) { return JavaTrim(values[std::size_t(i)]); };
            SsaStyle s;
            s.name = std::string(at(f.name));
            if (f.alignment != -1) s.alignment = ParseAlignment(at(f.alignment));
            if (f.primaryColor != -1) s.primaryColor = SsaStyle::ParseColor(at(f.primaryColor));
            if (f.outlineColor != -1) s.outlineColor = SsaStyle::ParseColor(at(f.outlineColor));
            if (f.fontSize != -1) s.fontSize = ParseFontSize(at(f.fontSize));
            s.bold = f.bold != -1 && ParseBooleanValue(at(f.bold));
            s.italic = f.italic != -1 && ParseBooleanValue(at(f.italic));
            s.underline = f.underline != -1 && ParseBooleanValue(at(f.underline));
            s.strikeout = f.strikeout != -1 && ParseBooleanValue(at(f.strikeout));
            if (f.borderStyle != -1) s.borderStyle = ParseBorderStyle(at(f.borderStyle));
            return s;
        }

        std::optional<SsaParser::DialogueFormat> DialogueFormatFromLine(std::string_view line) {
            if (!line.starts_with(kFormatLinePrefix)) throw std::invalid_argument("not a Format line");
            SsaParser::DialogueFormat f;
            const auto keys = TextUtilsSplit(line.substr(kFormatLinePrefix.size()));
            for (int i = 0; i < int(keys.size()); ++i) {
                const std::string key = AsciiLower(JavaTrim(keys[std::size_t(i)]));
                if (key == "layer") f.layerIndex = i;
                else if (key == "start") f.startTimeIndex = i;
                else if (key == "end") f.endTimeIndex = i;
                else if (key == "style") f.styleIndex = i;
                else if (key == "text") f.textIndex = i;
            }
            f.length = int(keys.size());
            if (f.startTimeIndex == -1 || f.endTimeIndex == -1 || f.textIndex == -1) return std::nullopt;
            return f;
        }

        // SsaStyle.Overrides: the {\an} alignment and the {\pos} / {\move} position in braces.
        const std::regex& BracesPattern() { static const std::regex r(R"(\{([^}]*)\})"); return r; }
        const std::regex& PositionPattern() {
            static const std::regex r(R"(\\pos\((\s*\d+(?:\.\d+)?\s*),(\s*\d+(?:\.\d+)?\s*)\))");
            return r;
        }
        const std::regex& MovePattern() {
            static const std::regex r(
                R"(\\move\(\s*\d+(?:\.\d+)?\s*,\s*\d+(?:\.\d+)?\s*,(\s*\d+(?:\.\d+)?\s*),(\s*\d+(?:\.\d+)?\s*)(?:,\s*\d+(?:\.\d+)?\s*,\s*\d+(?:\.\d+)?\s*)?\))");
            return r;
        }
        const std::regex& AlignmentOverridePattern() { static const std::regex r(R"(\\an(\d+))"); return r; }
        struct Overrides {
            int alignment = SsaStyle::kAlignmentUnknown;
            std::optional<std::pair<float, float>> position;
        };
        Overrides ParseOverrides(const std::string& text) {
            Overrides o;
            for (auto it = std::sregex_iterator(text.begin(), text.end(), BracesPattern()); it != std::sregex_iterator(); ++it) {
                const std::string braces = (*it)[1].str();
                std::smatch pos, move;
                const bool hasPosition = std::regex_search(braces, pos, PositionPattern());
                const bool hasMove = std::regex_search(braces, move, MovePattern());
                try {
                    if (hasPosition) o.position = std::pair{ detail::JavaParseFloat(pos[1].str()), detail::JavaParseFloat(pos[2].str()) };
                    else if (hasMove) o.position = std::pair{ detail::JavaParseFloat(move[1].str()), detail::JavaParseFloat(move[2].str()) };
                } catch (const std::exception&) {
                }
                std::smatch an;
                if (std::regex_search(braces, an, AlignmentOverridePattern())) {
                    const int a = ParseAlignment(an[1].str());
                    if (a != SsaStyle::kAlignmentUnknown) o.alignment = a;
                }
            }
            return o;
        }
        std::string ReplaceAll(std::string s, std::string_view from, std::string_view to) {
            for (std::size_t at = 0; (at = s.find(from, at)) != std::string::npos; at += to.size()) s.replace(at, from.size(), to);
            return s;
        }

        // SSA_TIMECODE_PATTERN; a timecode without hours fails as Long.parseLong(null) does.
        std::int64_t ParseTimecodeUs(std::string_view timeString) {
            static const std::regex r(R"((?:(\d+):)?(\d+):(\d+)[:.](\d+))");
            const std::string t(JavaTrim(timeString));
            std::smatch m;
            if (!std::regex_match(t, m, r)) return kTimeUnset;
            if (!m[1].matched) throw std::invalid_argument("SSA timecode without hours");
            std::int64_t us = detail::JavaParseLong(m[1].str()) * 60 * 60 * 1000000;
            us += detail::JavaParseLong(m[2].str()) * 60 * 1000000;
            us += detail::JavaParseLong(m[3].str()) * 1000000;
            us += detail::JavaParseLong(m[4].str()) * 10000;   // hundredths of a second
            return us;
        }

        std::optional<Cue::Alignment> ToTextAlignment(int a) {
            switch (a) {
                case 1: case 4: case 7: return Cue::Alignment::Normal;
                case 2: case 5: case 8: return Cue::Alignment::Center;
                case 3: case 6: case 9: return Cue::Alignment::Opposite;
                default: return std::nullopt;
            }
        }
        int ToLineAnchor(int a) {
            switch (a) {
                case 1: case 2: case 3: return Cue::kAnchorTypeEnd;
                case 4: case 5: case 6: return Cue::kAnchorTypeMiddle;
                case 7: case 8: case 9: return Cue::kAnchorTypeStart;
                default: return Cue::kTypeUnset;
            }
        }
        int ToPositionAnchor(int a) {
            switch (a) {
                case 1: case 4: case 7: return Cue::kAnchorTypeStart;
                case 2: case 5: case 8: return Cue::kAnchorTypeMiddle;
                case 3: case 6: case 9: return Cue::kAnchorTypeEnd;
                default: return Cue::kTypeUnset;
            }
        }
        float DefaultLineOrPosition(int anchor) {
            switch (anchor) {
                case Cue::kAnchorTypeStart: return kDefaultMargin;
                case Cue::kAnchorTypeMiddle: return 0.5f;
                case Cue::kAnchorTypeEnd: return 1.0f - kDefaultMargin;
                default: return Cue::kDimenUnset;
            }
        }

        Cue CreateCue(const std::string& text, int layer, const SsaStyle* style, const Overrides& overrides, float screenWidth, float screenHeight) {
            detail::Spannable spannable{ detail::Utf8To16(text), {} };
            const int length = spannable.Length();
            Cue cue;
            cue.zIndex = layer;
            if (style) {
                using Kind = detail::Span::Kind;
                if (style->primaryColor) spannable.SetSpan({ .kind = Kind::Foreground, .color = *style->primaryColor }, 0, length);
                if (style->borderStyle == SsaStyle::kBorderStyleBox && style->outlineColor)
                    spannable.SetSpan({ .kind = Kind::Background, .color = *style->outlineColor }, 0, length);
                if (style->fontSize != Cue::kDimenUnset && screenHeight != Cue::kDimenUnset) {
                    cue.textSize = style->fontSize / screenHeight;
                    cue.textSizeType = Cue::kTextSizeTypeFractionalIgnorePadding;
                }
                if (style->bold || style->italic)
                    spannable.SetSpan({ .kind = Kind::Style,
                                        .style = (style->bold ? detail::Span::kStyleBold : 0) | (style->italic ? detail::Span::kStyleItalic : 0) },
                                      0, length);
                if (style->underline) spannable.SetSpan({ .kind = Kind::Underline }, 0, length);
                if (style->strikeout) spannable.SetSpan({ .kind = Kind::Strikethrough }, 0, length);
            }
            cue.text = detail::ToAnnotatedString(spannable);
            const int alignment = overrides.alignment != SsaStyle::kAlignmentUnknown ? overrides.alignment
                                  : style                                         ? style->alignment
                                                                                  : SsaStyle::kAlignmentUnknown;
            cue.textAlignment = ToTextAlignment(alignment);
            cue.positionAnchor = ToPositionAnchor(alignment);
            cue.lineAnchor = ToLineAnchor(alignment);
            cue.lineType = Cue::kLineTypeFraction;
            if (overrides.position && screenHeight != Cue::kDimenUnset && screenWidth != Cue::kDimenUnset) {
                cue.position = overrides.position->first / screenWidth;
                cue.line = overrides.position->second / screenHeight;
            } else {
                cue.position = DefaultLineOrPosition(cue.positionAnchor);
                cue.line = DefaultLineOrPosition(cue.lineAnchor);
            }
            return cue;
        }

        // addCuePlacerholderByTime: the index of timeUs in the sorted times, inserting it (with a
        // copy of the cues before it) when new.
        std::size_t AddCuePlaceholderByTime(std::int64_t timeUs, std::vector<std::int64_t>& times, std::vector<std::vector<Cue>>& cues) {
            std::size_t insertion = 0;
            for (std::size_t i = times.size(); i-- > 0;) {
                if (times[i] == timeUs) return i;
                if (times[i] < timeUs) { insertion = i + 1; break; }
            }
            times.insert(times.begin() + std::ptrdiff_t(insertion), timeUs);
            std::vector<Cue> copy = insertion == 0 ? std::vector<Cue>{} : cues[insertion - 1];
            cues.insert(cues.begin() + std::ptrdiff_t(insertion), std::move(copy));
            return insertion;
        }

        // The section loops' condition: the line just read counts only if the next line does not
        // start a section (it is read but not used otherwise, as upstream does).
        bool NextStartsSection(const SubtitleLineReader& reader) {
            std::string next;
            return reader.PeekLine(next) && !next.empty() && next[0] == '[';
        }
    }

    std::optional<std::uint32_t> SsaStyle::ParseColor(std::string_view expr) {
        std::int64_t abgr;
        try {
            if (expr.starts_with("&H")) {
                // Long.parseLong(s, 16): an optional sign and hex digits that fit a long.
                std::string_view hex = expr.substr(2);
                bool negative = false;
                if (!hex.empty() && (hex[0] == '-' || hex[0] == '+')) { negative = hex[0] == '-'; hex.remove_prefix(1); }
                if (hex.empty()) return std::nullopt;
                unsigned long long v = 0;
                for (char c : hex) {
                    int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                    if (d < 0) return std::nullopt;
                    v = v * 16 + unsigned(d);
                    if (v > 9223372036854775808ULL) return std::nullopt;
                }
                if (!negative && v > 9223372036854775807ULL) return std::nullopt;
                abgr = negative ? std::int64_t(0 - v) : std::int64_t(v);
            } else {
                abgr = detail::JavaParseLong(expr);
            }
        } catch (const std::invalid_argument&) {
            return std::nullopt;
        }
        if (abgr > 0xFFFFFFFFLL) return std::nullopt;
        const std::uint32_t a = std::uint32_t(((abgr >> 24) & 0xFF) ^ 0xFF);   // alpha is flipped
        const std::uint32_t b = std::uint32_t((abgr >> 16) & 0xFF), g = std::uint32_t((abgr >> 8) & 0xFF), r = std::uint32_t(abgr & 0xFF);
        return (a << 24) | (r << 16) | (g << 8) | b;
    }

    SsaParser::SsaParser(const std::vector<std::vector<std::uint8_t>>& init) {
        if (!init.empty()) {
            m_HaveInitializationData = true;
            const std::string formatLine(init[0].begin(), init[0].end());
            if (!formatLine.starts_with(kFormatLinePrefix)) throw std::invalid_argument("SSA initialization data has no Format line");
            m_DialogueFormatFromInitializationData = DialogueFormatFromLine(formatLine);
            if (!m_DialogueFormatFromInitializationData) throw std::invalid_argument("SSA Format line lacks Start, End or Text");
            if (init.size() < 2) throw std::invalid_argument("SSA initialization data has no header");
            SubtitleLineReader header(init[1]);
            ParseHeader(header);
        }
    }

    void SsaParser::ParseHeader(SubtitleLineReader& reader) {
        std::string line;
        while (reader.ReadLine(line)) {
            if (EqualsIgnoreCase(line, "[Script Info]")) ParseScriptInfo(reader);
            else if (EqualsIgnoreCase(line, "[V4+ Styles]")) ParseStyles(reader);
            else if (EqualsIgnoreCase(line, "[Events]")) return;   // [V4 Styles] are not supported
        }
    }

    void SsaParser::ParseScriptInfo(SubtitleLineReader& reader) {
        std::string line;
        while (reader.ReadLine(line) && !NextStartsSection(reader)) {
            const auto nameAndValue = detail::SplitAll(line, ':');
            // String.split(":") drops trailing empty strings.
            std::vector<std::string> parts = nameAndValue;
            while (!parts.empty() && parts.back().empty()) parts.pop_back();
            if (parts.size() != 2) continue;
            const std::string name = AsciiLower(JavaTrim(parts[0]));
            try {
                if (name == "playresx") m_ScreenWidth = detail::JavaParseFloat(JavaTrim(parts[1]));
                else if (name == "playresy") m_ScreenHeight = detail::JavaParseFloat(JavaTrim(parts[1]));
            } catch (const std::invalid_argument&) {
            }
        }
    }

    void SsaParser::ParseStyles(SubtitleLineReader& reader) {
        std::map<std::string, SsaStyle> styles;
        std::optional<StyleFormat> format;
        std::string line;
        while (reader.ReadLine(line) && !NextStartsSection(reader)) {
            if (line.starts_with(kFormatLinePrefix)) {
                format = StyleFormatFromLine(line);
            } else if (line.starts_with(kStyleLinePrefix)) {
                if (!format) continue;   // a Style line before the Format line
                if (auto style = StyleFromLine(line, *format)) styles[style->name] = std::move(*style);
            }
        }
        m_Styles = std::move(styles);
    }

    void SsaParser::ParseDialogueLine(const std::string& dialogueLine, const DialogueFormat& format, std::vector<std::vector<Cue>>& cues,
                                      std::vector<std::int64_t>& cueTimesUs) const {
        const auto values = SplitLimit(std::string_view(dialogueLine).substr(kDialogueLinePrefix.size()), format.length);
        if (int(values.size()) != format.length) return;   // fewer columns than the format
        int layer = 0;
        if (format.layerIndex != -1) {
            try {
                layer = detail::JavaParseInt(JavaTrim(values[std::size_t(format.layerIndex)]));
            } catch (const std::invalid_argument&) {
            }
        }
        const std::int64_t startTimeUs = ParseTimecodeUs(values[std::size_t(format.startTimeIndex)]);
        if (startTimeUs == kTimeUnset) return;
        const std::int64_t endTimeUs = ParseTimecodeUs(values[std::size_t(format.endTimeIndex)]);
        if (endTimeUs == kTimeUnset || endTimeUs <= startTimeUs) return;
        const SsaStyle* style = nullptr;
        if (m_Styles && format.styleIndex != -1) {
            auto it = m_Styles->find(std::string(JavaTrim(values[std::size_t(format.styleIndex)])));
            if (it != m_Styles->end()) style = &it->second;
        }
        const std::string& rawText = values[std::size_t(format.textIndex)];
        const Overrides overrides = ParseOverrides(rawText);
        std::string text = std::regex_replace(rawText, BracesPattern(), "");
        text = ReplaceAll(std::move(text), "\\N", "\n");
        text = ReplaceAll(std::move(text), "\\n", "\n");
        text = ReplaceAll(std::move(text), "\\h", " ");
        const Cue cue = CreateCue(text, layer, style, overrides, m_ScreenWidth, m_ScreenHeight);
        const std::size_t startIndex = AddCuePlaceholderByTime(startTimeUs, cueTimesUs, cues);
        const std::size_t endIndex = AddCuePlaceholderByTime(endTimeUs, cueTimesUs, cues);
        for (std::size_t i = startIndex; i < endIndex; ++i) cues[i].push_back(cue);
    }

    void SsaParser::Parse(std::span<const std::uint8_t> data, const SubtitleOutputOptions& options, const kiln::Function<void(CuesWithTiming)>& output) {
        std::vector<std::vector<Cue>> cues;
        std::vector<std::int64_t> startTimesUs;
        SubtitleLineReader reader(data);
        if (!m_HaveInitializationData) ParseHeader(reader);
        std::optional<DialogueFormat> format = m_HaveInitializationData ? m_DialogueFormatFromInitializationData : std::nullopt;
        std::string line;
        while (reader.ReadLine(line)) {
            if (line.starts_with(kFormatLinePrefix)) format = DialogueFormatFromLine(line);
            else if (line.starts_with(kDialogueLinePrefix) && format) ParseDialogueLine(line, *format, cues, startTimesUs);
        }
        std::vector<CuesWithTiming> before;
        const bool keepBefore = options.startTimeUs != kTimeUnset && options.outputAllCues;
        for (std::size_t i = 0; i < cues.size(); ++i) {
            if (cues[i].empty() && i != 0) continue;
            if (i == cues.size() - 1) throw std::logic_error("SSA cues end without an end time");
            const std::int64_t startTimeUs = startTimesUs[i], endTimeUs = startTimesUs[i + 1];
            CuesWithTiming c(cues[i], startTimeUs, endTimeUs - startTimeUs);
            if (options.startTimeUs == kTimeUnset || endTimeUs >= options.startTimeUs) output(std::move(c));
            else if (keepBefore) before.push_back(std::move(c));
        }
        for (auto& c : before) output(std::move(c));
    }

}
