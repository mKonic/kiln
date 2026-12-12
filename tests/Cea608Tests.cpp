// Includes cases from Media3 Cea608DecoderTest (Apache-2.0).
#include "Check.h"
#include "kiln/media/Cea608.h"

#include <bit>

using namespace kiln::media;

namespace {
    using Bytes = std::vector<std::uint8_t>;
    constexpr int kField1 = 0xfc, kField2 = 0xfd;
    struct Pair { int a, b, header = kField1; };
    std::uint8_t Parity(int v) { return std::uint8_t((std::popcount(unsigned(v)) % 2 == 0 ? 0x80 : 0) | v); }
    Bytes Packets(std::initializer_list<Pair> words) {
        Bytes bytes;
        for (Pair p : words) bytes.insert(bytes.end(), { std::uint8_t(p.header), Parity(p.a), Parity(p.b) });
        return bytes;
    }
    Bytes Text(std::string_view line) {
        Bytes bytes;
        for (std::size_t i = 0; i < line.size(); i += 2)
            bytes.insert(bytes.end(), { kField1, Parity(line[i]), Parity(i + 1 < line.size() ? line[i + 1] : 0) });
        return bytes;
    }
    Bytes Join(Bytes a, const Bytes& b) { a.insert(a.end(), b.begin(), b.end()); return a; }
    std::string Caption(const std::optional<CeaDecoderOutput>& out) {
        if (!out || out->endOfStream || out->cues.cues.size() != 1) return {};
        return out->cues.cues[0].text.Text();
    }
}

TEST(Cea608PaintOnAndRollUpEmitAtSampleTime) {
    for (int mode : { 0x29, 0x25 }) {
        Cea608Decoder decoder;
        decoder.Queue(123, Join(Packets({ { 0x14, mode } }), Text("test subtitle, spa")));
        auto second = Text(mode == 0x29 ? "ns 2 samples" : "ns 3 samples");
        if (mode == 0x25) second = Join(Join(std::move(second), Packets({ { 0x14, 0x2d } })), Text("with n"));
        decoder.Queue(456, second);
        CHECK(!decoder.Dequeue(122));
        auto out = decoder.Dequeue(123);
        CHECK(out && out->cues.startTimeUs == 123 && out->cues.durationUs == kTimeUnset);
        CHECK_EQ(Caption(out), "test subtitle, spa");
        CHECK(!decoder.Dequeue(455));
        CHECK_EQ(Caption(decoder.Dequeue(456)), mode == 0x29 ? "test subtitle, spans 2 samples" : "test subtitle, spans 3 samples\nwith n");
        if (mode == 0x25) {
            decoder.Queue(789, Text("ewlines"));
            CHECK_EQ(Caption(decoder.Dequeue(789)), "test subtitle, spans 3 samples\nwith newlines");
        }
    }
}

TEST(Cea608FiltersFieldChannelAndNonCaptionServices) {
    const auto data = Packets({ { 0x14, 0x29 }, { 0x15, 0x29, kField2 }, { 'A', 'A' }, { 'B', 'B', kField2 },
                                { 0x1c, 0x29 }, { 'C', 'C' }, { 0x1d, 0x29, kField2 }, { 'D', 'D', kField2 },
                                { 0x14, 0x2a }, { 'X', 'X' }, { 0x15, 0x2b, kField2 }, { 'Y', 'Y', kField2 } });
    for (int channel = 1; channel <= 4; ++channel) {
        Cea608Decoder decoder(channel);
        decoder.Queue(100, data);
        CHECK_EQ(Caption(decoder.Dequeue(100)), std::vector<std::string>({ "AA", "CC", "BB", "DD" })[channel - 1]);
    }
}

TEST(Cea608PopOnRetainsStyledCaptionsUntilCleared) {
    Cea608Decoder decoder;
    decoder.Queue(0, Packets({ { 0x14, 0x20 }, { 0x10, 0x4f }, { 'A', 'e' }, { 0x12, 0x20 } }));
    CHECK(!decoder.Dequeue(0));
    decoder.Queue(1, Packets({ { 0x14, 0x2f }, { 0x14, 0x2f } }));
    auto out = decoder.Dequeue(1);
    CHECK_EQ(Caption(out), "AÁ");
    if (out && !out->cues.cues.empty()) {
        const auto& cue = out->cues.cues.front();
        CHECK_EQ(cue.line, -6.f);
        CHECK_EQ(cue.positionAnchor, Cue::kAnchorTypeStart);
        CHECK_EQ(cue.position, 0.1f);
        bool underline = false, italic = false;
        for (const auto& r : cue.text.SpanStyles()) {
            if (r.start == 0 && r.end == 2) {
                italic |= r.item.fontStyle == kiln::text::FontStyle::Italic;
                underline |= r.item.textDecoration == kiln::text::TextDecoration::Underline;
            }
        }
        CHECK(underline && italic);
    }
    decoder.Queue(2, Packets({ { 0x14, 0x2c } }));
    out = decoder.Dequeue(2);
    CHECK(out && out->cues.cues.empty());
}

TEST(Cea608Mp4ParityStuckTimeoutAndEndOfStream) {
    Cea608Decoder decoder(1, true);
    Bytes data{ Parity(0x14), Parity(0x29), Parity('H'), Parity('i') };
    decoder.Queue(100, data);
    CHECK_EQ(Caption(decoder.Dequeue(100)), "Hi");
    CHECK(!decoder.Dequeue(16'000'099));
    auto out = decoder.Dequeue(16'000'100);
    CHECK(out && out->cues.cues.empty() && out->cues.startTimeUs == 16'000'100);
    decoder.Reset();
    decoder.Queue(200, data);
    CHECK_EQ(Caption(decoder.Dequeue(200)), "Hi");
    decoder.Queue(300, Bytes{ std::uint8_t(Parity('x') ^ 0x80), Parity('y'), 7 });
    out = decoder.Dequeue(300);
    CHECK(out && out->cues.cues.empty());
    decoder.QueueEndOfStream();
    out = decoder.Dequeue(300);
    CHECK(out && out->endOfStream);
    CHECK(!decoder.Dequeue(300));
    CHECK_THROWS(Cea608Decoder(1, false, 15'999));
}

TEST(Cea608DrainsInTimeOrderBeforeEndOfStreamAndResumesAfterXds) {
    Cea608Decoder decoder(3, false, kTimeUnset);
    decoder.QueueEndOfStream();
    decoder.Queue(200, Packets({ { 0x15, 0x29, kField2 }, { 'C', 'C', kField2 } }));
    decoder.Queue(100, Packets({ { 0x15, 0x29, kField2 }, { 'A', 'A', kField2 } }));
    decoder.Queue(100, Packets({ { 'B', 'B', kField2 }, { 1, 1, kField2 }, { 'X', 'X', kField2 } }));
    CHECK_EQ(Caption(decoder.Dequeue(100)), "AA");
    CHECK_EQ(Caption(decoder.Dequeue(100)), "AABB");
    CHECK(!decoder.Dequeue(199));
    auto out = decoder.Dequeue(300);
    CHECK(out && out->cues.startTimeUs == 200);
    CHECK_EQ(Caption(out), "AABBCC");
    out = decoder.Dequeue(300);
    CHECK(out && out->endOfStream);
    CHECK(!decoder.Dequeue(999'000'000));
}
