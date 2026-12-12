#include "kiln/media/Tx3g.h"

#include "kiln/media/internal/SubtitleText.h"

#include <algorithm>
#include <stdexcept>
#include <string>

namespace kiln::media {

    namespace {
        constexpr std::uint32_t kTypeStyl = 0x7374796c, kTypeTbox = 0x74626f78;
        constexpr int kSizeAtomHeader = 8, kSizeShort = 2, kSizeStyleRecord = 12;
        constexpr int kFontFaceBold = 0x0001, kFontFaceItalic = 0x0002, kFontFaceUnderline = 0x0004;
        constexpr int kDefaultFontFace = 0;
        constexpr std::uint32_t kDefaultColor = 0xFFFFFFFFu;   // Color.WHITE as the parser compares it
        constexpr float kDefaultVerticalPlacement = 0.85f;

        // ParsableByteArray over the sample: big-endian reads that check what is left
        // (checkArgument: IllegalArgumentException).
        struct Reader {
            std::span<const std::uint8_t> data;
            std::size_t position = 0;
            std::size_t Left() const { return position < data.size() ? data.size() - position : 0; }
            void Require(std::size_t n) const {
                if (Left() < n) throw std::invalid_argument("tx3g sample is truncated");
            }
            int UnsignedByte() { Require(1); return data[position++]; }
            int UnsignedShort() { Require(2); const int v = (data[position] << 8) | data[position + 1]; position += 2; return v; }
            std::uint32_t Int() {
                Require(4);
                const std::uint32_t v = (std::uint32_t(data[position]) << 24) | (std::uint32_t(data[position + 1]) << 16) |
                                        (std::uint32_t(data[position + 2]) << 8) | std::uint32_t(data[position + 3]);
                position += 4;
                return v;
            }
            void Skip(std::size_t n) { Require(n); position += n; }
        };

        // readSubtitleText: the length, then UTF-8 or (after a byte order mark) UTF-16, as Java
        // decodes it (malformed input becomes U+FFFD).
        std::u16string ReadSubtitleText(Reader& r) {
            r.Require(kSizeShort);
            const int textLength = r.UnsignedShort();
            if (textLength == 0) return {};
            r.Require(std::size_t(textLength));
            std::span<const std::uint8_t> bytes = r.data.subspan(r.position, std::size_t(textLength));
            r.position += std::size_t(textLength);
            enum class Charset { Utf8, Utf16Be, Utf16Le } charset = Charset::Utf8;
            if (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) bytes = bytes.subspan(3);
            else if (bytes.size() >= 2 && bytes[0] == 0xFE && bytes[1] == 0xFF) { charset = Charset::Utf16Be; bytes = bytes.subspan(2); }
            else if (bytes.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE) { charset = Charset::Utf16Le; bytes = bytes.subspan(2); }
            if (charset == Charset::Utf8) return detail::Utf8To16(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
            std::u16string text;
            for (std::size_t i = 0; i + 1 < bytes.size(); i += 2)
                text.push_back(charset == Charset::Utf16Be ? char16_t((bytes[i] << 8) | bytes[i + 1]) : char16_t(bytes[i] | (bytes[i + 1] << 8)));
            if (bytes.size() % 2) text.push_back(u'�');
            return text;
        }

        // attachFontFace: only when it differs from the default.
        void AttachFontFace(detail::Spannable& text, int fontFace, int defaultFontFace, int start, int end) {
            if (fontFace == defaultFontFace) return;
            const bool bold = fontFace & kFontFaceBold, italic = fontFace & kFontFaceItalic, underline = fontFace & kFontFaceUnderline;
            if (bold || italic)
                text.SetSpan({ .kind = detail::Span::Kind::Style, .style = (bold ? detail::Span::kStyleBold : 0) | (italic ? detail::Span::kStyleItalic : 0) },
                             start, end);
            if (underline) text.SetSpan({ .kind = detail::Span::Kind::Underline }, start, end);
            if (!underline && !bold && !italic) text.SetSpan({ .kind = detail::Span::Kind::Style, .style = 0 }, start, end);   // Typeface.NORMAL
        }
        // attachColor: RGBA in the sample, ARGB in the span.
        void AttachColor(detail::Spannable& text, std::uint32_t colorRgba, std::uint32_t defaultColorRgba, int start, int end) {
            if (colorRgba == defaultColorRgba) return;
            text.SetSpan({ .kind = detail::Span::Kind::Foreground, .color = ((colorRgba & 0xFF) << 24) | (colorRgba >> 8) }, start, end);
        }
    }

    Tx3gParser::Tx3gParser(const std::vector<std::vector<std::uint8_t>>& init) {
        if (init.size() == 1 && (init[0].size() == 48 || init[0].size() == 53)) {
            const auto& b = init[0];
            m_DefaultFontFace = std::int8_t(b[24]);
            m_DefaultColorRgba = (std::uint32_t(b[26]) << 24) | (std::uint32_t(b[27]) << 16) | (std::uint32_t(b[28]) << 8) | std::uint32_t(b[29]);
            const std::string fontFamily(reinterpret_cast<const char*>(b.data()) + 43, b.size() - 43);
            m_DefaultSerif = fontFamily == "Serif";
            m_CalculatedVideoTrackHeight = 20 * std::int8_t(b[25]);
            m_CustomVerticalPlacement = (b[0] & 0x20) != 0;
            if (m_CustomVerticalPlacement) {
                const int requested = (b[10] << 8) | b[11];
                m_DefaultVerticalPlacement = std::clamp(float(requested) / float(m_CalculatedVideoTrackHeight), 0.0f, 0.95f);
            } else {
                m_DefaultVerticalPlacement = kDefaultVerticalPlacement;
            }
        } else {
            m_DefaultFontFace = kDefaultFontFace;
            m_DefaultColorRgba = kDefaultColor;
            m_DefaultSerif = false;
            m_CustomVerticalPlacement = false;
            m_DefaultVerticalPlacement = kDefaultVerticalPlacement;
            m_CalculatedVideoTrackHeight = -1;
        }
    }

    void Tx3gParser::Parse(std::span<const std::uint8_t> data, const SubtitleOutputOptions&, const kiln::Function<void(CuesWithTiming)>& output) {
        Reader r{ data };
        std::u16string cueText = ReadSubtitleText(r);
        if (cueText.empty()) {
            output(CuesWithTiming({}, kTimeUnset, kTimeUnset));
            return;
        }
        detail::Spannable text{ std::move(cueText), {} };
        const int length = text.Length();
        // The defaults first; the style records override them where they overlap.
        AttachFontFace(text, m_DefaultFontFace, kDefaultFontFace, 0, length);
        AttachColor(text, m_DefaultColorRgba, kDefaultColor, 0, length);
        if (m_DefaultSerif) text.SetSpan({ .kind = detail::Span::Kind::Typeface, .value = "serif" }, 0, length);
        float verticalPlacement = m_DefaultVerticalPlacement;
        while (r.Left() >= std::size_t(kSizeAtomHeader)) {
            const std::size_t position = r.position;
            const std::uint32_t atomSize = r.Int();
            const std::uint32_t atomType = r.Int();
            if (atomType == kTypeStyl) {
                r.Require(kSizeShort);
                const int count = r.UnsignedShort();
                for (int i = 0; i < count; ++i) {
                    r.Require(kSizeStyleRecord);
                    const int start = r.UnsignedShort();
                    int end = r.UnsignedShort();
                    r.Skip(2);   // font identifier
                    const int fontFace = r.UnsignedByte();
                    r.Skip(1);   // font size
                    const std::uint32_t colorRgba = r.Int();
                    end = std::min(end, length);   // offsets past the text (byte offsets) are truncated
                    if (start >= end) continue;
                    AttachFontFace(text, fontFace, m_DefaultFontFace, start, end);
                    AttachColor(text, colorRgba, m_DefaultColorRgba, start, end);
                }
            } else if (atomType == kTypeTbox && m_CustomVerticalPlacement) {
                r.Require(kSizeShort);
                const int requested = r.UnsignedShort();
                verticalPlacement = std::clamp(float(requested) / float(m_CalculatedVideoTrackHeight), 0.0f, 0.95f);
            }
            // setPosition rejects a box past the sample; a box smaller than its header would
            // read the same header forever (upstream hangs there), so it is rejected too.
            if (atomSize < std::uint32_t(kSizeAtomHeader) || atomSize > data.size() - position)
                throw std::invalid_argument("tx3g box size out of range");
            r.position = position + atomSize;
        }
        Cue cue;
        cue.text = detail::ToAnnotatedString(text);
        cue.line = verticalPlacement;
        cue.lineType = Cue::kLineTypeFraction;
        cue.lineAnchor = Cue::kAnchorTypeStart;
        output(CuesWithTiming({ std::move(cue) }, kTimeUnset, kTimeUnset));
    }

}
