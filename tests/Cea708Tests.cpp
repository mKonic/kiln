// Includes cases from Media3 Cea708DecoderTest (Apache-2.0).
#include "Check.h"
#include "kiln/media/Cea708.h"

#include <cmath>

using namespace kiln::media;

namespace {
    using Bytes = std::vector<std::uint8_t>;
    void Append(Bytes& to, std::span<const std::uint8_t> data) { to.insert(to.end(), data.begin(), data.end()); }
    void Append(Bytes& to, std::string_view text) { to.insert(to.end(), text.begin(), text.end()); }
    Bytes Window(int index = 0, int rows = 11, bool visible = true, int priority = 0, int anchor = 0) {
        return { std::uint8_t(0x98 + index), std::uint8_t((visible ? 0x20 : 0) | priority), 0x80 | 50, 50,
                 std::uint8_t((anchor << 4) | (rows - 1)), 30, 0x09 };
    }
    Bytes Block(int service, const Bytes& data) {
        Bytes result{ std::uint8_t((std::min(service, 7) << 5) | data.size()) };
        if (service >= 7) result.push_back(std::uint8_t(service));
        Append(result, data);
        return result;
    }
    Bytes Packet(int seq, Bytes payload) {
        if (payload.size() % 2 == 0) payload.push_back(0);
        Bytes result{ 0xff, std::uint8_t((seq << 6) | (((payload.size() + 1) / 2) & 63)), payload.front() };
        for (std::size_t i = 1; i < payload.size(); i += 2)
            result.insert(result.end(), { 0xfe, payload[i], payload[i + 1] });
        result.insert(result.end(), { 0xfa, 0, 0 }); // invalid end triplet
        return result;
    }
    std::string Caption(const std::optional<CeaDecoderOutput>& out) {
        if (!out || out->endOfStream || out->cues.cues.size() != 1) return {};
        return out->cues.cues.front().text.Text();
    }
}

TEST(Cea708WindowDefinitionAndRowLock) {
    Cea708Decoder decoder(-1);
    auto first = Window();
    first.push_back(0x80); // CW0
    Append(first, "test subtitle");
    decoder.Queue(123, Packet(0, Block(1, first)));
    CHECK(!decoder.Dequeue(122));
    auto out = decoder.Dequeue(123);
    CHECK_EQ(Caption(out), "test subtitle");
    if (out && !out->cues.cues.empty()) {
        const auto& cue = out->cues.cues.front();
        CHECK_EQ(out->cues.startTimeUs, 123);
        CHECK_EQ(out->cues.durationUs, kTimeUnset);
        CHECK_EQ(cue.lineAnchor, Cue::kAnchorTypeStart);
        CHECK_EQ(cue.positionAnchor, Cue::kAnchorTypeStart);
        CHECK(std::abs(cue.line - (50.f / 99.f * 0.9f + 0.05f)) < 1e-6f);
        CHECK_EQ(cue.position, cue.line);
    }
    decoder.Reset();
    auto second = Window(0, 2); // lock flags are zero, but only two rows are kept
    second.push_back(0x80);
    Append(second, "row1\r\nrow2\r\nrow3\r\nrow4");
    decoder.Queue(456, Packet(1, Block(1, second)));
    CHECK_EQ(Caption(decoder.Dequeue(456)), "row3\nrow4");
}

TEST(Cea708PenLocationAddsNewlineOnlyWhenRowChanges) {
    for (bool explicitBreak : { false, true }) {
        Cea708Decoder decoder;
        auto data = Window();
        data.push_back(0x80);
        Append(data, "line1");
        if (explicitBreak) data.push_back(0x0d);
        data.insert(data.end(), { 0x92, std::uint8_t(explicitBreak ? 1 : 2), 0 });
        Append(data, "line2");
        decoder.Queue(0, Packet(0, Block(1, data)));
        CHECK_EQ(Caption(decoder.Dequeue(0)), "line1\nline2");
    }
}

TEST(Cea708SelectsAnExtendedServiceInAFragmentedPacket) {
    Cea708Decoder decoder(12);
    auto wrong = Window();
    Append(wrong, "other");
    auto right = Window();
    Append(right, "selected");
    auto blocks = Block(1, wrong);
    Append(blocks, Block(12, right));
    const auto packet = Packet(0, blocks);
    decoder.Queue(0, std::span(packet).first(12));
    CHECK(!decoder.Dequeue(99));
    decoder.Queue(100, std::span(packet).subspan(12));
    auto out = decoder.Dequeue(100);
    CHECK_EQ(Caption(out), "selected");
    CHECK(out && out->cues.startTimeUs == 100);
    decoder.Queue(110, Packet(1, Block(1, Bytes{ 0x8f })));
    CHECK(!decoder.Dequeue(110));
    decoder.Queue(120, Packet(2, Block(12, Bytes{ 0x8a, 1 }))); // HDW
    out = decoder.Dequeue(120);
    CHECK(out && !out->endOfStream && out->cues.cues.empty());
    decoder.Queue(130, Packet(3, Block(12, Bytes{ 0x89, 1 }))); // DSW
    CHECK_EQ(Caption(decoder.Dequeue(130)), "selected");
}

TEST(Cea708OrdersVisibleWindowsAndCarriesStyleAcrossRows) {
    Cea708Decoder decoder;
    auto low = Window(0, 5, true, 5);
    Append(low, "behind");
    auto high = Window(1, 5, true, 1, 7);
    high.insert(high.end(), { 0x90, 0, 0xc0, 0x91, 0x20, 0xca, 0, // italic/underline, red, transparent blue-ish background
                              0x97, 0x28, 0, 2, 0, 'A', 0x0d, 0x10, 0x25, 0x7f });
    auto blocks = Block(1, high);
    Append(blocks, Block(1, low));
    decoder.Queue(0, Packet(0, blocks));
    auto out = decoder.Dequeue(0);
    CHECK(out && out->cues.cues.size() == 2);
    if (out && out->cues.cues.size() == 2) {
        CHECK_EQ(out->cues.cues.front().text.Text(), "behind");
        const auto& cue = out->cues.cues.back();
        CHECK_EQ(cue.text.Text(), "A\n…♫");
        CHECK_EQ(cue.lineAnchor, Cue::kAnchorTypeEnd);
        CHECK_EQ(cue.positionAnchor, Cue::kAnchorTypeMiddle);
        CHECK(cue.textAlignment == Cue::Alignment::Center);
        CHECK(cue.windowColorSet && cue.windowColor == 0xffffff00u);
        int italic = 0, underline = 0, colors = 0;
        for (const auto& r : cue.text.SpanStyles()) {
            CHECK((r.start == 0 && r.end == 1) || (r.start == 2 && r.end == 4));
            italic += r.item.fontStyle == kiln::text::FontStyle::Italic;
            underline += r.item.textDecoration == kiln::text::TextDecoration::Underline;
            colors += r.item.color == kiln::ui::Color(0xffff0000u);
        }
        CHECK_EQ(italic, 2);
        CHECK_EQ(underline, 2);
        CHECK_EQ(colors, 2);
    }
}

TEST(Cea708BoundsTruncatedCommandsAndResetsOnSequenceDiscontinuity) {
    Cea708Decoder decoder;
    auto def = Window();
    Append(def, "first");
    decoder.Queue(0, Packet(0, Block(1, def)));
    CHECK_EQ(Caption(decoder.Dequeue(0)), "first");
    auto blocks = Block(1, Bytes{ 0x10, 0x90, 0x3f }); // missing extended-command payload
    Append(blocks, Block(1, Bytes{ '!' }));
    decoder.Queue(10, Packet(1, blocks));
    CHECK_EQ(Caption(decoder.Dequeue(10)), "first!");
    decoder.Queue(20, Packet(3, Block(1, Bytes{ 'X', 0x98, 0x20 }))); // incomplete DF0
    auto out = decoder.Dequeue(20);
    CHECK(out && out->cues.cues.empty());
    decoder.QueueEndOfStream();
    out = decoder.Dequeue(20);
    CHECK(out && out->endOfStream);
    decoder.Reset();
    decoder.Queue(30, Packet(0, Block(1, def)));
    CHECK_EQ(Caption(decoder.Dequeue(30)), "first");
}
