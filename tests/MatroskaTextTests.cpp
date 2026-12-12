#include "Check.h"
#include "kiln/media/stream/MatroskaText.h"
#include "kiln/media/stream/RemoteMatroskaText.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <thread>

using namespace kiln::media;
using namespace kiln::media::stream;

namespace {
    using Bytes = std::vector<std::uint8_t>;

    Bytes Join(std::initializer_list<Bytes> pieces) {
        Bytes out;
        for (const auto& p : pieces) out.insert(out.end(), p.begin(), p.end());
        return out;
    }
    Bytes Ebml(std::uint32_t id, const Bytes& data, bool unknown = false) {
        Bytes out;
        for (int i = 24; i >= 0; i -= 8)
            if (!out.empty() || (id >> i)) out.push_back(std::uint8_t(id >> i));
        if (unknown) out.push_back(0xff);
        else {
            unsigned bytes = 1;
            while (data.size() >= (std::uint64_t(1) << (7 * bytes)) - 1) ++bytes;
            const auto size = (std::uint64_t(1) << (7 * bytes)) | data.size();
            for (unsigned i = bytes; i > 0; --i) out.push_back(std::uint8_t(size >> ((i - 1) * 8)));
        }
        out.insert(out.end(), data.begin(), data.end());
        return out;
    }
    Bytes Text(std::uint32_t id, std::string_view value) { return Ebml(id, Bytes(value.begin(), value.end())); }
    Bytes Track(int number, const char* codec, Bytes extra = {}) {
        return Ebml(0xae, Join({ Ebml(0xd7, { std::uint8_t(number) }), Ebml(0x83, { 17 }), Text(0x86, codec), extra }));
    }
    Bytes File(const Bytes& tracks, const Bytes& clusters) {
        return Join({ Ebml(0x1a45dfa3, Text(0x4282, "matroska")), Ebml(0x18538067, Join({
            Ebml(0x1549a966, Ebml(0x2ad7b1, { 0x0f, 0x42, 0x40 })), Ebml(0x1654ae6b, tracks), clusters }), true) });
    }
    Bytes Block(int number, int relativeTime, const Bytes& data, std::uint8_t flags = 0) {
        return Join({ Bytes{ std::uint8_t(0x80 | number), std::uint8_t(relativeTime >> 8), std::uint8_t(relativeTime), flags }, data });
    }
    Bytes TextBlock(int number, int relativeTime, int duration, std::string_view text) {
        return Ebml(0xa0, Join({ Ebml(0xa1, Block(number, relativeTime, Bytes(text.begin(), text.end()))),
                                 Ebml(0x9b, { std::uint8_t(duration >> 8), std::uint8_t(duration) }) }));
    }
    std::unique_ptr<MatroskaTextExtractor> Open(const Bytes& bytes, std::size_t& bytesRead) {
        return MatroskaTextExtractor::Open(bytes.size(), [&](std::uint64_t offset, std::span<std::uint8_t> buffer) {
            const auto n = std::min<std::size_t>({ std::size_t(bytes.size() - offset), buffer.size(), 137 });
            std::copy_n(bytes.begin() + std::size_t(offset), n, buffer.begin());
            bytesRead += n;
            return n;
        });
    }
    std::vector<CuesWithTiming> Read(MatroskaTextExtractor& m, std::size_t budget = 1) {
        std::vector<CuesWithTiming> cues;
        while (m.Scan(budget, [&](CuesWithTiming c) { cues.push_back(std::move(c)); })) {}
        return cues;
    }
}

TEST(MatroskaTextExtractsSubRipWithoutReadingVideoPayloads) {
    const Bytes data = File(Track(3, "S_TEXT/UTF8", Join({ Text(0x536e, "Subtitles"), Text(0x22b59c, "eng"), Ebml(0x55aa, { 1 }) })),
        Join({ Ebml(0x1f43b675, Join({ Ebml(0xe7, { 0, 100 }), Ebml(0xa3, Block(1, 0, Bytes(1 << 20))),
            TextBlock(3, -20, 1000, std::string_view("Hello\0Garbage", 13)), TextBlock(4, 15, 100, "Wrong track") }), true),
            Ebml(0x1f43b675, Join({ Ebml(0xe7, { 5, 0 }), TextBlock(3, 20, 250, "Later") })) }));
    std::size_t read = 0;
    auto mkv = Open(data, read);
    CHECK(mkv && mkv->Tracks().size() == 1);
    if (!mkv || mkv->Tracks().empty()) return;
    const auto& track = mkv->Tracks()[0];
    CHECK_EQ(track.number, 3u);
    CHECK(track.supported);
    CHECK_EQ(track.format.language, "en");
    CHECK_EQ(track.format.label, "Subtitles");
    CHECK_EQ(track.format.selectionFlags, kSelectionFlagDefault | kSelectionFlagForced);
    CHECK(mkv->Select(3));
    const auto cues = Read(*mkv);
    CHECK_EQ(cues.size(), 2u);
    if (cues.size() != 2) return;
    CHECK_EQ(cues[0].startTimeUs, 80'000);
    CHECK_EQ(cues[0].durationUs, 1'000'000);
    CHECK(cues[0].cues.size() == 1 && cues[0].cues[0].text.Text() == "Hello");
    CHECK_EQ(cues[1].startTimeUs, 1'300'000);
    CHECK(cues[1].cues.size() == 1 && cues[1].cues[0].text.Text() == "Later");
    CHECK(read < data.size() / 8);
    CHECK(mkv->Select(3));
    CHECK_EQ(Read(*mkv, 8).size(), 2u);
    CHECK(!mkv->Select(4));
    CHECK(Read(*mkv).empty());
}

TEST(MatroskaTextKeepsBitmapReplacementAndRejectsUnsupportedTracks) {
    const Bytes pgs{ 0x16, 0, 19, 0, 64, 0, 32, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 16, 0, 8,
                     0x14, 0, 7, 0, 0, 1, 255, 128, 128, 255,
                     0x15, 0, 12, 0, 1, 0, 0xc0, 0, 0, 5, 0, 1, 0, 1, 1,
                     0x80, 0, 0 };
    const auto compression = Ebml(0x6d80, Ebml(0x6240, Ebml(0x5034, {}))); // default zlib, as in Media3's PGS fixture
    const auto tracks = Join({ Track(3, "S_HDMV/PGS", compression), Track(4, "S_VOBSUB"),
                               Track(5, "S_TEXT/UTF8", Ebml(0x6d80, Ebml(0x6240, Ebml(0x5035, {})))) });
    const Bytes data = File(tracks, Ebml(0x1f43b675, Join({ Ebml(0xe7, { 0 }), Ebml(0xa3, Block(3, 10, pgs)),
                                                        Ebml(0xa3, Block(3, 100, { 0x80, 0, 0 })) })));
    std::size_t read = 0;
    auto mkv = Open(data, read);
    CHECK(mkv && mkv->Tracks().size() == 3);
    if (!mkv || mkv->Tracks().size() != 3) return;
    CHECK(mkv->Tracks()[0].format.cueReplacementBehavior == CueReplacementBehavior::Replace);
    CHECK(!mkv->Tracks()[1].supported && !mkv->Tracks()[2].supported);
    CHECK(mkv->Select(3));
    const auto cues = Read(*mkv);
    CHECK_EQ(cues.size(), 2u);
    if (cues.size() != 2) return;
    CHECK_EQ(cues[0].startTimeUs, 10'000);
    CHECK_EQ(cues[0].durationUs, kTimeUnset);
    CHECK(cues[0].cues.size() == 1 && cues[0].cues[0].bitmap && cues[0].cues[0].position == 0.25f);
    CHECK_EQ(cues[1].startTimeUs, 100'000);
    CHECK(cues[1].cues.empty());
    CHECK(!Open(Bytes{ 0, 0, 0, 12, 'f', 't', 'y', 'p' }, read));
}

TEST(RemoteMatroskaTextLoadsOnlyNeededRangesAndRestartsAfterSeek) {
    struct RangeEngine : kiln::net::HttpEngine {
        Bytes data;
        std::atomic<std::size_t> transferred{};
        kiln::net::HttpResponse Execute(const kiln::net::HttpRequest& request, kiln::net::HttpCall&) override {
            const auto range = request.headers.Get("Range").value();
            const auto dash = range.find('-');
            const std::size_t first = std::stoull(range.substr(6, dash - 6));
            const std::size_t last = std::min<std::size_t>(std::stoull(range.substr(dash + 1)), data.size() - 1);
            if (first > last) return { .status = 416 };
            const auto count = last - first + 1;
            transferred += count;
            return { .status = 206,
                     .headers = { { "Content-Range", "bytes " + std::to_string(first) + "-" + std::to_string(last) + "/" + std::to_string(data.size()) } },
                     .body = std::string(reinterpret_cast<const char*>(data.data() + first), count) };
        }
    };
    auto http = std::make_shared<RangeEngine>();
    http->data = File(Track(3, "S_TEXT/UTF8"),
        Ebml(0x1f43b675, Join({ Ebml(0xe7, { 0 }), TextBlock(3, 50, 500, "First"),
                               Ebml(0xa3, Block(1, 0, Bytes(1 << 20))), TextBlock(3, 700, 500, "Next") })));
    RemoteMatroskaText mkv(http, "https://example.test/movie.mkv");
    const auto poll = [&](int position, auto ready) {
        RemoteMatroskaText::Update update;
        for (int i = 0; i < 500; ++i) {
            update = mkv.Poll(position);
            if (ready(update)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return update;
    };
    const auto groups = poll(800'000, [](const auto& update) { return update.tracks.has_value(); });
    CHECK(groups.tracks && groups.tracks->size() == 1 && groups.tracks->front().supported);
    mkv.Select(3);
    auto later = poll(800'000, [](const auto& update) { return !update.cues.empty(); });
    CHECK_EQ(later.cues.size(), 1u);
    if (!later.cues.empty()) CHECK_EQ(later.cues[0].cues.front().text.Text(), "Next");
    // Selection restarts the parser before the A/V thread finishes its seek.
    // The old clock must not make it skip cues for the new position.
    mkv.Select(3);
    CHECK(!mkv.Busy());
    auto earlier = poll(100'000, [](const auto& update) { return !update.cues.empty(); });
    CHECK(!earlier.cues.empty());
    if (!earlier.cues.empty()) CHECK_EQ(earlier.cues[0].cues.front().text.Text(), "First");
    CHECK(http->transferred.load() < http->data.size() / 4);
    mkv.Select(0);
    CHECK(mkv.Poll(800'000).cues.empty());
}
