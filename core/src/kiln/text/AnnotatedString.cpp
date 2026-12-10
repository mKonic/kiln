#include "kiln/text/AnnotatedString.h"

#include <algorithm>
#include <stdexcept>

namespace kiln::text {

    // --- UTF helpers -------------------------------------------------------------------------

    namespace {
        // Bytes in the UTF-8 sequence starting with `lead`, and its UTF-16 units.
        int SeqLength(unsigned char lead) { return lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4; }
        int Units(int seq) { return seq == 4 ? 2 : 1; }
    }

    int Utf16Length(std::string_view s) {
        int n = 0;
        for (std::size_t i = 0; i < s.size();) {
            const int len = SeqLength(static_cast<unsigned char>(s[i]));
            n += Units(len);
            i += std::size_t(len);
        }
        return n;
    }

    std::size_t Utf16ToUtf8Offset(std::string_view s, int offset16) {
        int n = 0;
        std::size_t i = 0;
        while (i < s.size() && n < offset16) {
            const int len = SeqLength(static_cast<unsigned char>(s[i]));
            n += Units(len);
            i += std::size_t(len);
        }
        return std::min(i, s.size());
    }

    int Utf8ToUtf16Offset(std::string_view s, std::size_t offset8) {
        int n = 0;
        for (std::size_t i = 0; i < s.size() && i < offset8;) {
            const int len = SeqLength(static_cast<unsigned char>(s[i]));
            n += Units(len);
            i += std::size_t(len);
        }
        return n;
    }

    // --- AnnotatedString ---------------------------------------------------------------------

    AnnotatedString::AnnotatedString(std::string text, std::vector<Range<Annotation>> annotations)
        : m_Text(std::move(text)), m_Length(Utf16Length(m_Text)), m_Annotations(std::move(annotations)) {
        const Range<Annotation>* firstParagraph = nullptr;
        std::vector<const Range<Annotation>*> paragraphs;
        for (auto& a : m_Annotations) {
            a.start = std::clamp(a.start, 0, m_Length);
            a.end = std::clamp(a.end, a.start, m_Length);
            if (std::holds_alternative<ParagraphStyle>(a.item)) {
                if (!firstParagraph) firstParagraph = &a;
                else {
                    if (paragraphs.empty()) paragraphs.push_back(firstParagraph);
                    paragraphs.push_back(&a);
                }
            }
        }
        // AnnotatedString's constructor accepts equal, nested or disjoint paragraphs,
        // not partial overlaps. Sorting is stable so identical starts keep author order.
        if (paragraphs.empty()) return;
        std::stable_sort(paragraphs.begin(), paragraphs.end(), [](const auto* a, const auto* b) { return a->start < b->start; });
        std::vector<int> previousEnds;
        for (const auto* paragraph : paragraphs) {
            while (!previousEnds.empty() && paragraph->start >= previousEnds.back()) previousEnds.pop_back();
            if (!previousEnds.empty() && paragraph->end > previousEnds.back())
                throw std::invalid_argument("Partially overlapping paragraph styles are not allowed");
            previousEnds.push_back(paragraph->end);
        }
    }

    namespace {
        bool Intersects(int s1, int e1, int s2, int e2) {
            // Ranges are half-open. A point intersects a range at its inclusive start,
            // but not at its exclusive end; identical points also intersect.
            return ((s1 == e1 || s2 == e2) && s1 == s2) || (s1 < e2 && s2 < e1);
        }
        template<typename T>
        std::vector<Range<T>> Collect(const std::vector<Range<Annotation>>& all, int start, int end, bool all_ranges, std::string_view tag = {}, bool byTag = false) {
            std::vector<Range<T>> out;
            if (!all_ranges && start > end) return out;
            for (const auto& a : all) {
                const T* item = std::get_if<T>(&a.item);
                if (!item) continue;
                if (byTag && a.tag != tag) continue;
                if (!all_ranges && !Intersects(start, end, a.start, a.end)) continue;
                out.push_back({ *item, a.start, a.end, a.tag });
            }
            return out;
        }
    }

    std::vector<Range<SpanStyle>> AnnotatedString::SpanStyles() const { return Collect<SpanStyle>(m_Annotations, 0, 0, true); }
    std::vector<Range<ParagraphStyle>> AnnotatedString::ParagraphStyles() const { return Collect<ParagraphStyle>(m_Annotations, 0, 0, true); }

    std::vector<Range<std::string>> AnnotatedString::GetStringAnnotations(int start, int end) const {
        std::vector<Range<std::string>> out;
        for (const auto& r : Collect<StringAnnotation>(m_Annotations, start, end, false)) out.push_back({ r.item.value, r.start, r.end, r.tag });
        return out;
    }
    std::vector<Range<std::string>> AnnotatedString::GetStringAnnotations(std::string_view tag, int start, int end) const {
        std::vector<Range<std::string>> out;
        for (const auto& r : Collect<StringAnnotation>(m_Annotations, start, end, false, tag, true)) out.push_back({ r.item.value, r.start, r.end, r.tag });
        return out;
    }
    std::vector<Range<LinkAnnotation>> AnnotatedString::GetLinkAnnotations(int start, int end) const {
        return Collect<LinkAnnotation>(m_Annotations, start, end, false);
    }
    std::vector<Range<TtsAnnotation>> AnnotatedString::GetTtsAnnotations(int start, int end) const {
        return Collect<TtsAnnotation>(m_Annotations, start, end, false);
    }

    std::vector<Range<DrawAnnotation>> AnnotatedString::GetDrawAnnotations(int start, int end) const {
        return Collect<DrawAnnotation>(m_Annotations, start, end, false);
    }
    std::vector<Range<Bullet>> AnnotatedString::Bullets() const { return Collect<Bullet>(m_Annotations, 0, 0, true); }

    AnnotatedString AnnotatedString::SubSequence(int start, int end) const {
        if (start > end) throw std::invalid_argument("AnnotatedString subsequence start is after its end");
        if (start < 0 || end > m_Length) throw std::out_of_range("AnnotatedString subsequence is outside the text");
        if (start == 0 && end == m_Length) return *this;
        const std::size_t b0 = Utf16ToUtf8Offset(m_Text, start), b1 = Utf16ToUtf8Offset(m_Text, end);
        std::vector<Range<Annotation>> local;
        for (const auto& a : m_Annotations) {
            if (!Intersects(start, end, a.start, a.end)) continue;
            local.push_back({ a.item, std::clamp(a.start, start, end) - start, std::clamp(a.end, start, end) - start, a.tag });
        }
        return AnnotatedString(m_Text.substr(b0, b1 - b0), std::move(local));
    }

    AnnotatedString AnnotatedString::operator+(const AnnotatedString& o) const {
        AnnotatedStringBuilder b(*this);
        b.Append(o);
        return b.ToAnnotatedString();
    }

    std::vector<Range<ParagraphStyle>> AnnotatedString::NormalizedParagraphStyles(const ParagraphStyle& defaultStyle) const {
        auto sorted = ParagraphStyles();
        std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
        std::vector<Range<ParagraphStyle>> result;
        int lastAdded = 0;
        std::vector<Range<ParagraphStyle>> stack;
        for (const auto& it : sorted) {
            Range<ParagraphStyle> current{ defaultStyle.Merge(it.item), it.start, it.end, {} };
            while (lastAdded < current.start && !stack.empty()) {
                const auto last = stack.back();
                if (current.start < last.end) {
                    result.push_back({ last.item, lastAdded, current.start, {} });
                    lastAdded = current.start;
                } else {
                    result.push_back({ last.item, lastAdded, last.end, {} });
                    lastAdded = last.end;
                    while (!stack.empty() && lastAdded == stack.back().end) stack.pop_back();
                }
            }
            if (lastAdded < current.start) {
                result.push_back({ defaultStyle, lastAdded, current.start, {} });
                lastAdded = current.start;
            }
            if (!stack.empty()) {
                const auto last = stack.back();
                if (last.start == current.start && last.end == current.end) {
                    stack.pop_back();
                    stack.push_back({ last.item.Merge(current.item), current.start, current.end, {} });
                } else if (last.start == last.end) {
                    result.push_back({ last.item, last.start, last.end, {} });   // zero length
                    stack.pop_back();
                    stack.push_back({ current.item, current.start, current.end, {} });
                } else if (last.end < current.end) {
                    // The constructor already rejects these; don't silently drop the style.
                    throw std::invalid_argument("Partially overlapping paragraph styles are not allowed");
                } else {
                    stack.push_back({ last.item.Merge(current.item), current.start, current.end, {} });
                }
            } else {
                stack.push_back(current);
            }
        }
        while (lastAdded <= m_Length && !stack.empty()) {
            const auto last = stack.back();
            result.push_back({ last.item, lastAdded, last.end, {} });
            lastAdded = last.end;
            while (!stack.empty() && lastAdded == stack.back().end) stack.pop_back();
        }
        if (lastAdded < m_Length) result.push_back({ defaultStyle, lastAdded, m_Length, {} });
        // An empty text still gets one (empty) paragraph.
        if (result.empty()) result.push_back({ defaultStyle, 0, 0, {} });
        return result;
    }

    // --- Builder -----------------------------------------------------------------------------

    AnnotatedStringBuilder& AnnotatedStringBuilder::Append(std::string_view text) {
        m_Text.append(text);
        m_Length += Utf16Length(text);
        return *this;
    }

    AnnotatedStringBuilder& AnnotatedStringBuilder::Append(const AnnotatedString& text) {
        const int start = m_Length;
        m_Text.append(text.Text());
        m_Length += text.Length();
        for (const auto& a : text.Annotations()) m_Annotations.push_back({ a.item, a.start + start, a.end + start, a.tag });
        return *this;
    }

    void AnnotatedStringBuilder::CloseTo(std::size_t depth) noexcept {
        while (m_Stack.size() > depth) {
            m_Annotations[std::size_t(m_Stack.back())].end = m_Length;
            m_Stack.pop_back();
        }
    }

    void AnnotatedStringBuilder::Pop() {
        if (m_Stack.empty()) throw std::logic_error("Nothing to pop from the annotation stack");
        CloseTo(m_Stack.size() - 1);
    }

    void AnnotatedStringBuilder::Pop(int index) {
        if (index < 0 || std::size_t(index) >= m_Stack.size()) throw std::out_of_range("Invalid annotation stack index");
        CloseTo(std::size_t(index));
    }

    AnnotatedString AnnotatedStringBuilder::ToAnnotatedString() const {
        std::vector<Range<Annotation>> out = m_Annotations;
        for (auto& a : out) if (a.end < 0) a.end = m_Length;   // still open: to the end
        return AnnotatedString(m_Text, std::move(out));
    }

    char16_t AnnotatedString::Get(int index) const {
        // Walks the code points, counting UTF-16 units, to the one holding `index`.
        const auto* t = reinterpret_cast<const unsigned char*>(m_Text.data());
        int n = 0;
        for (std::size_t i = 0; i < m_Text.size();) {
            std::uint32_t cp = t[i];
            const int extra = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : cp >= 0xC0 ? 1 : 0;
            cp &= extra == 3 ? 0x07u : extra == 2 ? 0x0Fu : extra == 1 ? 0x1Fu : 0x7Fu;
            for (int k = 1; k <= extra && i + std::size_t(k) < m_Text.size(); ++k) cp = (cp << 6) | (t[i + std::size_t(k)] & 0x3Fu);
            const int units = cp >= 0x10000 ? 2 : 1;
            if (index < n + units) {
                if (units == 1) return char16_t(cp);
                cp -= 0x10000;
                return index == n ? char16_t(0xD800 + (cp >> 10)) : char16_t(0xDC00 + (cp & 0x3FF));
            }
            n += units;
            i += std::size_t(extra + 1);
        }
        return 0;
    }

    namespace {
        bool SameAnnotationsWhere(const std::vector<Range<Annotation>>& a, const std::vector<Range<Annotation>>& b, bool draw) {
            auto skip = [draw](const Range<Annotation>& r) { return std::holds_alternative<DrawAnnotation>(r.item) != draw; };
            std::size_t i = 0, j = 0;
            for (;;) {
                while (i < a.size() && skip(a[i])) ++i;
                while (j < b.size() && skip(b[j])) ++j;
                if (i >= a.size() || j >= b.size()) return i >= a.size() && j >= b.size();
                if (!(a[i] == b[j])) return false;
                ++i;
                ++j;
            }
        }
    }

    bool AnnotatedString::HasSameLayoutAffectingAnnotations(const AnnotatedString& o) const {
        return SameAnnotationsWhere(m_Annotations, o.m_Annotations, false);
    }
    bool AnnotatedString::HasSameDrawAffectingAnnotations(const AnnotatedString& o) const {
        return SameAnnotationsWhere(m_Annotations, o.m_Annotations, true);
    }

    AnnotatedString AnnotatedString::MapAnnotations(const kiln::Function<Range<Annotation>(const Range<Annotation>&)>& transform) const {
        std::vector<Range<Annotation>> out;
        out.reserve(m_Annotations.size());
        for (const auto& r : m_Annotations) out.push_back(transform(r));
        return AnnotatedString(m_Text, std::move(out));
    }

    AnnotatedString AnnotatedString::FlatMapAnnotations(const kiln::Function<std::vector<Range<Annotation>>(const Range<Annotation>&)>& transform) const {
        std::vector<Range<Annotation>> out;
        for (const auto& r : m_Annotations) {
            auto more = transform(r);
            out.insert(out.end(), std::make_move_iterator(more.begin()), std::make_move_iterator(more.end()));
        }
        return AnnotatedString(m_Text, std::move(out));
    }

}
