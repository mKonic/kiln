// media3's Tx3gParserTest over its sample files (media/tx3g), embedded as bytes.
#include "Check.h"
#include "kiln/media/Tx3g.h"

#include <cmath>
#include <vector>

using namespace kiln::media;
using kiln::text::AnnotatedString;
using kiln::text::SpanStyle;

namespace {
    const std::vector<std::uint8_t> kInitialization = { 0x20, 0x00, 0x00, 0x00, 0x01, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x30, 0x00, 0x00, 0x00, 0x3c, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x07, 0x18, 0xff, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x12, 0x66, 0x74, 0x61, 0x62, 0x00, 0x01, 0x00, 0x01, 0x05, 0x53, 0x65, 0x72, 0x69, 0x66 };
    const std::vector<std::uint8_t> kInitializationAllDefaults = { 0x00, 0x00, 0x00, 0x00, 0x01, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x3c, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x18, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x17, 0x66, 0x74, 0x61, 0x62, 0x00, 0x01, 0x00, 0x01, 0x0a, 0x53, 0x61, 0x6e, 0x73, 0x2d, 0x53, 0x65, 0x72, 0x69, 0x66 };
    const std::vector<std::uint8_t> kNoSubtitle = { 0x00, 0x00 };
    const std::vector<std::uint8_t> kSampleJustText = { 0x00, 0x07, 0x43, 0x43, 0x20, 0x54, 0x65, 0x73, 0x74 };
    const std::vector<std::uint8_t> kSampleUtf16BeNoStyl = { 0x00, 0x06, 0xfe, 0xff, 0x4f, 0x60, 0x59, 0x7d };
    const std::vector<std::uint8_t> kSampleUtf16LeNoStyl = { 0x00, 0x06, 0xff, 0xfe, 0x60, 0x4f, 0x7d, 0x59 };
    const std::vector<std::uint8_t> kSampleWithMultipleStyl = { 0x00, 0x0d, 0x4c, 0x69, 0x6e, 0x65, 0x20, 0x32, 0x0a, 0x4c, 0x69, 0x6e, 0x65, 0x20, 0x33, 0x00, 0x00, 0x00, 0x2e, 0x73, 0x74, 0x79, 0x6c, 0x00, 0x03, 0x00, 0x00, 0x00, 0x05, 0x00, 0x01, 0x02, 0x18, 0x00, 0xff, 0x00, 0xff, 0x00, 0x06, 0x00, 0x06, 0x00, 0x01, 0x04, 0x18, 0xff, 0xff, 0xff, 0xff, 0x00, 0x07, 0x00, 0x0c, 0x00, 0x01, 0x04, 0x18, 0x00, 0xff, 0x00, 0xff };
    const std::vector<std::uint8_t> kSampleWithOtherExtension = { 0x00, 0x07, 0x43, 0x43, 0x20, 0x54, 0x65, 0x73, 0x74, 0x00, 0x00, 0x00, 0x08, 0x66, 0x72, 0x63, 0x64, 0x00, 0x00, 0x00, 0x16, 0x73, 0x74, 0x79, 0x6c, 0x00, 0x01, 0x00, 0x00, 0x00, 0x06, 0x00, 0x01, 0x01, 0x18, 0x00, 0xff, 0x00, 0xff };
    const std::vector<std::uint8_t> kSampleWithStyl = { 0x00, 0x07, 0x43, 0x43, 0x20, 0x54, 0x65, 0x73, 0x74, 0x00, 0x00, 0x00, 0x16, 0x73, 0x74, 0x79, 0x6c, 0x00, 0x01, 0x00, 0x00, 0x00, 0x06, 0x00, 0x01, 0x07, 0x18, 0x00, 0xff, 0x00, 0xff };
    const std::vector<std::uint8_t> kSampleWithStylAllDefaults = { 0x00, 0x07, 0x43, 0x43, 0x20, 0x54, 0x65, 0x73, 0x74, 0x00, 0x00, 0x00, 0x16, 0x73, 0x74, 0x79, 0x6c, 0x00, 0x01, 0x00, 0x00, 0x00, 0x06, 0x00, 0x01, 0x00, 0x18, 0xff, 0xff, 0xff, 0xff };
    const std::vector<std::uint8_t> kSampleWithStylEndTooLarge = { 0x00, 0x07, 0x43, 0x43, 0x20, 0xf0, 0x9f, 0x99, 0x82, 0x00, 0x00, 0x00, 0x16, 0x73, 0x74, 0x79, 0x6c, 0x00, 0x01, 0x00, 0x00, 0x00, 0x06, 0x00, 0x01, 0x07, 0x18, 0x00, 0xff, 0x00, 0xff };
    const std::vector<std::uint8_t> kSampleWithStylStartTooLarge = { 0x00, 0x07, 0x43, 0x43, 0x20, 0xf0, 0x9f, 0x99, 0x82, 0x00, 0x00, 0x00, 0x16, 0x73, 0x74, 0x79, 0x6c, 0x00, 0x01, 0x00, 0x06, 0x00, 0x07, 0x00, 0x01, 0x07, 0x18, 0x00, 0xff, 0x00, 0xff };
    const std::vector<std::uint8_t> kSampleWithTbox = { 0x00, 0x07, 0x43, 0x43, 0x20, 0x54, 0x65, 0x73, 0x74, 0x00, 0x00, 0x00, 0x10, 0x74, 0x62, 0x6f, 0x78, 0x00, 0x5a, 0x00, 0x00, 0x00, 0x3c, 0x05, 0x00 };

    Cue ParseToSingleCue(Tx3gParser& parser, const std::vector<std::uint8_t>& bytes) {
        const auto all = parser.ParseAll(bytes);
        CHECK_EQ(all.size(), std::size_t(1));
        CHECK(all.size() == 1 && all[0].startTimeUs == kTimeUnset && all[0].durationUs == kTimeUnset && all[0].cues.size() == 1);
        return all.empty() || all[0].cues.empty() ? Cue{} : all[0].cues[0];
    }
    template<typename F> bool Has(const AnnotatedString& t, int start, int end, F&& match) {
        for (const auto& r : t.SpanStyles())
            if (r.start == start && r.end == end && match(r.item)) return true;
        return false;
    }
    bool NoSpans(const AnnotatedString& t) { return t.SpanStyles().empty(); }
    auto BoldItalic = [](const SpanStyle& s) { return s.fontWeight == kiln::text::FontWeight::Bold() && s.fontStyle == kiln::text::FontStyle::Italic; };
    auto Bold = [](const SpanStyle& s) { return s.fontWeight == kiln::text::FontWeight::Bold() && !s.fontStyle; };
    auto Italic = [](const SpanStyle& s) { return s.fontStyle == kiln::text::FontStyle::Italic && !s.fontWeight; };
    auto Underline = [](const SpanStyle& s) { return s.textDecoration == kiln::text::TextDecoration::Underline; };
    auto Fg = [](std::uint32_t c) { return [c](const SpanStyle& s) { return s.color == kiln::ui::Color(c); }; };
    auto Serif = [](const SpanStyle& s) { return s.fontFamily == kiln::text::FontFamily::Serif(); };
    constexpr std::uint32_t kGreen = 0xFF00FF00u, kRed = 0xFFFF0000u;
    bool FractionalLine(const Cue& c, float expected) {
        return c.lineType == Cue::kLineTypeFraction && c.lineAnchor == Cue::kAnchorTypeStart && std::abs(c.line - expected) < 1e-6f;
    }
}

TEST(Tx3gParserBasics) {
    Tx3gParser plain;
    CHECK(plain.GetCueReplacementBehavior() == CueReplacementBehavior::Replace);
    {   // parseNoSubtitle
        const auto all = plain.ParseAll(kNoSubtitle);
        CHECK(all.size() == 1 && all[0].cues.empty() && all[0].startTimeUs == kTimeUnset && all[0].durationUs == kTimeUnset && all[0].endTimeUs == kTimeUnset);
    }
    {   // parseJustText
        const Cue c = ParseToSingleCue(plain, kSampleJustText);
        CHECK(c.text.Text() == "CC Test" && NoSpans(c.text) && FractionalLine(c, 0.85f));
    }
    {   // parseWithStyl
        const Cue c = ParseToSingleCue(plain, kSampleWithStyl);
        CHECK(c.text.Text() == "CC Test" && Has(c.text, 0, 6, BoldItalic) && Has(c.text, 0, 6, Underline) && Has(c.text, 0, 6, Fg(kGreen)));
        CHECK(FractionalLine(c, 0.85f));
    }
    {   // parseWithStyl_startTooLarge_noSpanAdded: byte offsets past the UTF-16 text
        const Cue c = ParseToSingleCue(plain, kSampleWithStylStartTooLarge);
        CHECK(c.text.Text() == "CC \U0001F642" && NoSpans(c.text) && FractionalLine(c, 0.85f));
    }
    {   // parseWithStyl_endTooLarge_clippedToEndOfText
        const Cue c = ParseToSingleCue(plain, kSampleWithStylEndTooLarge);
        CHECK(c.text.Text() == "CC \U0001F642" && Has(c.text, 0, 5, BoldItalic) && Has(c.text, 0, 5, Underline) && Has(c.text, 0, 5, Fg(kGreen)));
    }
    {   // parseWithStylAllDefaults
        const Cue c = ParseToSingleCue(plain, kSampleWithStylAllDefaults);
        CHECK(c.text.Text() == "CC Test" && NoSpans(c.text) && FractionalLine(c, 0.85f));
    }
    {   // parseUtf16BeNoStyl, parseUtf16LeNoStyl
        const Cue be = ParseToSingleCue(plain, kSampleUtf16BeNoStyl), le = ParseToSingleCue(plain, kSampleUtf16LeNoStyl);
        CHECK(be.text.Text() == "\u4F60\u597D" && NoSpans(be.text) && FractionalLine(be, 0.85f));
        CHECK(le.text.Text() == "\u4F60\u597D" && NoSpans(le.text) && FractionalLine(le, 0.85f));
    }
    {   // parseWithMultipleStyl
        const Cue c = ParseToSingleCue(plain, kSampleWithMultipleStyl);
        CHECK(c.text.Text() == "Line 2\nLine 3" && Has(c.text, 0, 5, Italic) && Has(c.text, 7, 12, Underline));
        CHECK(Has(c.text, 0, 5, Fg(kGreen)) && Has(c.text, 7, 12, Fg(kGreen)) && FractionalLine(c, 0.85f));
    }
    {   // parseWithOtherExtension
        const Cue c = ParseToSingleCue(plain, kSampleWithOtherExtension);
        CHECK(c.text.Text() == "CC Test" && Has(c.text, 0, 6, Bold) && Has(c.text, 0, 6, Fg(kGreen)) && FractionalLine(c, 0.85f));
    }
}

TEST(Tx3gParserUsesTheSampleDescription) {
    {   // initializationDecodeWithStyl
        Tx3gParser parser({ kInitialization });
        const Cue c = ParseToSingleCue(parser, kSampleWithStyl);
        CHECK(c.text.Text() == "CC Test" && Has(c.text, 0, 7, BoldItalic) && Has(c.text, 0, 7, Underline) && Has(c.text, 0, 7, Serif));
        CHECK(Has(c.text, 0, 7, Fg(kRed)) && Has(c.text, 0, 6, Fg(kGreen)) && FractionalLine(c, 0.1f));
    }
    {   // initializationDecodeWithTbox
        Tx3gParser parser({ kInitialization });
        const Cue c = ParseToSingleCue(parser, kSampleWithTbox);
        CHECK(c.text.Text() == "CC Test" && Has(c.text, 0, 7, BoldItalic) && Has(c.text, 0, 7, Underline) && Has(c.text, 0, 7, Serif));
        CHECK(Has(c.text, 0, 7, Fg(kRed)) && FractionalLine(c, 0.1875f));
    }
    {   // initializationAllDefaultsDecodeWithStyl
        Tx3gParser parser({ kInitializationAllDefaults });
        const Cue c = ParseToSingleCue(parser, kSampleWithStyl);
        CHECK(c.text.Text() == "CC Test" && Has(c.text, 0, 6, BoldItalic) && Has(c.text, 0, 6, Underline) && Has(c.text, 0, 6, Fg(kGreen)));
        CHECK(FractionalLine(c, 0.85f));
    }
    // A box smaller than its header is rejected instead of looping.
    const std::vector<std::uint8_t> loop = { 0x00, 0x01, 'a', 0x00, 0x00, 0x00, 0x00, 's', 't', 'y', 'l' };
    Tx3gParser plain;
    CHECK_THROWS(plain.ParseAll(loop));
}
