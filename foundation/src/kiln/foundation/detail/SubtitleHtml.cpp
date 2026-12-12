#include "kiln/foundation/detail/SubtitleHtml.h"

#include "kiln/media/Webvtt.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

namespace kiln::foundation::detail {
    namespace {
        using media::CaptionStyle;
        using media::Cue;

        std::string Number(double value, int precision = 2) {
            char buffer[96];
            const auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), std::isfinite(value) ? value : 0.0,
                                                   std::chars_format::fixed, precision);
            return error == std::errc() ? std::string(buffer, end) : "0";
        }
        std::string Percent(float fraction) { return Number(double(fraction) * 100) + "%"; }
        std::string Color(std::uint32_t argb) {
            const auto channel = [&](int bits) { return std::to_string((argb >> bits) & 0xff); };
            return "rgba(" + channel(16) + "," + channel(8) + "," + channel(0) + "," + Number(double(argb >> 24) / 255, 3) + ")";
        }

        std::string Escaped(std::string_view value, bool text) {
            std::string out;
            for (std::size_t i = 0; i < value.size(); ++i) {
                const char c = value[i];
                switch (c) {
                    case '&': out += "&amp;"; break;
                    case '<': out += "&lt;"; break;
                    case '>': out += "&gt;"; break;
                    case '\'': out += "&#39;"; break;
                    case '"': out += "&quot;"; break;
                    case '\r':
                        if (!text) out += "&#13;";
                        else if (i + 1 == value.size() || value[i + 1] != '\n') out += "<br>";
                        break;
                    case '\n': out += text ? "<br>" : "&#10;"; break;
                    default: if (c) out += c; break;
                }
            }
            return out;
        }

        std::string QuotedCss(std::string_view name) {
            // Quote an arbitrary family name without giving it any CSS syntax.
            constexpr char hex[] = "0123456789abcdef";
            std::string out = "\"";
            for (unsigned char c : name) {
                if (c == '"' || c == '\\' || c < 32 || c == 127) {
                    out += '\\';
                    out += hex[c >> 4];
                    out += hex[c & 15];
                    out += ' ';
                } else out += char(c);
            }
            out += '"';
            return out;
        }
        std::string Typeface(const text::FontFamily& family) {
            using Kind = text::FontFamily::Kind;
            switch (family.kind) {
                case Kind::SansSerif: return "sans-serif";
                case Kind::Serif: return "serif";
                case Kind::Monospace: return "monospace";
                case Kind::Cursive: return "cursive";
                case Kind::SystemName: return QuotedCss(family.name);
                case Kind::Fonts:
                    for (const auto& font : family.fonts)
                        if (font.source == text::Font::Source::Device) return QuotedCss(font.path);
                    return {};
                default: return {};
            }
        }
        std::string SpanCss(const text::SpanStyle& style) {
            std::string out;
            if (style.color.Specified()) out += "color:" + Color(style.color.argb) + ";";
            if (style.background.Specified()) out += "background-color:" + Color(style.background.argb) + ";";
            if (style.fontSize.IsSpecified() && std::isfinite(style.fontSize.value) && style.fontSize.value > 0)
                out += "font-size:" + Number(style.fontSize.value) + (style.fontSize.IsEm() ? "em;" : "px;");
            if (style.fontWeight) out += "font-weight:" + std::to_string(std::clamp(style.fontWeight->weight, 1, 1000)) + ";";
            if (style.fontStyle) out += *style.fontStyle == text::FontStyle::Italic ? "font-style:italic;" : "font-style:normal;";
            if (style.fontFamily) {
                auto family = Typeface(*style.fontFamily);
                if (!family.empty()) out += "font-family:" + family + ";";
            }
            if (style.textDecoration) {
                using D = text::TextDecoration;
                out += "text-decoration:";
                if (*style.textDecoration == D::None) out += "none";
                if (text::Contains(*style.textDecoration, D::Underline)) out += "underline ";
                if (text::Contains(*style.textDecoration, D::LineThrough)) out += "line-through";
                out += ';';
            }
            return out;
        }

        std::string EmphasisCss(std::string_view value) {
            const auto token = [&] {
                const auto end = value.find(' ');
                const auto part = value.substr(0, end);
                value = end == std::string_view::npos ? std::string_view{} : value.substr(end + 1);
                return part;
            };
            const auto shape = token(), fill = token(), position = token();
            if (shape != "circle" && shape != "dot" && shape != "sesame" && shape != "none") return {};
            const std::string decoration = (shape != "none" && (fill == "open" || fill == "filled") ? std::string(fill) + " " : "") + std::string(shape);
            const auto side = position == "under" || position == "after" ? "under left" : "over right";
            return "-webkit-text-emphasis-style:" + decoration + ";text-emphasis-style:" + decoration +
                   ";-webkit-text-emphasis-position:" + side + ";text-emphasis-position:" + side + ";display:inline-block;";
        }
        struct Tag {
            std::size_t from, to;
            std::string open, close;
            bool ruby = false;
        };
        std::string TextHtml(const text::AnnotatedString& value) {
            const auto& body = value.Text();
            std::vector<Tag> tags;
            std::map<std::pair<int, int>, std::string_view> rubyPositions;
            for (const auto& a : value.Annotations())
                if (const auto* str = std::get_if<text::StringAnnotation>(&a.item); str && a.tag == media::kRubyPositionAnnotation)
                    rubyPositions[{ a.start, a.end }] = str->value;
            for (const auto& a : value.Annotations()) {
                if (a.start < 0 || a.end > value.Length() || a.start >= a.end) continue;
                std::string css, open, close;
                bool ruby = false;
                if (const auto* span = std::get_if<text::SpanStyle>(&a.item)) css = SpanCss(*span);
                else if (const auto* str = std::get_if<text::StringAnnotation>(&a.item)) {
                    if (a.tag == media::kRubyAnnotation) {
                        const auto position = rubyPositions.find({ a.start, a.end });
                        open = position != rubyPositions.end() && position->second == "under" ?
                            "<ruby style='ruby-position:under;'>" : "<ruby style='ruby-position:over;'>";
                        close = "<rt>" + Escaped(str->value, true) + "</rt></ruby>";
                        ruby = true;
                    } else if (a.tag == media::kTextCombineUprightAnnotation) css = "text-combine-upright:all;";
                    else if (a.tag == media::kTextEmphasisAnnotation) css = EmphasisCss(str->value);
                }
                if (!css.empty()) { open = "<span style='" + Escaped(css, false) + "'>"; close = "</span>"; }
                if (open.empty()) continue;
                auto from = text::Utf16ToUtf8Offset(body, a.start), to = text::Utf16ToUtf8Offset(body, a.end);
                if (from < to) tags.push_back({ from, to, std::move(open), std::move(close), ruby });
            }
            // CSS can overlap where HTML tags cannot. Keep ruby outside style
            // runs, close the changed suffix of the stack, then reopen it.
            using Change = std::pair<std::size_t, bool>;
            std::map<std::size_t, std::vector<Change>> changes;
            for (std::size_t i = 0; i < tags.size(); ++i) {
                changes[tags[i].from].push_back({ i, true });
                changes[tags[i].to].push_back({ i, false });
            }
            auto order = [&](std::size_t i, std::size_t j) { return std::tuple(!tags[i].ruby, i) < std::tuple(!tags[j].ruby, j); };
            std::set<std::size_t, decltype(order)> active(order);
            std::vector<std::size_t> stack;
            std::string out;
            std::size_t prior = 0;
            for (const auto& [at, edits] : changes) {
                out += Escaped(std::string_view(body).substr(prior, at - prior), true);
                prior = at;
                for (auto [i, start] : edits) {
                    if (start) active.insert(i);
                    else active.erase(i);
                }
                auto changed = active.begin();
                std::size_t prefix = 0;
                while (changed != active.end() && prefix < stack.size() && *changed == stack[prefix]) { ++changed; ++prefix; }
                while (stack.size() > prefix) { out += tags[stack.back()].close; stack.pop_back(); }
                for (; changed != active.end(); ++changed) { stack.push_back(*changed); out += tags[*changed].open; }
            }
            out += Escaped(std::string_view(body).substr(prior), true);
            return out;
        }
        const char* Align(std::optional<Cue::Alignment> a) {
            return a == Cue::Alignment::Normal ? "start" : a == Cue::Alignment::Opposite ? "end" : "center";
        }
        int Anchor(int anchor) { return anchor == Cue::kAnchorTypeMiddle ? -50 : anchor == Cue::kAnchorTypeEnd ? -100 : 0; }
        std::string Shadow(const CaptionStyle& style) {
            const auto color = Color(style.edgeColor);
            switch (style.edgeType) {
                case CaptionStyle::kEdgeTypeDepressed: return "-0.05em -0.05em 0.15em " + color;
                case CaptionStyle::kEdgeTypeDropShadow: return "0.1em 0.12em 0.15em " + color;
                case CaptionStyle::kEdgeTypeOutline: return "1px 1px 0 " + color + ",1px -1px 0 " + color + ",-1px 1px 0 " + color + ",-1px -1px 0 " + color;
                case CaptionStyle::kEdgeTypeRaised: return "0.06em 0.08em 0.15em " + color;
                default: return "none";
            }
        }
        bool Set(float n) { return n != Cue::kDimenUnset && std::isfinite(n); }
        std::string CueSize(int type, float size, float density) {
            if (Set(size)) {
                if (type == Cue::kTextSizeTypeAbsolute) return Number(double(size) / density) + "px";
                if (type == Cue::kTextSizeTypeFractional || type == Cue::kTextSizeTypeFractionalIgnorePadding)
                    return Number(double(size) * 100) + "vh";
            }
            return "inherit";
        }
    }

    std::string SubtitleHtml(std::span<const media::Cue> cues, const media::CaptionStyle& style,
                             float textSize, float bottomPadding, float density) {
        if (!(density > 0 && std::isfinite(density))) density = 1;
        std::string html = "<!doctype html><html><head><meta charset='utf-8'>"
                           "<meta name='viewport' content='width=device-width,initial-scale=1,user-scalable=no'>"
                           "<meta http-equiv='Content-Security-Policy' content=\"default-src 'none'; style-src 'unsafe-inline'\">"
                           "<style>html,body{margin:0;overflow:hidden;background:transparent}"
                           "main{position:fixed;inset:0;-webkit-user-select:none;line-height:1.2;white-space:pre-wrap;"
                           "color:" + Color(style.foregroundColor) + ";font-size:" + CueSize(Cue::kTextSizeTypeFractional, textSize, density) +
                           ";text-shadow:" + Shadow(style) + "}.caption{background-color:" + Color(style.backgroundColor) + "}</style></head><body><main>";
        for (std::size_t i = 0; i < cues.size(); ++i) {
            const auto& cue = cues[i];
            if (cue.bitmap || cue.text.Empty()) continue;
            const bool rightToLeft = cue.verticalType == Cue::kVerticalTypeRl;
            const bool vertical = rightToLeft || cue.verticalType == Cue::kVerticalTypeLr;
            const bool fromEnd = Set(cue.line) && cue.lineType == Cue::kLineTypeNumber && cue.line < 0;
            std::string line;
            int lineAnchor = 0;
            if (!Set(cue.line)) { line = Percent(1 - bottomPadding); lineAnchor = -100; }
            else if (cue.lineType == Cue::kLineTypeNumber) line = Number(double(fromEnd ? -cue.line - 1 : cue.line) * 1.2) + "em";
            else { line = Percent(cue.line); lineAnchor = (rightToLeft ? -1 : 1) * Anchor(cue.lineAnchor); }
            const auto posAnchor = Anchor(cue.positionAnchor);
            const char* positionProperty = vertical ? "top:" : "left:";
            const char* lineProperty = vertical ? ((rightToLeft != fromEnd) ? "right:" : "left:") : (fromEnd ? "bottom:" : "top:");
            html += "<div style='position:absolute;z-index:" + std::to_string(i) + ";" + positionProperty +
                    Percent(Set(cue.position) ? cue.position : 0.5f) + ";" + lineProperty + line + ";" +
                    (vertical ? "height:" : "width:") + (Set(cue.size) ? Percent(cue.size) : "fit-content") + ";text-align:" +
                    Align(cue.textAlignment) + ";writing-mode:" + (vertical ? (rightToLeft ? "vertical-rl" : "vertical-lr") : "horizontal-tb") +
                    ";font-size:" + CueSize(cue.textSizeType, cue.textSize, density) + ";background-color:" +
                    Color(cue.windowColorSet ? cue.windowColor : style.windowColor) + ";transform:translate(" +
                    std::to_string(vertical ? lineAnchor : posAnchor) + "%," + std::to_string(vertical ? posAnchor : lineAnchor) + "%)";
            if (std::isfinite(cue.shearDegrees) && cue.shearDegrees != 0)
                html += std::string(vertical ? " skewY(" : " skewX(") + Number(cue.shearDegrees) + "deg)";
            html += ";'><span class='caption'>";
            if (cue.multiRowAlignment) html += std::string("<span style='display:inline-block;text-align:") + Align(cue.multiRowAlignment) + ";'>";
            html += TextHtml(cue.text);
            if (cue.multiRowAlignment) html += "</span>";
            html += "</span></div>";
        }
        return html + "</main></body></html>";
    }
}
