#include "Check.h"
#include "kiln/media/stream/CeaTrackBuffer.h"
#include "kiln/media/stream/CeaTransport.h"
#include "kiln/media/stream/StreamUtil.h"

#include <bit>

using namespace kiln::media::stream;

namespace {
    using Bytes = std::vector<std::uint8_t>;
    void Append(Bytes& target, const Bytes& tail) { target.insert(target.end(), tail.begin(), tail.end()); }
    std::vector<Bytes> Extract(const Bytes& sample, CeaVideoCodec codec, int length = 0) {
        std::vector<Bytes> packets;
        ReadCeaVideoSample(sample, codec, [&](auto data) { packets.emplace_back(data.begin(), data.end()); }, length);
        return packets;
    }
}

TEST(CeaTransportReadsAvcGa94AndDirectvFromSeparateSeiMessages) {
    const Bytes sample{
        0, 0, 0, 1, 0x06, // AVC SEI
        0, 2, 0xab, 0xcd, // ignored buffering-period SEI
        4, 13, 0xb5, 0, 0x31, 'G', 'A', '9', '4', 3, 0x41, 0xff, 0xfc, 0x94, 0x29,
        4, 10, 0xb5, 0, 0x2f, 3, 5, 0x41, 0xff, 0xfd, 0x15, 0x29,
        0x80, 0, 0, 1, 0x61, 0x94, 0x29
    };
    CHECK_EQ(Extract(sample, CeaVideoCodec::Avc), std::vector<Bytes>({ { 0xfc, 0x94, 0x29 }, { 0xfd, 0x15, 0x29 } }));
}

TEST(CeaTransportUnescapesHevcAndSupportsMp4NalLengths) {
    Bytes sei{
        0x4e, 1, // HEVC prefix SEI with two-byte header
        0xff, 1, 0xff, 1 // type 256, size 256
    };
    sei.insert(sei.end(), 256, 8);
    Append(sei, Bytes{ 4, 16, 0xb5, 0, 0x31, 'G', 'A', '9', '4', 3, 0x42, 0xff,
                       0xfe, 0, 0, 3, 0xfe, 0x91, 0x92, 0x80 });
    const Bytes expect{ 0xfe, 0, 0, 0xfe, 0x91, 0x92 };
    auto annexB = Bytes{ 0, 0, 1 };
    Append(annexB, sei);
    CHECK_EQ(Extract(annexB, CeaVideoCodec::Hevc), std::vector<Bytes>({ expect }));
    Bytes sized{ 0, 3, 0x26, 1, 0xff, std::uint8_t(sei.size() >> 8), std::uint8_t(sei.size()) };
    Append(sized, sei);
    CHECK_EQ(Extract(sized, CeaVideoCodec::Hevc, 2), std::vector<Bytes>({ expect }));
    CHECK(Extract(sized, CeaVideoCodec::Avc, 2).empty());
    sized.pop_back();
    CHECK(Extract(sized, CeaVideoCodec::Hevc, 2).empty());
}

TEST(CeaTransportChecksMessageBoundariesAndMpeg2UserData) {
    const Bytes sample{
        0, 0, 1, 0xb2, 'G', 'A', '9', '4', 2, 0x41, 0xff, 0xfc, 0x94, 0x29, // wrong type
        0, 0, 1, 0xb2, 'G', 'A', '9', '4', 3, 0x01, 0xff, 0xfc, 0x94, 0x29, // process_cc_data_flag off
        0, 0, 1, 0xb2, 'G', 'A', '9', '4', 3, 0x42, 0xff, 0xfc, 0x94, 0x29, // only one of two triplets
        0, 0, 1, 0xb2, 'G', 'A', '9', '4', 3, 0x41, 0xff, 0xfc, 0x94, 0x29,
        0, 0, 1, 0x00, 0x42
    };
    CHECK_EQ(Extract(sample, CeaVideoCodec::Mpeg2), std::vector<Bytes>({ { 0xfc, 0x94, 0x29 } }));
    const Bytes sei{ 0, 0, 1, 6, 4, 11, 0xb5, 0, 0x31, 'G', 'A', '9', '4', 3, 0x41, 0xff, 0xfc,
                     0, 2, 0x94, 0x29, 0x80 }; // a short cc_data payload followed by another SEI
    CHECK(Extract(sei, CeaVideoCodec::Avc).empty());
    CHECK(Extract(Bytes{ 0, 0, 1, 6, 4, 0xff, 0xff }, CeaVideoCodec::Avc).empty());
}

TEST(CeaTransportRetainsUnselectedChannelsAndClearsAtDiscontinuities) {
    using namespace kiln::media;
    const auto parity = [](int v) { return std::uint8_t(v | ((std::popcount(unsigned(v)) % 2) ? 0 : 0x80)); };
    const auto triplet = [&](int field, int a, int b) { return Bytes{ std::uint8_t(0xfc + field), parity(a), parity(b) }; };
    const auto show = [&](int field, int a, int b) {
        auto msg = triplet(field, 0x14 + field, 0x29);
        Append(msg, triplet(field, a, b));
        return msg;
    };
    const auto text = [](const auto& group) {
        return group && group->cues.size() == 1 ? group->cues.front().text.Text() : std::string();
    };
    CeaTrackBuffer track({ Format{ .sampleMimeType = MimeTypes::APPLICATION_CEA608, .accessibilityChannel = 1 },
                           Format{ .sampleMimeType = MimeTypes::APPLICATION_CEA608, .accessibilityChannel = 3 } });
    track.Queue(200, triplet(0, 'B', 'B'));   // later PTS arrives first
    track.Queue(100, show(0, 'A', 'A'));
    track.Queue(100, show(1, 'C', 'C'));
    CHECK(!track.Advance(99, 0));
    CHECK_EQ(text(track.Advance(100, 0)), "AA");
    CHECK_EQ(text(track.Current(1)), "CC");
    CHECK(!track.Advance(200, 1));
    CHECK_EQ(text(track.Current(0)), "AABB");
    track.Queue(350, triplet(0, 'X', 'X'));
    track.Discontinuity(300);
    CHECK(!track.Advance(299, 0));
    const auto clear = track.Advance(300, 0);
    CHECK(clear && clear->startTimeUs == 300 && clear->cues.empty());
    CHECK(!track.Advance(350, 0));
    track.Queue(400, show(1, 'D', 'D'));
    CHECK_EQ(text(track.Advance(400, 1)), "DD");
    track.Reset();
    CHECK(!track.Current(1));
}
