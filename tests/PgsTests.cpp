#include "Check.h"
#include "kiln/media/Pgs.h"

#include <vector>

using namespace kiln::media;

namespace {
    using Bytes = std::vector<std::uint8_t>;

    void Segment(Bytes& sample, std::uint8_t type, const Bytes& payload = {}) {
        sample.insert(sample.end(), { type, std::uint8_t(payload.size() >> 8), std::uint8_t(payload.size()) });
        sample.insert(sample.end(), payload.begin(), payload.end());
    }

    Bytes Header() {
        Bytes sample;
        // 144x32 plane, with the picture at (36, 8), and one nonzero palette entry.
        Segment(sample, 0x16, { 0, 144, 0, 32, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 36, 0, 8 });
        Segment(sample, 0x14, { 0, 0, 1, 200, 140, 110, 180 });
        return sample;
    }

    void Picture(Bytes& sample, const Bytes& runs, std::size_t firstSize, int width = 72, int height = 2) {
        Bytes head = { 0, 1, 0, 0x80, 0, 0, std::uint8_t(runs.size() + 4),
                       std::uint8_t(width >> 8), std::uint8_t(width), std::uint8_t(height >> 8), std::uint8_t(height) };
        head.insert(head.end(), runs.begin(), runs.begin() + firstSize);
        Segment(sample, 0x15, head);
    }

    Bytes ValidSample() {
        // Line 1: literal, short default/coloured runs, long default run, end of line.
        // Line 2: long coloured run. Split the object in the middle of a run code.
        const Bytes runs = { 1, 0, 2, 0, 0x84, 1, 0, 0x40, 65, 0, 0, 0, 0xc0, 72, 1 };
        auto sample = Header();
        Picture(sample, runs, 5);
        Bytes tail = { 0, 1, 0, 0x40 };
        tail.insert(tail.end(), runs.begin() + 5, runs.end());
        Segment(sample, 0x15, tail);
        Segment(sample, 0x80);
        return sample;
    }

    void CheckSample(PgsParser& parser, std::span<const std::uint8_t> sample, std::size_t count) {
        const auto output = parser.ParseAll(sample);
        CHECK_EQ(output.size(), 1u);
        if (output.empty()) return;
        CHECK_EQ(output[0].cues.size(), count);
        CHECK_EQ(output[0].startTimeUs, kTimeUnset);
        CHECK_EQ(output[0].durationUs, kTimeUnset);
        CHECK_EQ(output[0].endTimeUs, kTimeUnset);
        for (const auto& cue : output[0].cues) {
            CHECK(cue.bitmap);
            CHECK_EQ(cue.bitmap.Width(), 72);
            CHECK_EQ(cue.bitmap.Height(), 2);
            CHECK_EQ(cue.position, 0.25f);
            CHECK_EQ(cue.positionAnchor, Cue::kAnchorTypeStart);
            CHECK_EQ(cue.line, 0.25f);
            CHECK_EQ(cue.lineType, Cue::kLineTypeFraction);
            CHECK_EQ(cue.lineAnchor, Cue::kAnchorTypeStart);
            CHECK_EQ(cue.size, 0.5f);
            CHECK_EQ(cue.bitmapHeight, 0.0625f);
            CHECK(cue.text.Text().empty());
        }
    }
}

TEST(PgsParserFragmentedPictures) {
    PgsParser parser;
    CHECK(parser.GetCueReplacementBehavior() == CueReplacementBehavior::Replace);
    const auto single = ValidSample();
    CheckSample(parser, single, 1);
    auto repeated = single;
    Segment(repeated, 0x17, { 1, 2, 3 }); // window/unknown segment is skipped
    Segment(repeated, 0x80); // a second end segment must not reuse the previous picture
    repeated.insert(repeated.end(), single.begin(), single.end());
    CheckSample(parser, repeated, 2);
    CheckSample(parser, {}, 0); // also reset between Parse calls
}

TEST(PgsParserInflatesSamplesAndFallsBackToOriginal) {
    // zlib stream of an unknown segment with 9000 zero bytes, then ValidSample().
    constexpr std::uint8_t compressed[] = {
        0x78, 0x9c, 0xed, 0xc8, 0xbb, 0x0d, 0x40, 0x00, 0x14, 0x40, 0xd1, 0xfb, 0x34, 0x54, 0x22, 0xf1,
        0xa9, 0x25, 0x14, 0xc6, 0xa0, 0x33, 0x8d, 0x19, 0x14, 0x4a, 0x85, 0x61, 0x0c, 0xa0, 0xb4, 0x15,
        0xad, 0x1d, 0xdc, 0x53, 0x9e, 0xa7, 0x1b, 0x90, 0x24, 0x49, 0x92, 0x24, 0x49, 0x92, 0x24, 0x49,
        0x92, 0x24, 0x49, 0x92, 0x7e, 0xa0, 0xa1, 0xe4, 0xa0, 0xfd, 0x56, 0x4f, 0x56, 0x91, 0x42, 0xdc,
        0xfb, 0x72, 0xd6, 0x14, 0x04, 0x2b, 0x94, 0xcc, 0x24, 0x41, 0xc2, 0x56, 0x93, 0x13, 0x8c, 0xc1,
        0x38, 0x01, 0xd7, 0x1c, 0x2b, 0xbc, 0xc2, 0xa7, 0x08, 0xdb,
    };
    PgsParser parser;
    CheckSample(parser, compressed, 1);
    CheckSample(parser, std::span{ compressed }.first(sizeof(compressed) - 1), 0);
    Bytes fallback = { 0x78, 0, 0 }; // zlib marker, but not a valid zlib stream
    const auto single = ValidSample();
    fallback.insert(fallback.end(), single.begin(), single.end());
    CheckSample(parser, fallback, 1);
}

TEST(PgsParserSkipsIncompleteAndInvalidPictures) {
    PgsParser parser;
    for (const auto& runs : { Bytes{ 0 }, Bytes{ 0, 0x40 }, Bytes{ 0, 0x82 },
                              Bytes{ 0, 3 }, Bytes{ 1 }, Bytes{ 0, 0 } }) {
        auto sample = Header();
        Picture(sample, runs, runs.size(), 2, 1);
        Segment(sample, 0x80);
        CheckSample(parser, sample, 0);
    }
    auto incomplete = Header();
    Picture(incomplete, { 1, 1 }, 1, 2, 1);
    Segment(incomplete, 0x80);
    CheckSample(parser, incomplete, 0);

    // Oversize dimension fields must not turn an incomplete object into a large raster allocation.
    auto huge = Header();
    Picture(huge, { 1 }, 1, 65535, 65535);
    Segment(huge, 0x80);
    CheckSample(parser, huge, 0);

    // Truncation stops parsing without dropping already emitted pictures.
    auto truncated = ValidSample();
    truncated.insert(truncated.end(), { 0x14, 0, 7, 0 });
    CheckSample(parser, truncated, 1);
}
