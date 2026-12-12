#include "Check.h"
#include "kiln/media/Vobsub.h"

using namespace kiln::media;

namespace {
    VobsubParser Parser(std::string_view idx = "# VobSub index file\r\nsize: 48x16\r\npalette: 000000, FF9999, ff00ff, FFFFFF\r\n") {
        return VobsubParser({ std::vector<std::uint8_t>(idx.begin(), idx.end()) });
    }

    // DVD subpicture: 24x4 at (12, 4). Each field contains two rows. The even rows use
    // one-, two-, three- and four-nibble runs; the odd field needs byte alignment after row 1.
    const std::vector<std::uint8_t> kSpu = {
        0x00, 0x2e, 0x00, 0x0f,                   // length and control table offset
        0x51, 0xe0, 0x41, 0x00, 0x03,             // even field
        0xde, 0x90, 0x00, 0x00, 0x00, 0x03,       // odd field
        0x00, 0x02, 0x00, 0x28,                   // 20 ms, next sequence at 40
        0x00, 0x01, 0x03, 0x32, 0x10,             // force start (ignored), start, colours
        0x04, 0xf8, 0xf0,                         // alpha
        0x05, 0x00, 0xc0, 0x23, 0x00, 0x40, 0x07, // inclusive area x=12..35, y=4..7
        0x06, 0x00, 0x04, 0x00, 0x09, 0xff,       // field offsets and command terminator
        0x00, 0x0d, 0x00, 0x28, 0x02, 0xff,       // 130 ms stop, sequence points to itself
    };

    CuesWithTiming Sample(VobsubParser& parser, std::span<const std::uint8_t> data) {
        auto output = parser.ParseAll(data);
        CHECK_EQ(output.size(), 1u);
        return output.empty() ? CuesWithTiming({}, kTimeUnset, kTimeUnset) : std::move(output[0]);
    }

    void CheckCue(const CuesWithTiming& packet) {
        CHECK_EQ(packet.startTimeUs, 20'000);
        CHECK_EQ(packet.durationUs, 110'000);
        CHECK_EQ(packet.endTimeUs, 130'000);
        CHECK_EQ(packet.cues.size(), 1u);
        if (packet.cues.empty()) return;
        const Cue& cue = packet.cues[0];
        CHECK(cue.bitmap);
        CHECK_EQ(cue.bitmap.Width(), 24);
        CHECK_EQ(cue.bitmap.Height(), 4);
        CHECK_EQ(cue.position, 0.25f);
        CHECK_EQ(cue.line, 0.25f);
        CHECK_EQ(cue.size, 0.5f);
        CHECK_EQ(cue.bitmapHeight, 0.25f);
        CHECK_EQ(cue.positionAnchor, Cue::kAnchorTypeStart);
        CHECK_EQ(cue.lineAnchor, Cue::kAnchorTypeStart);
        CHECK_EQ(cue.lineType, Cue::kLineTypeFraction);
    }
}

TEST(VobsubParserInterlacedSpuAndZlib) {
    auto parser = Parser();
    CHECK(parser.GetCueReplacementBehavior() == CueReplacementBehavior::Replace);
    CheckCue(Sample(parser, kSpu));
    constexpr std::uint8_t compressed[] = {
        0x78, 0x9c, 0x63, 0xd0, 0x63, 0xe0, 0x0f, 0x7c, 0xe0, 0xc8, 0xc0, 0x7c,
        0x6f, 0x02, 0x03, 0x03, 0x03, 0x33, 0x03, 0x13, 0x83, 0x06, 0x03, 0x23,
        0xb3, 0x91, 0x00, 0xcb, 0x8f, 0x0f, 0xac, 0x0c, 0x07, 0x94, 0x19, 0x1c,
        0xd8, 0xd9, 0x18, 0x58, 0x18, 0x38, 0xff, 0x33, 0xf0, 0x32, 0x68, 0x30,
        0xfd, 0x07, 0x00, 0xca, 0x6b, 0x08, 0xf7,
    };
    CheckCue(Sample(parser, compressed));
    CHECK(Sample(parser, std::span{ compressed }.first(sizeof(compressed) - 1)).cues.empty());
}

TEST(VobsubParserCoordinatesAndTimingUseIdxAndControlDates) {
    auto parser = Parser("size: 48x16\nsize: overflowx9\npalette: 112233, bad_colour");
    // Invalid colour is black, palette indices outside the palette fall back to entry zero,
    // and a malformed size line does not replace the preceding good one.
    CheckCue(Sample(parser, kSpu));
    auto noPalette = Parser("size: 48x16");
    auto noPlane = Parser("size: 48x0\npalette: 123456");
    CHECK(Sample(noPalette, kSpu).cues.empty());
    CHECK(Sample(noPlane, kSpu).cues.empty());
    auto data = kSpu;
    data[20] = 0; // no normal START command
    auto packet = Sample(parser, data);
    CHECK_EQ(packet.startTimeUs, kTimeUnset);
    CHECK_EQ(packet.durationUs, 130'000);
    CHECK_EQ(packet.cues.size(), 1u);
    data = kSpu;
    data[44] = 0; // no STOP command
    packet = Sample(parser, data);
    CHECK_EQ(packet.startTimeUs, 20'000);
    CHECK_EQ(packet.durationUs, kTimeUnset);
    CHECK_EQ(packet.cues.size(), 1u);
    data = kSpu;
    data[41] = 1; // stop date precedes start date: use the stop date as duration
    packet = Sample(parser, data);
    CHECK_EQ(packet.durationUs, 10'000);
}

TEST(VobsubParserRejectsTruncatedRleAndControlLinks) {
    auto parser = Parser();
    auto data = kSpu;
    data[38] = 14; // odd field has only one byte before controls, not a whole two-field image
    auto packet = Sample(parser, data);
    CHECK(packet.cues.empty());
    CHECK_EQ(packet.startTimeUs, 20'000); // well-formed timing is still delivered
    CHECK_EQ(packet.durationUs, 110'000);
    data = kSpu;
    data[43] = 15; // a backwards control link would loop in a naive traversal
    packet = Sample(parser, data);
    CHECK_EQ(packet.durationUs, kTimeUnset);
    data[18] = 16; // next sequence starts inside the current sequence's own header
    CHECK(Sample(parser, data).cues.empty());
    data = kSpu;
    data[21] = 4; // ALPHA before COLORS stops this command sequence
    CHECK(Sample(parser, data).cues.empty());
    CHECK(Sample(parser, std::span{ kSpu }.first(kSpu.size() - 1)).cues.empty());
    CHECK(Sample(parser, {}).cues.empty());
    CheckCue(Sample(parser, kSpu));
}
