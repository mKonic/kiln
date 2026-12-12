#include "Check.h"
#include "kiln/media/Dvb.h"

using namespace kiln::media;

namespace {
    using Bytes = std::vector<std::uint8_t>;
    constexpr int kCompositionPage = 0x111, kAncillaryPage = 0x222;

    void U16(Bytes& bytes, int value) {
        bytes.insert(bytes.end(), { std::uint8_t(value >> 8), std::uint8_t(value) });
    }
    void Segment(Bytes& out, int type, int page, const Bytes& data) {
        out.insert(out.end(), { 0x0f, std::uint8_t(type) });
        U16(out, page);
        U16(out, int(data.size()));
        out.insert(out.end(), data.begin(), data.end());
    }
    Bytes Page(int version, int state, int region, int x, int y) {
        Bytes data{ 5, std::uint8_t((version << 4) | (state << 2)), std::uint8_t(region), 0 };
        U16(data, x);
        U16(data, y);
        return data;
    }
    Bytes Region(int id, int depth, int width, int height) {
        Bytes data{ std::uint8_t(id), 0x08 }; // fill
        U16(data, width);
        U16(data, height);
        data.insert(data.end(), { std::uint8_t(depth << 2), 7, 0x15, 0x54 }); // depth, CLUT, fills
        data.insert(data.end(), { 1, 0, 0, 1, 0, 0 }); // object 0x100 at (1, 0)
        return data;
    }
    Bytes Object(const Bytes& even, const Bytes& odd = {}) {
        Bytes data{ 1, 0, 0 }; // object 0x100, pixel coded
        U16(data, int(even.size()));
        U16(data, int(odd.size()));
        data.insert(data.end(), even.begin(), even.end());
        data.insert(data.end(), odd.begin(), odd.end());
        return data;
    }
    std::vector<Cue> Read(DvbParser& parser, const Bytes& data) {
        auto output = parser.ParseAll(data);
        CHECK_EQ(output.size(), 1u);
        if (output.empty()) return {};
        CHECK_EQ(output[0].startTimeUs, kTimeUnset);
        CHECK_EQ(output[0].durationUs, kTimeUnset);
        return std::move(output[0].cues);
    }
}

TEST(DvbParserMaintainsTheDisplayPageAndRegionState) {
    DvbParser parser({ { 0x01, 0x11, 0x02, 0x22 } });
    CHECK(parser.GetCueReplacementBehavior() == CueReplacementBehavior::Replace);
    Bytes sample;
    Segment(sample, 0x10, kCompositionPage, Page(0, 0, 2, 8, 12)); // no acquisition yet
    Segment(sample, 0x11, kCompositionPage, Region(2, 1, 12, 4));
    CHECK(Read(parser, sample).empty());

    sample.clear();
    Segment(sample, 0x14, kCompositionPage, { 8, 0, 64, 0, 64, 0, 8, 0, 40, 0, 4, 0, 28 });
    Segment(sample, 0x10, kCompositionPage, Page(1, 1, 2, 8, 12)); // acquired
    Segment(sample, 0x11, kCompositionPage, Region(2, 1, 16, 16));
    const auto acquired = Read(parser, sample);
    CHECK_EQ(acquired.size(), 1u);
    if (!acquired.empty()) {
        const auto& cue = acquired[0];
        CHECK_EQ(cue.bitmap.Width(), 16);
        CHECK_EQ(cue.bitmap.Height(), 16); // the display window clips painting, not the cue box
        CHECK_EQ(cue.position, 0.25f);
        CHECK_EQ(cue.line, 0.25f);
        CHECK_EQ(cue.size, 0.25f);
        CHECK_EQ(cue.bitmapHeight, 0.25f);
        CHECK_EQ(cue.positionAnchor, Cue::kAnchorTypeStart);
        CHECK_EQ(cue.lineAnchor, Cue::kAnchorTypeStart);
        CHECK_EQ(cue.lineType, Cue::kLineTypeFraction);
    }

    sample.clear();
    Segment(sample, 0x10, kCompositionPage, Page(1, 0, 2, 24, 12)); // same version: ignored
    auto same = Read(parser, sample);
    CHECK(same.size() == 1 && same[0].position == 0.25f);
    sample.clear();
    Segment(sample, 0x10, kCompositionPage, Page(2, 0, 2, 24, 12)); // new version, retain region
    auto moved = Read(parser, sample);
    CHECK(moved.size() == 1 && moved[0].position == 0.5f);

    sample.clear();
    Segment(sample, 0x10, kCompositionPage, Page(3, 2, 2, 8, 12)); // mode change clears region
    CHECK(Read(parser, sample).empty());
    parser.Reset();
    sample.clear();
    Segment(sample, 0x11, kCompositionPage, Region(2, 1, 16, 16));
    CHECK(Read(parser, sample).empty());
}

TEST(DvbParserDecodesFieldsAtAllDepthsWithAncillaryDefinitions) {
    DvbParser parser({ { 0x01, 0x11, 0x02, 0x22 } });
    const Bytes top{ 0x20, 0x03, 0x8f,             // 2 -> 4
                     0x21, 0, 1, 0xff, 0x88,      // 2 -> 8 (unsigned CLUT entries)
                     0x10, 0x60, 0, 0xf0,        // 2-bit runs, next even line
                     0x11, 0xf0, 0,              // 4-bit runs
                     0x12, 0xfd, 0, 0x82, 0x80, 0, 0 }; // 8-bit runs
    Bytes odd{ 0x22 }; // 4 -> 8 table, then a 4-bit run and end of code string
    for (int i = 0; i < 16; ++i) odd.push_back(0x80 + i);
    odd.insert(odd.end(), { 0x11, 0x70, 0 });
    for (int depth : { 1, 2, 3 }) {
        Bytes sample;
        Segment(sample, 0x10, kCompositionPage, Page(depth, 1, 3, 7, 5));
        Segment(sample, 0x12, kAncillaryPage, { 7, 0, 1, 0x81, 180, 140, 110, 10, // 2-bit full range
                                               2, 0x40, 0xfe, 0x03,             // 4-bit reduced range
                                               0x80, 1, 60, 170, 90, 0 });      // 8-bit full range
        Segment(sample, 0x13, kAncillaryPage, Object(top, depth == 2 ? Bytes{} : odd)); // repeat top when bottom absent
        Segment(sample, 0x11, kCompositionPage, Region(3, depth, 16, 4));
        auto cues = Read(parser, sample);
        CHECK_EQ(cues.size(), 1u);
        if (cues.empty()) continue;
        CHECK(cues[0].bitmap && cues[0].bitmap.Width() == 16 && cues[0].bitmap.Height() == 4);
        CHECK_EQ(cues[0].position, 7.0f / 719);
        CHECK_EQ(cues[0].line, 5.0f / 575);
    }
}

TEST(DvbParserBoundsBadSegmentsToTheirDeclaredPayload) {
    CHECK_THROWS(DvbParser({ { 1, 2 } }));
    DvbParser parser({ { 0x01, 0x11, 0x02, 0x22 } });
    Bytes sample;
    Segment(sample, 0x10, kCompositionPage, Page(1, 1, 2, 16, 10));
    Segment(sample, 0x11, kCompositionPage, Region(2, 2, 16, 4));
    auto cues = Read(parser, sample);
    CHECK(cues.size() == 1 && cues[0].bitmap.Width() == 16);
    sample.clear();
    Segment(sample, 0x11, kCompositionPage, { 2, 8, 0 }); // truncated region: keep prior one
    Segment(sample, 0x13, kCompositionPage, { 1, 0, 0, 0, 3, 0, 2, 0 }); // bad field length
    Segment(sample, 0x12, kCompositionPage, { 7, 0, 1, 1, 10 }); // partial CLUT entry
    Segment(sample, 0x13, kCompositionPage, Object({ 0x11 })); // field ends within RLE
    Segment(sample, 0x10, kAncillaryPage, Page(2, 1, 4, 0, 0)); // wrong page
    Segment(sample, 0x11, kCompositionPage, Region(2, 2, 8, 4)); // next valid segment still read
    sample.insert(sample.end(), { 0x0f, 0x10, 0x01, 0x11, 0, 3, 1 }); // incomplete final segment
    cues = Read(parser, sample);
    CHECK(cues.size() == 1 && cues[0].bitmap.Width() == 8);
}
