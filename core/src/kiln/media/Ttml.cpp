#include "kiln/media/Ttml.h"

#include "kiln/media/internal/SubtitleText.h"
#include "kiln/media/stream/StreamUtil.h"
#include "kiln/media/stream/Xml.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <regex>
#include <stdexcept>
#include <unordered_map>

namespace kiln::media {

    using stream::XmlPullParser;

    namespace ttml {

        // --- TextEmphasis --------------------------------------------------------------------------

        std::optional<TextEmphasis> TextEmphasis::Parse(std::optional<std::string_view> value) {
            if (!value) return std::nullopt;
            std::string v(JavaTrim(*value));
            for (char& c : v) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
            if (v.empty()) return std::nullopt;
            // TextUtils.split(value, \s+) into a set.
            std::set<std::string> words;
            std::size_t i = 0;
            while (i <= v.size()) {
                std::size_t j = i;
                while (j < v.size() && !(v[j] == ' ' || v[j] == '\t' || v[j] == '\n' || v[j] == '\r' || v[j] == '\f' || v[j] == 0x0B)) ++j;
                words.insert(v.substr(i, j - i));
                if (j >= v.size()) break;
                while (j < v.size() && (v[j] == ' ' || v[j] == '\t' || v[j] == '\n' || v[j] == '\r' || v[j] == '\f' || v[j] == 0x0B)) ++j;
                i = j;
                if (i == v.size()) { words.insert(""); break; }
            }
            // Sets.intersection iterates in the first set's order.
            auto first = [&](std::initializer_list<const char*> order, const char* fallback) -> std::string {
                for (const char* o : order) if (words.contains(o)) return o;
                return fallback ? fallback : "";
            };
            TextEmphasis e;
            const std::string position = first({ "after", "before", "outside" }, "outside");
            e.position = position == "after" ? kTextAnnotationPositionAfter : position == "outside" ? kPositionOutside : kTextAnnotationPositionBefore;
            const std::string single = first({ "auto", "none" }, nullptr);
            if (!single.empty()) {
                e.markShape = single == "none" ? kMarkShapeNone : kMarkShapeAuto;
                e.markFill = kMarkFillUnknown;
                return e;
            }
            const std::string fill = first({ "filled", "open" }, nullptr), shape = first({ "dot", "sesame", "circle" }, nullptr);
            if (fill.empty() && shape.empty()) {
                e.markShape = kMarkShapeAuto;
                e.markFill = kMarkFillUnknown;
                return e;
            }
            e.markFill = fill == "open" ? kMarkFillOpen : kMarkFillFilled;
            e.markShape = shape == "dot" ? kMarkShapeDot : shape == "sesame" ? kMarkShapeSesame : kMarkShapeCircle;
            return e;
        }

        // --- TtmlStyle -----------------------------------------------------------------------------

        int TtmlStyle::GetStyle() const {
            if (m_Bold == kUnspecified && m_Italic == kUnspecified) return kUnspecified;
            return (m_Bold == 1 ? kStyleBold : kStyleNormal) | (m_Italic == 1 ? kStyleItalic : kStyleNormal);
        }
        std::uint32_t TtmlStyle::GetFontColor() const {
            if (!m_HasFontColor) throw std::logic_error("Font color has not been defined.");
            return m_FontColor;
        }
        std::uint32_t TtmlStyle::GetBackgroundColor() const {
            if (!m_HasBackgroundColor) throw std::logic_error("Background color has not been defined.");
            return m_BackgroundColor;
        }
        TtmlStyle& TtmlStyle::Inherit(const TtmlStyle* a, bool chaining) {
            if (!a) return *this;
            if (!m_HasFontColor && a->m_HasFontColor) SetFontColor(a->m_FontColor);
            if (m_Bold == kUnspecified) m_Bold = a->m_Bold;
            if (m_Italic == kUnspecified) m_Italic = a->m_Italic;
            if (!m_FontFamily && a->m_FontFamily) m_FontFamily = a->m_FontFamily;
            if (m_Linethrough == kUnspecified) m_Linethrough = a->m_Linethrough;
            if (m_Underline == kUnspecified) m_Underline = a->m_Underline;
            if (m_RubyPosition == kTextAnnotationPositionUnknown) m_RubyPosition = a->m_RubyPosition;
            if (!m_TextAlign && a->m_TextAlign) m_TextAlign = a->m_TextAlign;
            if (!m_MultiRowAlign && a->m_MultiRowAlign) m_MultiRowAlign = a->m_MultiRowAlign;
            if (m_TextCombine == kUnspecified) m_TextCombine = a->m_TextCombine;
            if (m_FontSizeUnit == kUnspecified) {
                m_FontSizeUnit = a->m_FontSizeUnit;
                m_FontSize = a->m_FontSize;
            }
            if (!m_TextEmphasis) m_TextEmphasis = a->m_TextEmphasis;
            if (m_Shear == kUnspecifiedShear) m_Shear = a->m_Shear;
            if (!m_Origin) m_Origin = a->m_Origin;
            if (!m_Extent) m_Extent = a->m_Extent;
            if (!m_DisplayAlign) m_DisplayAlign = a->m_DisplayAlign;
            if (chaining && !m_HasBackgroundColor && a->m_HasBackgroundColor) SetBackgroundColor(a->m_BackgroundColor);
            if (chaining && m_RubyType == kUnspecified && a->m_RubyType != kUnspecified) m_RubyType = a->m_RubyType;
            return *this;
        }

        std::uint32_t ParseTtmlColor(std::string_view expression) { return detail::ParseColorInternal(expression, false); }

        // --- TtmlRenderUtil ------------------------------------------------------------------------

        StylePtr ResolveStyle(const StylePtr& style, const std::optional<std::vector<std::string>>& ids, const StyleMap& global) {
            auto get = [&](const std::string& id) -> const TtmlStyle* {
                auto it = global.find(id);
                return it == global.end() ? nullptr : it->second.get();
            };
            if (!style) {
                if (!ids) return nullptr;
                if (ids->size() == 1) {
                    auto it = global.find((*ids)[0]);
                    return it == global.end() ? nullptr : it->second;
                }
                if (ids->size() > 1) {
                    auto chained = std::make_shared<TtmlStyle>();
                    for (const auto& id : *ids) chained->Chain(get(id));
                    return chained;
                }
            } else if (ids && !ids->empty()) {
                for (const auto& id : *ids) style->Chain(get(id));
                return style;
            }
            return style;
        }

        std::string ApplyTextElementSpacePolicy(std::string_view in) {
            static const std::regex crlf("\r\n"), aroundBreak(" *\n *"), lineBreak("\n"), spaces("[ \t\x0B\f\r]+");
            std::string out = std::regex_replace(std::string(in), crlf, "\n");
            out = std::regex_replace(out, aroundBreak, "\n");
            out = std::regex_replace(out, lineBreak, " ");
            return std::regex_replace(out, spaces, " ");
        }

    }

    namespace {
        using namespace ttml;
        using detail::Span;
        using detail::Spannable;

        constexpr const char* kTtp = "http://www.w3.org/ns/ttml#parameter";
        const std::string kAnonymousRegionId;

        // TtmlRegion.
        struct TtmlRegion {
            std::string id;
            float position = Cue::kDimenUnset, line = Cue::kDimenUnset;
            int lineType = Cue::kTypeUnset, lineAnchor = Cue::kTypeUnset;
            float width = Cue::kDimenUnset, height = Cue::kDimenUnset;
            int textSizeType = Cue::kTypeUnset;
            float textSize = Cue::kDimenUnset;
            int verticalType = Cue::kTypeUnset;
        };
        using RegionMap = std::map<std::string, TtmlRegion>;
        using ImageMap = std::map<std::string, std::string>;

        // SpanUtil over the shared Spannable: getSpans' overlap rule (non-empty spans that only
        // touch the range are not in it).
        bool Overlaps(const Span& s, int start, int end) {
            if (s.start > end || s.end < start) return false;
            if (s.start != s.end && start != end && (s.start == end || s.end == start)) return false;
            return true;
        }
        // addInheritedRelativeSizeSpan: times the relative sizes covering the whole range; one on
        // exactly this range is replaced.
        void AddInheritedRelativeSizeSpan(Spannable& text, float size, int start, int end) {
            for (const Span& s : text.spans)
                if (s.kind == Span::Kind::RelativeSize && Overlaps(s, start, end) && s.start <= start && s.end >= end) size *= s.size;
            std::erase_if(text.spans, [&](const Span& s) { return s.kind == Span::Kind::RelativeSize && s.start == start && s.end == end; });
            text.SetSpan({ .kind = Span::Kind::RelativeSize, .size = size }, start, end);
        }

        // TtmlNode.
        class TtmlNode {
        public:
            static constexpr const char* kTagTt = "tt";
            std::optional<std::string> tag, text;
            bool isTextNode = false;
            std::int64_t startTimeUs = kTimeUnset, endTimeUs = kTimeUnset;
            StylePtr style;
            std::optional<std::vector<std::string>> styleIds;
            std::string regionId;
            std::optional<std::string> imageId;
            TtmlNode* parent = nullptr;
            std::vector<std::shared_ptr<TtmlNode>> children;
            // Per region, where this node's text began and ended in the outputs (traverseForText).
            std::unordered_map<std::string, int> nodeStartsByRegion, nodeEndsByRegion;

            static std::shared_ptr<TtmlNode> BuildTextNode(std::string_view raw) {
                auto n = std::make_shared<TtmlNode>();
                n->text = ApplyTextElementSpacePolicy(raw);
                n->isTextNode = true;
                return n;
            }

            bool IsTag(const char* t) const { return tag && *tag == t; }
            bool IsActive(std::int64_t t) const {
                return (startTimeUs == kTimeUnset && endTimeUs == kTimeUnset) || (startTimeUs <= t && endTimeUs == kTimeUnset) ||
                       (startTimeUs == kTimeUnset && t < endTimeUs) || (startTimeUs <= t && t < endTimeUs);
            }

            std::vector<std::int64_t> GetEventTimesUs() const {
                std::set<std::int64_t> out;
                GetEventTimes(out, false);
                return { out.begin(), out.end() };
            }
            void GetEventTimes(std::set<std::int64_t>& out, bool descendsPNode) const {
                const bool isP = IsTag("p"), isDiv = IsTag("div");
                if (descendsPNode || isP || (isDiv && imageId)) {
                    if (startTimeUs != kTimeUnset) out.insert(startTimeUs);
                    if (endTimeUs != kTimeUnset) out.insert(endTimeUs);
                }
                for (const auto& c : children) c->GetEventTimes(out, descendsPNode || isP);
            }

            struct Output {
                Cue cue;
                Spannable text;
            };

            std::vector<Cue> GetCues(std::int64_t t, const StyleMap& globalStyles, const RegionMap& regions, const ImageMap& images) {
                std::vector<std::pair<std::string, std::string>> regionImages;
                TraverseForImage(t, regionId, regionImages);
                std::map<std::string, Output> regionTexts;   // TreeMap: by region id
                TraverseForText(t, false, regionId, regionTexts);
                TraverseForStyle(t, globalStyles, regions, regionId, regionTexts);
                std::vector<Cue> cues;
                for (const auto& [region, imageId] : regionImages) {
                    auto image = images.find(imageId);
                    if (image == images.end()) continue;
                    const std::vector<std::uint8_t> bytes = stream::Base64Decode(image->second);
                    const TtmlRegion& r = regions.at(region);
                    Cue cue;
                    cue.bitmap = gfx::ImageBitmap::Decode(bytes);
                    cue.position = r.position;
                    cue.positionAnchor = Cue::kAnchorTypeStart;
                    cue.line = r.line;
                    cue.lineType = Cue::kLineTypeFraction;
                    cue.lineAnchor = r.lineAnchor;
                    cue.size = r.width;
                    cue.bitmapHeight = r.height;
                    cue.verticalType = r.verticalType;
                    cues.push_back(std::move(cue));
                }
                for (auto& [region, out] : regionTexts) {
                    const TtmlRegion& r = regions.at(region);
                    CleanUpText(out.text);
                    out.cue.line = r.line;
                    out.cue.lineType = r.lineType;
                    out.cue.lineAnchor = r.lineAnchor;
                    out.cue.position = r.position;
                    out.cue.size = r.width;
                    out.cue.textSize = r.textSize;
                    out.cue.textSizeType = r.textSizeType;
                    out.cue.verticalType = r.verticalType;
                    out.cue.text = detail::ToAnnotatedString(out.text);
                    cues.push_back(std::move(out.cue));
                }
                return cues;
            }

        private:
            const std::string& Resolved(const std::string& inherited) const { return regionId == kAnonymousRegionId ? inherited : regionId; }

            void TraverseForImage(std::int64_t t, const std::string& inherited, std::vector<std::pair<std::string, std::string>>& out) const {
                const std::string& resolved = Resolved(inherited);
                if (IsActive(t) && IsTag("div") && imageId) {
                    out.emplace_back(resolved, *imageId);
                    return;
                }
                for (const auto& c : children) c->TraverseForImage(t, resolved, out);
            }

            static Spannable& OutputText(const std::string& region, std::map<std::string, Output>& outputs) { return outputs[region].text; }

            void TraverseForText(std::int64_t t, bool descendsPNode, const std::string& inherited, std::map<std::string, Output>& outputs) {
                nodeStartsByRegion.clear();
                nodeEndsByRegion.clear();
                if (IsTag("metadata")) return;
                const std::string resolved = Resolved(inherited);
                if (isTextNode && descendsPNode) {
                    OutputText(resolved, outputs).text += detail::Utf8To16(*text);
                } else if (IsTag("br") && descendsPNode) {
                    OutputText(resolved, outputs).text += u'\n';
                } else if (IsActive(t)) {
                    for (const auto& [region, out] : outputs) nodeStartsByRegion[region] = out.text.Length();
                    const bool isP = IsTag("p");
                    for (const auto& c : children) c->TraverseForText(t, descendsPNode || isP, resolved, outputs);
                    if (isP) EndParagraph(OutputText(resolved, outputs));
                    for (const auto& [region, out] : outputs) nodeEndsByRegion[region] = out.text.Length();
                }
            }

            void TraverseForStyle(std::int64_t t, const StyleMap& globalStyles, const RegionMap& regions, const std::string& inherited,
                                  std::map<std::string, Output>& outputs) {
                if (!IsActive(t)) return;
                const std::string resolved = Resolved(inherited);
                for (const auto& [region, end] : nodeEndsByRegion) {
                    auto s = nodeStartsByRegion.find(region);
                    const int start = s == nodeStartsByRegion.end() ? 0 : s->second;
                    if (start != end) ApplyStyleToOutput(globalStyles, outputs.at(region), start, end, regions.at(resolved).verticalType);
                }
                for (const auto& c : children) c->TraverseForStyle(t, globalStyles, regions, resolved, outputs);
            }

            void ApplyStyleToOutput(const StyleMap& globalStyles, Output& out, int start, int end, int verticalType) {
                const StylePtr resolved = ResolveStyle(style, styleIds, globalStyles);
                if (!resolved) return;
                ApplyStylesToSpan(out.text, start, end, *resolved, parent, globalStyles, verticalType);
                if (IsTag("p")) {
                    if (resolved->GetShearPercentage() != TtmlStyle::kUnspecifiedShear) out.cue.shearDegrees = (resolved->GetShearPercentage() * -90) / 100;
                    if (resolved->GetTextAlign()) out.cue.textAlignment = resolved->GetTextAlign();
                    if (resolved->GetMultiRowAlign()) out.cue.multiRowAlignment = resolved->GetMultiRowAlign();
                }
            }

            static TtmlNode* FindRubyContainerNode(TtmlNode* node, const StyleMap& globalStyles) {
                for (; node; node = node->parent) {
                    const StylePtr s = ResolveStyle(node->style, node->styleIds, globalStyles);
                    if (s && s->GetRubyType() == TtmlStyle::kRubyTypeContainer) return node;
                }
                return nullptr;
            }
            static TtmlNode* FindRubyTextNode(TtmlNode* container, const StyleMap& globalStyles) {
                std::deque<TtmlNode*> stack{ container };
                while (!stack.empty()) {
                    TtmlNode* n = stack.front();
                    stack.pop_front();
                    const StylePtr s = ResolveStyle(n->style, n->styleIds, globalStyles);
                    if (s && s->GetRubyType() == TtmlStyle::kRubyTypeText) return n;
                    for (std::size_t i = n->children.size(); i-- > 0;) stack.push_front(n->children[i].get());
                }
                return nullptr;
            }

            // TtmlRenderUtil.applyStylesToSpan.
            static void ApplyStylesToSpan(Spannable& b, int start, int end, const TtmlStyle& style, TtmlNode* parent, const StyleMap& globalStyles,
                                          int verticalType) {
                if (style.GetStyle() != TtmlStyle::kUnspecified) b.SetSpan({ .kind = Span::Kind::Style, .style = style.GetStyle() }, start, end);
                if (style.IsLinethrough()) b.SetSpan({ .kind = Span::Kind::Strikethrough }, start, end);
                if (style.IsUnderline()) b.SetSpan({ .kind = Span::Kind::Underline }, start, end);
                if (style.HasFontColor()) b.AddOrReplaceSpan({ .kind = Span::Kind::Foreground, .color = style.GetFontColor() }, start, end);
                if (style.HasBackgroundColor()) b.AddOrReplaceSpan({ .kind = Span::Kind::Background, .color = style.GetBackgroundColor() }, start, end);
                if (style.GetFontFamily()) b.AddOrReplaceSpan({ .kind = Span::Kind::Typeface, .value = *style.GetFontFamily() }, start, end);
                if (const auto& e = style.GetTextEmphasis()) {
                    int shape, fill;
                    if (e->markShape == TextEmphasis::kMarkShapeAuto) {
                        shape = verticalType == Cue::kVerticalTypeLr || verticalType == Cue::kVerticalTypeRl ? TextEmphasis::kMarkShapeSesame
                                                                                                             : TextEmphasis::kMarkShapeCircle;
                        fill = TextEmphasis::kMarkFillFilled;
                    } else {
                        shape = e->markShape;
                        fill = e->markFill;
                    }
                    const int position = e->position == TextEmphasis::kPositionOutside ? kTextAnnotationPositionBefore : e->position;
                    b.AddOrReplaceSpan({ .kind = Span::Kind::TextEmphasis, .position = position, .markShape = shape, .markFill = fill }, start, end);
                }
                switch (style.GetRubyType()) {
                    case TtmlStyle::kRubyTypeBase: {
                        TtmlNode* container = FindRubyContainerNode(parent, globalStyles);
                        if (!container) break;
                        TtmlNode* textNode = FindRubyTextNode(container, globalStyles);
                        if (!textNode) break;
                        if (!(textNode->children.size() == 1 && textNode->children[0]->text)) break;   // not exactly one text child
                        const std::string rubyText = *textNode->children[0]->text;
                        const StylePtr textStyle = ResolveStyle(textNode->style, textNode->styleIds, globalStyles);
                        int rubyPosition = textStyle ? textStyle->GetRubyPosition() : kTextAnnotationPositionUnknown;
                        if (rubyPosition == kTextAnnotationPositionUnknown) {
                            const StylePtr containerStyle = ResolveStyle(container->style, container->styleIds, globalStyles);
                            if (containerStyle) rubyPosition = containerStyle->GetRubyPosition();
                        }
                        b.SetSpan({ .kind = Span::Kind::Ruby, .value = rubyText, .position = rubyPosition }, start, end);
                        break;
                    }
                    case TtmlStyle::kRubyTypeDelimiter:
                    case TtmlStyle::kRubyTypeText: b.SetSpan({ .kind = Span::Kind::DeleteText }, start, end); break;
                    default: break;
                }
                if (style.GetTextCombine()) b.AddOrReplaceSpan({ .kind = Span::Kind::TextCombine }, start, end);
                switch (style.GetFontSizeUnit()) {
                    case TtmlStyle::kFontSizeUnitPixel:
                        b.AddOrReplaceSpan({ .kind = Span::Kind::AbsoluteSize, .size = float(int(style.GetFontSize())) }, start, end);
                        break;
                    case TtmlStyle::kFontSizeUnitEm:
                        b.AddOrReplaceSpan({ .kind = Span::Kind::RelativeSize, .size = style.GetFontSize() }, start, end);
                        break;
                    case TtmlStyle::kFontSizeUnitPercent: AddInheritedRelativeSizeSpan(b, style.GetFontSize() / 100, start, end); break;
                    default: break;
                }
            }

            // TtmlRenderUtil.endParagraph: a line break unless the text (trailing spaces aside)
            // already ends with one, or is empty.
            static void EndParagraph(Spannable& b) {
                int position = b.Length() - 1;
                while (position >= 0 && b.text[std::size_t(position)] == u' ') --position;
                if (position >= 0 && b.text[std::size_t(position)] != u'\n') b.text += u'\n';
            }

            // cleanUpText: the deleted ruby text out, runs of spaces as one, no spaces at the start,
            // end or around line breaks, and no line break at the end.
            static void CleanUpText(Spannable& b) {
                for (std::size_t i = 0; i < b.spans.size(); ++i)
                    if (b.spans[i].kind == Span::Kind::DeleteText) b.Delete(b.spans[i].start, b.spans[i].end);
                for (int i = 0; i < b.Length(); ++i) {
                    if (b.text[std::size_t(i)] != u' ') continue;
                    int j = i + 1;
                    while (j < b.Length() && b.text[std::size_t(j)] == u' ') ++j;
                    if (j - (i + 1) > 0) b.Delete(i, i + (j - (i + 1)));
                }
                if (b.Length() > 0 && b.text[0] == u' ') b.Delete(0, 1);
                for (int i = 0; i < b.Length() - 1; ++i)
                    if (b.text[std::size_t(i)] == u'\n' && b.text[std::size_t(i + 1)] == u' ') b.Delete(i + 1, i + 2);
                if (b.Length() > 0 && b.text.back() == u' ') b.Delete(b.Length() - 1, b.Length());
                for (int i = 0; i < b.Length() - 1; ++i)
                    if (b.text[std::size_t(i)] == u' ' && b.text[std::size_t(i + 1)] == u'\n') b.Delete(i, i + 1);
                if (b.Length() > 0 && b.text.back() == u'\n') b.Delete(b.Length() - 1, b.Length());
            }
        };
        using NodePtr = std::shared_ptr<TtmlNode>;

        // TtmlSubtitle as a legacy Subtitle.
        class TtmlSubtitle final : public LegacySubtitle {
        public:
            TtmlSubtitle(NodePtr root, StyleMap styles, RegionMap regions, ImageMap images)
                : m_Root(std::move(root)), m_Styles(std::move(styles)), m_Regions(std::move(regions)), m_Images(std::move(images)),
                  m_EventTimes(m_Root->GetEventTimesUs()) {}
            int GetNextEventTimeIndex(std::int64_t timeUs) const override {
                const auto it = std::upper_bound(m_EventTimes.begin(), m_EventTimes.end(), timeUs);
                return it == m_EventTimes.end() ? kIndexUnset : int(it - m_EventTimes.begin());
            }
            int GetEventTimeCount() const override { return int(m_EventTimes.size()); }
            std::int64_t GetEventTime(int index) const override { return m_EventTimes.at(std::size_t(index)); }
            std::vector<Cue> GetCues(std::int64_t timeUs) const override { return m_Root->GetCues(timeUs, m_Styles, m_Regions, m_Images); }

        private:
            NodePtr m_Root;
            StyleMap m_Styles;
            RegionMap m_Regions;
            ImageMap m_Images;
            std::vector<std::int64_t> m_EventTimes;
        };

        struct FrameAndTickRate {
            float effectiveFrameRate = 30;
            int subFrameRate = 1, tickRate = 1;
        };
        struct TtsExtent { int width = 0, height = 0; };

        std::string AsciiLower(std::string_view s) {
            std::string out(s);
            for (char& c : out) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
            return out;
        }
        bool EqualsIgnoreCase(std::string_view a, std::string_view b) { return AsciiLower(a) == AsciiLower(b); }
        bool IsStartTag(const XmlPullParser& p, const char* name) { return p.GetEventType() == XmlPullParser::START_TAG && p.GetName() == name; }
        bool IsEndTag(const XmlPullParser& p, const char* name) { return p.GetEventType() == XmlPullParser::END_TAG && p.GetName() == name; }

        // String.split("\\s+", -1) (Util.split).
        std::vector<std::string> SplitWhitespace(std::string_view s) {
            std::vector<std::string> parts;
            std::size_t from = 0;
            auto space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == 0x0B; };
            for (std::size_t i = 0; i <= s.size();) {
                if (i == s.size()) { parts.emplace_back(s.substr(from)); break; }
                if (space(s[i])) {
                    parts.emplace_back(s.substr(from, i - from));
                    while (i < s.size() && space(s[i])) ++i;
                    from = i;
                    continue;
                }
                ++i;
            }
            // String.split removes a leading empty string only for a zero-width match; \s+ is not.
            return parts;
        }

        const std::regex& ClockTime() {
            static const std::regex r(R"(^([0-9][0-9]+):([0-9][0-9]):([0-9][0-9])(?:(\.[0-9]+)|:([0-9][0-9])(?:\.([0-9]+))?)?$)");
            return r;
        }
        const std::regex& OffsetTime() { static const std::regex r(R"(^([0-9]+(?:\.[0-9]+)?)(h|m|s|ms|f|t)$)"); return r; }
        const std::regex& FontSizePattern() { static const std::regex r(R"(^(([0-9]*.)?[0-9]+)(px|em|%)$)"); return r; }
        const std::regex& SignedPercentage() { static const std::regex r(R"(^([-+]?\d+\.?\d*?)%$)"); return r; }
        const std::regex& PercentageCoordinates() { static const std::regex r(R"(^([-+]?\d+\.?\d*?)% ([-+]?\d+\.?\d*?)%$)"); return r; }
        const std::regex& PixelCoordinates() { static const std::regex r(R"(^([-+]?\d+\.?\d*?)px ([-+]?\d+\.?\d*?)px$)"); return r; }
        const std::regex& CellResolution() { static const std::regex r(R"(^(\d+) (\d+)$)"); return r; }

        // A SubtitleDecoderException: a node or a font size that can't be read.
        struct DecoderError : std::runtime_error {
            using std::runtime_error::runtime_error;
        };

        // Double.parseDouble on what the patterns let through (digits and one dot).
        double ParseDouble(const std::string& s) { return std::strtod(s.c_str(), nullptr); }

        std::int64_t ParseTimeExpression(const std::string& time, const FrameAndTickRate& rates) {
            std::smatch m;
            if (std::regex_match(time, m, ClockTime())) {
                double seconds = double(detail::JavaParseLong(m[1].str()) * 3600);
                seconds += double(detail::JavaParseLong(m[2].str()) * 60);
                seconds += double(detail::JavaParseLong(m[3].str()));
                seconds += m[4].matched ? ParseDouble(m[4].str()) : 0;
                // long / float: a float, as Java computes it.
                seconds += m[5].matched ? double(float(detail::JavaParseLong(m[5].str())) / rates.effectiveFrameRate) : 0;
                seconds += m[6].matched ? double(detail::JavaParseLong(m[6].str())) / rates.subFrameRate / double(rates.effectiveFrameRate) : 0;
                return std::int64_t(seconds * 1000000);
            }
            if (std::regex_match(time, m, OffsetTime())) {
                double offset = ParseDouble(m[1].str());
                const std::string unit = m[2].str();
                if (unit == "h") offset *= 3600;
                else if (unit == "m") offset *= 60;
                else if (unit == "ms") offset /= 1000;
                else if (unit == "f") offset /= double(rates.effectiveFrameRate);
                else if (unit == "t") offset /= rates.tickRate;
                return std::int64_t(offset * 1000000);
            }
            throw DecoderError("Malformed time expression: " + time);
        }

        void ParseFontSize(const std::string& expression, TtmlStyle& out) {
            const auto expressions = SplitWhitespace(expression);
            std::smatch m;
            std::string subject;
            if (expressions.size() == 1) subject = expression;
            else if (expressions.size() == 2) subject = expressions[1];   // the vertical size; the first is ignored
            else throw DecoderError("Invalid number of entries for fontSize: " + std::to_string(expressions.size()) + ".");
            if (!std::regex_match(subject, m, FontSizePattern())) throw DecoderError("Invalid expression for fontSize: '" + expression + "'.");
            const std::string unit = m[3].str();
            out.SetFontSizeUnit(unit == "px" ? TtmlStyle::kFontSizeUnitPixel : unit == "em" ? TtmlStyle::kFontSizeUnitEm : TtmlStyle::kFontSizeUnitPercent);
            out.SetFontSize(detail::JavaParseFloat(m[1].str()));   // NumberFormatException escapes, as upstream
        }

        float ParseShear(const std::string& expression) {
            std::smatch m;
            if (!std::regex_match(expression, m, SignedPercentage())) return TtmlStyle::kUnspecifiedShear;
            try {
                return std::min(100.0f, std::max(-100.0f, detail::JavaParseFloat(m[1].str())));
            } catch (const std::invalid_argument&) {
                return TtmlStyle::kUnspecifiedShear;
            }
        }

        std::optional<Cue::Alignment> ParseAlignment(std::string_view a) {
            const std::string v = AsciiLower(a);
            if (v == "left" || v == "start") return Cue::Alignment::Normal;
            if (v == "right" || v == "end") return Cue::Alignment::Opposite;
            if (v == "center") return Cue::Alignment::Center;
            return std::nullopt;
        }

        std::vector<std::string> ParseStyleIds(std::string_view ids) {
            const std::string trimmed(JavaTrim(ids));
            return trimmed.empty() ? std::vector<std::string>{} : SplitWhitespace(trimmed);
        }

        // parseStyleAttributes: the tts attributes (by local name) onto `style`, created when one
        // is set.
        StylePtr ParseStyleAttributes(const XmlPullParser& parser, StylePtr style) {
            auto make = [&]() -> TtmlStyle& {
                if (!style) style = std::make_shared<TtmlStyle>();
                return *style;
            };
            for (int i = 0; i < parser.GetAttributeCount(); ++i) {
                const std::string& value = parser.GetAttributeValue(i);
                const std::string& name = parser.GetAttributeName(i);
                if (name == "id") {
                    if (parser.GetName() == "style") make().SetId(value);
                } else if (name == "backgroundColor") {
                    make();
                    try { style->SetBackgroundColor(ParseTtmlColor(value)); } catch (const std::invalid_argument&) {}
                } else if (name == "color") {
                    make();
                    try { style->SetFontColor(ParseTtmlColor(value)); } catch (const std::invalid_argument&) {}
                } else if (name == "fontFamily") {
                    make().SetFontFamily(value);
                } else if (name == "fontSize") {
                    make();
                    try { ParseFontSize(value, *style); } catch (const DecoderError&) {}
                } else if (name == "fontWeight") {
                    make().SetBold(EqualsIgnoreCase(value, "bold"));
                } else if (name == "fontStyle") {
                    make().SetItalic(EqualsIgnoreCase(value, "italic"));
                } else if (name == "textAlign") {
                    make().SetTextAlign(ParseAlignment(value));
                } else if (name == "multiRowAlign") {
                    make().SetMultiRowAlign(ParseAlignment(value));
                } else if (name == "textCombine") {
                    const std::string v = AsciiLower(value);
                    if (v == "none") make().SetTextCombine(false);
                    else if (v == "all") make().SetTextCombine(true);
                } else if (name == "ruby") {
                    const std::string v = AsciiLower(value);
                    if (v == "container") make().SetRubyType(TtmlStyle::kRubyTypeContainer);
                    else if (v == "base" || v == "basecontainer") make().SetRubyType(TtmlStyle::kRubyTypeBase);
                    else if (v == "text" || v == "textcontainer") make().SetRubyType(TtmlStyle::kRubyTypeText);
                    else if (v == "delimiter") make().SetRubyType(TtmlStyle::kRubyTypeDelimiter);
                } else if (name == "rubyPosition") {
                    const std::string v = AsciiLower(value);
                    if (v == "before") make().SetRubyPosition(kTextAnnotationPositionBefore);
                    else if (v == "after") make().SetRubyPosition(kTextAnnotationPositionAfter);
                } else if (name == "textDecoration") {
                    const std::string v = AsciiLower(value);
                    if (v == "linethrough") make().SetLinethrough(true);
                    else if (v == "nolinethrough") make().SetLinethrough(false);
                    else if (v == "underline") make().SetUnderline(true);
                    else if (v == "nounderline") make().SetUnderline(false);
                } else if (name == "textEmphasis") {
                    make().SetTextEmphasis(TextEmphasis::Parse(value));
                } else if (name == "shear") {
                    make().SetShearPercentage(ParseShear(value));
                } else if (name == "origin") {
                    make().SetOrigin(value);
                } else if (name == "extent") {
                    make().SetExtent(value);
                } else if (name == "displayAlign") {
                    make().SetDisplayAlign(value);
                }
            }
            return style;
        }

        FrameAndTickRate ParseFrameAndTickRates(const XmlPullParser& p) {
            int frameRate = 30;
            if (auto v = p.GetAttributeValue(kTtp, "frameRate")) frameRate = detail::JavaParseInt(*v);
            float multiplier = 1;
            if (auto v = p.GetAttributeValue(kTtp, "frameRateMultiplier")) {
                const auto parts = detail::SplitAll(*v, ' ');
                if (parts.size() != 2) throw std::invalid_argument("frameRateMultiplier doesn't have 2 parts");
                const float numerator = float(detail::JavaParseInt(parts[0])), denominator = float(detail::JavaParseInt(parts[1]));
                multiplier = numerator / denominator;
            }
            FrameAndTickRate r;
            if (auto v = p.GetAttributeValue(kTtp, "subFrameRate")) r.subFrameRate = detail::JavaParseInt(*v);
            if (auto v = p.GetAttributeValue(kTtp, "tickRate")) r.tickRate = detail::JavaParseInt(*v);
            r.effectiveFrameRate = float(frameRate) * multiplier;
            return r;
        }

        int ParseCellRows(const XmlPullParser& p, int defaultValue) {
            const auto v = p.GetAttributeValue(kTtp, "cellResolution");
            if (!v) return defaultValue;
            std::smatch m;
            if (!std::regex_match(*v, m, CellResolution())) return defaultValue;
            int columns, rows;
            try {
                columns = detail::JavaParseInt(m[1].str());
                rows = detail::JavaParseInt(m[2].str());
            } catch (const std::invalid_argument&) {
                return defaultValue;
            }
            if (columns == 0 || rows == 0) throw std::invalid_argument("Invalid cell resolution " + std::to_string(columns) + " " + std::to_string(rows));
            return rows;
        }

        std::optional<TtsExtent> ParseTtsExtent(const XmlPullParser& p) {
            const auto v = p.GetAttributeValue("extent");
            if (!v) return std::nullopt;
            std::smatch m;
            if (!std::regex_match(*v, m, PixelCoordinates())) return std::nullopt;
            try {
                return TtsExtent{ detail::JavaParseInt(m[1].str()), detail::JavaParseInt(m[2].str()) };
            } catch (const std::invalid_argument&) {
                return std::nullopt;
            }
        }

        // The region's origin or extent: percentages, or pixels of tts:extent.
        std::optional<std::pair<float, float>> ParseCoordinates(const std::string& value, const std::optional<TtsExtent>& extent) {
            std::smatch m;
            try {
                if (std::regex_match(value, m, PercentageCoordinates()))
                    return std::pair{ detail::JavaParseFloat(m[1].str()) / 100.0f, detail::JavaParseFloat(m[2].str()) / 100.0f };
                if (std::regex_match(value, m, PixelCoordinates())) {
                    if (!extent) return std::nullopt;   // missing tts:extent
                    return std::pair{ float(detail::JavaParseInt(m[1].str())) / float(extent->width), float(detail::JavaParseInt(m[2].str())) / float(extent->height) };
                }
            } catch (const std::invalid_argument&) {
            }
            return std::nullopt;
        }

        std::optional<TtmlRegion> ParseRegionAttributes(const XmlPullParser& p, int cellRows, const std::optional<TtsExtent>& extent, const StyleMap& styles) {
            const auto regionId = p.GetAttributeValue("id");
            if (!regionId) return std::nullopt;
            auto fromStyle = [&](std::optional<std::string> own, auto getter) -> std::optional<std::string> {
                if (own) return own;
                if (const auto styleId = p.GetAttributeValue("style")) {
                    auto it = styles.find(*styleId);
                    if (it != styles.end()) return ((*it->second).*getter)();
                }
                return std::nullopt;
            };
            float position = 0, line = 0;
            if (const auto origin = fromStyle(p.GetAttributeValue("origin"), &TtmlStyle::GetOrigin)) {
                const auto c = ParseCoordinates(*origin, extent);
                if (!c) return std::nullopt;
                position = c->first;
                line = c->second;
            }
            float width = 1, height = 1;
            if (const auto ext = fromStyle(p.GetAttributeValue("extent"), &TtmlStyle::GetExtent)) {
                const auto c = ParseCoordinates(*ext, extent);
                if (!c) return std::nullopt;
                width = c->first;
                height = c->second;
            }
            int lineAnchor = Cue::kAnchorTypeStart;
            if (const auto displayAlign = fromStyle(p.GetAttributeValue("displayAlign"), &TtmlStyle::GetDisplayAlign)) {
                const std::string v = AsciiLower(*displayAlign);
                if (v == "center") {
                    lineAnchor = Cue::kAnchorTypeMiddle;
                    line += height / 2;
                } else if (v == "after") {
                    lineAnchor = Cue::kAnchorTypeEnd;
                    line += height;
                }
            }
            const float regionTextHeight = 1.0f / float(cellRows);
            int verticalType = Cue::kTypeUnset;
            if (const auto writingMode = p.GetAttributeValue("writingMode")) {
                const std::string v = AsciiLower(*writingMode);
                if (v == "tb" || v == "tblr") verticalType = Cue::kVerticalTypeLr;
                else if (v == "tbrl") verticalType = Cue::kVerticalTypeRl;
            }
            return TtmlRegion{ *regionId, position, line, Cue::kLineTypeFraction, lineAnchor, width, height,
                               Cue::kTextSizeTypeFractionalIgnorePadding, regionTextHeight, verticalType };
        }

        void ParseMetadata(XmlPullParser& p, ImageMap& images) {
            do {
                p.Next();
                if (IsStartTag(p, "image")) {
                    if (const auto id = p.GetAttributeValue("id")) images[*id] = p.NextText();
                }
            } while (!IsEndTag(p, "metadata"));
        }

        void ParseHeader(XmlPullParser& p, StyleMap& styles, int cellRows, const std::optional<TtsExtent>& extent, RegionMap& regions, ImageMap& images) {
            do {
                p.Next();
                if (IsStartTag(p, "style")) {
                    const auto parentStyleId = p.GetAttributeValue("style");
                    StylePtr style = ParseStyleAttributes(p, std::make_shared<TtmlStyle>());
                    if (parentStyleId)
                        for (const auto& id : ParseStyleIds(*parentStyleId)) {
                            auto it = styles.find(id);
                            style->Chain(it == styles.end() ? nullptr : it->second.get());
                        }
                    if (style->GetId()) styles[*style->GetId()] = style;
                } else if (IsStartTag(p, "region")) {
                    if (auto region = ParseRegionAttributes(p, cellRows, extent, styles)) regions[region->id] = std::move(*region);
                } else if (IsStartTag(p, "metadata")) {
                    ParseMetadata(p, images);
                }
            } while (!IsEndTag(p, "head"));
        }

        NodePtr ParseNode(const XmlPullParser& p, TtmlNode* parent, const RegionMap& regions, const FrameAndTickRate& rates) {
            std::int64_t duration = kTimeUnset, startTime = kTimeUnset, endTime = kTimeUnset;
            std::string regionId = kAnonymousRegionId;
            std::optional<std::string> imageId;
            std::optional<std::vector<std::string>> styleIds;
            StylePtr style = ParseStyleAttributes(p, nullptr);
            for (int i = 0; i < p.GetAttributeCount(); ++i) {
                const std::string& attr = p.GetAttributeName(i);
                const std::string& value = p.GetAttributeValue(i);
                if (attr == "begin") startTime = ParseTimeExpression(value, rates);
                else if (attr == "end") endTime = ParseTimeExpression(value, rates);
                else if (attr == "dur") duration = ParseTimeExpression(value, rates);
                else if (attr == "style") {
                    auto ids = ParseStyleIds(value);
                    if (!ids.empty()) styleIds = std::move(ids);
                } else if (attr == "region") {
                    if (regions.contains(value)) regionId = value;
                } else if (attr == "backgroundImage") {
                    if (value.starts_with("#")) imageId = value.substr(1);
                }
            }
            if (parent && parent->startTimeUs != kTimeUnset) {
                if (startTime != kTimeUnset) startTime += parent->startTimeUs;
                else startTime = parent->startTimeUs;
                if (endTime != kTimeUnset) endTime += parent->startTimeUs;
            }
            if (endTime == kTimeUnset) {
                if (duration != kTimeUnset) endTime = startTime + duration;
                else if (parent && parent->endTimeUs != kTimeUnset) endTime = parent->endTimeUs;
            }
            auto node = std::make_shared<TtmlNode>();
            node->tag = p.GetName();
            node->startTimeUs = startTime;
            node->endTimeUs = endTime;
            node->style = std::move(style);
            node->styleIds = std::move(styleIds);
            node->regionId = regionId;
            node->imageId = std::move(imageId);
            node->parent = parent;
            return node;
        }

        bool IsSupportedTag(const std::string& tag) {
            static const std::set<std::string> tags = { "tt", "head", "body", "div", "p", "span", "br", "style", "styling",
                                                        "layout", "region", "metadata", "image", "data", "information" };
            return tags.contains(tag);
        }

        std::unique_ptr<TtmlSubtitle> ParseToLegacySubtitle(std::span<const std::uint8_t> data) {
            try {
                XmlPullParser parser(std::string(data.begin(), data.end()), /*namespaceAware=*/true);
                StyleMap styles;
                RegionMap regions;
                ImageMap images;
                regions[kAnonymousRegionId] = TtmlRegion{ kAnonymousRegionId };
                std::unique_ptr<TtmlSubtitle> subtitle;
                std::vector<NodePtr> nodeStack;   // ArrayDeque used as a stack
                int unsupportedNodeDepth = 0;
                int eventType = parser.GetEventType();
                FrameAndTickRate rates;
                int cellRows = 15;
                std::optional<TtsExtent> extent;
                while (eventType != XmlPullParser::END_DOCUMENT) {
                    TtmlNode* parent = nodeStack.empty() ? nullptr : nodeStack.back().get();
                    if (unsupportedNodeDepth == 0) {
                        const std::string name = parser.GetName();
                        if (eventType == XmlPullParser::START_TAG) {
                            if (name == "tt") {
                                rates = ParseFrameAndTickRates(parser);
                                cellRows = ParseCellRows(parser, 15);
                                extent = ParseTtsExtent(parser);
                            }
                            if (!IsSupportedTag(name)) {
                                ++unsupportedNodeDepth;
                            } else if (name == "head") {
                                ParseHeader(parser, styles, cellRows, extent, regions, images);
                            } else {
                                try {
                                    NodePtr node = ParseNode(parser, parent, regions, rates);
                                    if (parent) parent->children.push_back(node);
                                    nodeStack.push_back(std::move(node));
                                } catch (const DecoderError&) {
                                    ++unsupportedNodeDepth;   // the parser error is suppressed
                                }
                            }
                        } else if (eventType == XmlPullParser::TEXT) {
                            if (!parent) throw std::logic_error("text outside a node");
                            parent->children.push_back(TtmlNode::BuildTextNode(parser.GetText()));
                        } else if (eventType == XmlPullParser::END_TAG) {
                            if (name == "tt") {
                                if (nodeStack.empty()) throw std::logic_error("no tt node");
                                subtitle = std::make_unique<TtmlSubtitle>(nodeStack.back(), styles, regions, images);
                            }
                            if (nodeStack.empty()) throw std::logic_error("unbalanced TTML");
                            nodeStack.pop_back();
                        }
                    } else if (eventType == XmlPullParser::START_TAG) {
                        ++unsupportedNodeDepth;
                    } else if (eventType == XmlPullParser::END_TAG) {
                        --unsupportedNodeDepth;
                    }
                    parser.Next();
                    eventType = parser.GetEventType();
                }
                if (!subtitle) throw std::logic_error("no tt element");
                return subtitle;
            } catch (const stream::XmlPullParserException& e) {
                throw std::logic_error(std::string("Unable to decode source: ") + e.what());
            }
        }
    }

    void TtmlParser::Parse(std::span<const std::uint8_t> data, const SubtitleOutputOptions& options, const kiln::Function<void(CuesWithTiming)>& output) {
        const std::unique_ptr<TtmlSubtitle> subtitle = ParseToLegacySubtitle(data);
        ToCuesWithTiming(*subtitle, options, output);
    }

}
