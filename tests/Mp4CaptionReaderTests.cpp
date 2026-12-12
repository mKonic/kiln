#include "Check.h"
#include "kiln/media/Cea608.h"
#include "kiln/media/stream/CeaTrackBuffer.h"
#include "kiln/media/stream/Mp4CaptionReader.h"
#include "kiln/media/stream/RemoteMp4Captions.h"
#include "kiln/media/stream/StreamUtil.h"

#include <bit>
#include <chrono>
#include <cstring>
#include <thread>

using namespace kiln::media;
using namespace kiln::media::stream;

namespace {
    using Bytes = std::vector<std::uint8_t>;
    void Append(Bytes& acc, const Bytes& next) { acc.insert(acc.end(), next.begin(), next.end()); }
    Bytes Words(std::initializer_list<std::uint32_t> values) {
        Bytes bytes;
        for (auto v : values) bytes.insert(bytes.end(), { std::uint8_t(v >> 24), std::uint8_t(v >> 16), std::uint8_t(v >> 8), std::uint8_t(v) });
        return bytes;
    }
    Bytes Box(std::string_view name, const Bytes& payload) {
        Bytes bytes = Words({ std::uint32_t(payload.size() + 8) });
        bytes.insert(bytes.end(), name.begin(), name.end());
        Append(bytes, payload);
        return bytes;
    }
    Bytes Join(std::initializer_list<Bytes> boxes) {
        Bytes out;
        for (const auto& box : boxes) Append(out, box);
        return out;
    }
    std::uint8_t Parity(unsigned v) { return std::uint8_t(v | ((std::popcount(v) % 2) ? 0 : 0x80)); }
    Bytes File(bool compact, bool validDesc) {
        auto show = Box("cdat", Bytes{ Parity(0x14), Parity(0x29), Parity('H'), Parity('i') });
        auto clear = Box("cdat", Bytes{ Parity(0x14), Parity(0x2c) });
        auto mdat = Box("mdat", Join({ show, clear }));
        const std::uint32_t second = 8 + show.size();
        auto stsd = Box("stsd", Join({ Words({ 0, 1 }), Box(validDesc ? "c608" : "enca", Bytes{ 0, 0, 0, 0, 0, 0, 0, 1 }) }));
        auto stsc = Box("stsc", Words({ 0, 1, 1, 1, 1 }));
        auto stts = Box("stts", Words({ 0, 1, 2, 500 }));
        auto ctts = Box("ctts", Words({ 0x01000000, 2, 1, 0, 1, std::bit_cast<std::uint32_t>(-100) }));
        auto sizes = compact ? Box("stz2", Join({ Words({ 0, 4, 2 }), { 0xca } })) : Box("stsz", Words({ 0, 0, 2, 12, 10 }));
        auto co64 = Box("co64", Words({ 0, 2, 0, 8, 0, second }));
        auto mdhd = Box("mdhd", Words({ 0, 0, 0, 1000, 1000, std::uint32_t(((5 << 10) | (14 << 5) | 7) << 16) }));
        auto tkhd = Box("tkhd", Words({ 0, 0, 0, 7 }));
        auto elst = Box("elst", Words({ 0, 2, 250, 0xffffffff, 0x10000, 1000, 0, 0x10000 }));
        auto mdia = Box("mdia", Join({ mdhd, Box("minf", Box("stbl", Join({ stsd, stsc, stts, ctts, sizes, co64 }))) }));
        return Join({ mdat, Box("moov", Join({ Box("mvhd", Words({ 0, 0, 0, 1000, 1250 })),
                                              Box("trak", Join({ tkhd, Box("edts", elst), mdia })) })) });
    }
}

TEST(Mp4CaptionReaderIndexesSamplesWithoutReadingPayloads) {
    for (bool compact : { false, true }) {
        const auto movie = File(compact, true);
        bool touchedMdat = false;
        auto tracks = ReadMp4CaptionTracks(movie.size(), [&](auto offset, void* out, auto size) {
            const auto n = std::min<std::size_t>(size, 7); // partial seekable reads
            touchedMdat |= offset < 30 && offset + n > 8;
            std::memcpy(out, movie.data() + offset, n);
            return n;
        });
        CHECK(!touchedMdat);
        CHECK_EQ(tracks.size(), 1u);
        if (tracks.size() != 1) continue;
        const auto& track = tracks[0];
        CHECK_EQ(track.format.id, "7");
        CHECK(track.trackBoxTypeOffset >= 30 && track.trackBoxTypeOffset + 4 <= movie.size());
        if (track.trackBoxTypeOffset + 4 <= movie.size())
            CHECK_EQ(std::string_view(reinterpret_cast<const char*>(movie.data() + track.trackBoxTypeOffset), 4), "trak");
        CHECK_EQ(track.format.language, NormalizeLanguageCode("eng"));
        CHECK_EQ(track.format.sampleMimeType, MimeTypes::APPLICATION_MP4CEA608);
        CHECK_EQ(track.samples.size(), 2u);
        if (track.samples.size() != 2) continue;
        CHECK_EQ(track.samples[0].timeUs, 250'000);
        CHECK_EQ(track.samples[1].timeUs, 650'000);
        CHECK_EQ(track.samples[0].fileOffset, 8u);
        CHECK_EQ(track.samples[1].fileOffset, 20u);
        Cea608Decoder decoder(1, true);
        for (const auto& sample : track.samples)
            decoder.Queue(sample.timeUs, Mp4CaptionPairs(std::span(movie).subspan(sample.fileOffset, sample.size)));
        auto out = decoder.Dequeue(250'000);
        CHECK(out && out->cues.cues.size() == 1 && out->cues.cues[0].text.Text() == "Hi");
        out = decoder.Dequeue(650'000);
        CHECK(out && out->cues.cues.empty());
    }
}

TEST(Mp4CaptionReaderSkipsUnsupportedOrTruncatedSamples) {
    const auto movie = File(true, false);
    CHECK(ReadMp4CaptionTracks(movie.size(), [&](auto offset, void* out, auto size) {
        std::memcpy(out, movie.data() + offset, size);
        return size;
    }).empty());
    CHECK(Mp4CaptionPairs(Bytes{ 0, 0, 0, 10, 'c', 'd', 'a', 't', 0x94 }).empty());
}

TEST(Mp4CaptionReaderIndexesClearFragmentRunsWithTrexAndTfdt) {
    const auto stsd = Box("stsd", Join({ Words({ 0, 1 }), Box("c608", Bytes{ 0, 0, 0, 0, 0, 0, 0, 1 }) }));
    const auto stbl = Box("stbl", Join({ stsd, Box("stsz", Words({ 0, 0, 0 })) }));
    const auto mdhd = Box("mdhd", Words({ 0, 0, 0, 1000, 1000, std::uint32_t(((5 << 10) | (14 << 5) | 7) << 16) }));
    const auto trak = Box("trak", Join({ Box("tkhd", Words({ 0, 0, 0, 7 })),
                                        Box("mdia", Join({ mdhd, Box("minf", stbl) })) }));
    const auto movie = Box("moov", Join({ Box("mvhd", Words({ 0, 0, 0, 1000, 2000 })), trak,
                                           Box("mvex", Box("trex", Words({ 0, 7, 1, 500, 12, 0 }))) }));
    const auto tfhd = Box("tfhd", Words({ 0x020000, 7 }));
    const auto tfdt = Box("tfdt", Words({ 0x01000000, 0, 400 }));
    const auto first = [&](std::uint32_t distance) {
        const auto trun = Box("trun", Words({ 0x01000801, 1, distance, std::bit_cast<std::uint32_t>(-50) }));
        return Box("moof", Box("traf", Join({ tfhd, tfdt, trun })));
    };
    const auto emptyOffset = first(0);
    const auto firstFragment = first(emptyOffset.size() + 8);
    const auto mdat1 = Box("mdat", Box("cdat", Bytes{ Parity(0x14), Parity(0x29), Parity('H'), Parity('i') }));
    const auto next = [&](bool encrypted) {
        Bytes header = tfhd;
        const std::size_t frag2Offset = movie.size() + firstFragment.size() + mdat1.size();
        const auto trun = Box("trun", Words({ 0x200, 1, 10 }));
        const auto protection = encrypted ? Box("senc", Words({ 0, 1 })) : Bytes{};
        const auto build = [&](std::uint32_t dataOffset) {
            header = Box("tfhd", Words({ 1, 7, 0, dataOffset }));
            return Box("moof", Box("traf", Join({ header, trun, protection })));
        };
        const auto moof = build(frag2Offset + build(0).size() + 8);
        return Join({ movie, firstFragment, mdat1, moof, Box("mdat", Box("cdat", Bytes{ Parity(0x14), Parity(0x2c) })) });
    };
    for (bool encrypted : { false, true }) {
        const auto file = next(encrypted);
        const auto tracks = ReadMp4CaptionTracks(file.size(), [&](auto offset, void* out, auto size) {
            std::memcpy(out, file.data() + offset, size);
            return size;
        });
        CHECK_EQ(tracks.size(), 1u);
        if (tracks.empty()) continue;
        const auto& samples = tracks.front().samples;
        CHECK_EQ(samples.size(), encrypted ? 1u : 2u);
        if (samples.empty()) continue;
        CHECK_EQ(samples.front().timeUs, 350'000);
        CHECK_EQ(samples.front().fileOffset, movie.size() + firstFragment.size() + 8);
        if (samples.size() == 2) {
            CHECK_EQ(samples.back().timeUs, 900'000);
            CHECK_EQ(samples.back().fileOffset, file.size() - 10);
        }
    }
}

TEST(Mp4CaptionReaderFindsCaptionHeadersBeforeReadingAnyFragments) {
    for (bool hasCaptions : { false, true }) {
        const auto init = File(false, hasCaptions);
        const auto file = Join({ init, Box("moof", Box("traf", {})), Box("mdat", Bytes(8192)) });
        bool touchedFragments = false;
        const auto read = [&](auto offset, void* out, auto size) {
            const auto n = std::min<std::size_t>(size, 7);
            touchedFragments |= offset + n > init.size();
            std::memcpy(out, file.data() + offset, n);
            return n;
        };
        const auto boxes = ReadMp4CaptionBoxTypes(file.size(), read);
        CHECK_EQ(boxes.size(), hasCaptions ? 1u : 0u);
        CHECK(!touchedFragments);
        if (!boxes.empty()) {
            const auto offset = boxes.front();
            CHECK(offset < init.size() && init.size() - offset >= 4);
            if (offset < init.size() && init.size() - offset >= 4)
                CHECK_EQ(std::string_view(reinterpret_cast<const char*>(init.data() + offset), 4), "trak");
        }
        if (!hasCaptions) {
            CHECK(ReadMp4CaptionTracks(file.size(), read).empty());
            CHECK(!touchedFragments);
        }
    }
}

TEST(Mp4CaptionReaderRemotePlaybackRestartsSelectedTrack) {
    struct HttpFixture final : kiln::net::HttpEngine {
        explicit HttpFixture(bool range) : range(range) {}
        const bool range;
        const Bytes movie = File(false, true);
        kiln::net::HttpResponse Execute(const kiln::net::HttpRequest& req, kiln::net::HttpCall& call) override {
            if (!range) {
                if (call.bodySink) call.bodySink(200, -1, movie);
                return { .status = 200 };
            }
            if (req.headers.Get("Range") != "bytes=0-65535") return { .status = 416 };
            return { .status = 206, .headers = { { "Content-Range", "bytes 0-" + std::to_string(movie.size() - 1) + "/" + std::to_string(movie.size()) } },
                     .body = std::string(reinterpret_cast<const char*>(movie.data()), movie.size()) };
        }
    };
    for (bool ranges : { false, true }) {
        RemoteMp4Captions captions(std::make_shared<HttpFixture>(ranges), "https://fixture.test/captions.mp4");
        auto poll = [&](auto at, auto done) {
            const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            do {
                auto update = captions.Poll(at);
                if (done(update) || update.failed) return update;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            } while (std::chrono::steady_clock::now() < until);
            return captions.Poll(at);
        };
        auto metadata = poll(0, [](const auto& u) { return u.formats.has_value(); });
        CHECK(metadata.formats && metadata.formats->size() == 1 && metadata.formats->front().id == "7");
        if (!metadata.formats || metadata.formats->empty()) continue;
        const auto advance = [&](auto at) { return poll(at, [](const auto& u) { return u.cue.has_value(); }); };
        captions.Select(0);
        auto first = advance(300'000);
        CHECK(first.cue && first.cue->startTimeUs == 250'000 && first.cue->cues.size() == 1 && first.cue->cues.front().text.Text() == "Hi");
        auto clear = advance(700'000);
        CHECK(clear.cue && clear.cue->startTimeUs == 650'000 && clear.cue->cues.empty());
        captions.Select({});
        CHECK(!captions.Poll(300'000).cue);
        captions.Select(0);
        auto restored = advance(300'000);
        CHECK(restored.cue && restored.cue->cues.size() == 1 && restored.cue->cues.front().text.Text() == "Hi");
    }
}

TEST(Mp4CaptionReaderDoesNotReadPastTheStaticSampleRanges) {
    const auto init = File(false, true);
    const auto file = Join({ init, Box("free", Bytes(64)), Box("mdat", Bytes(1024)) });
    bool readTail = false;
    const auto tracks = ReadMp4CaptionTracks(UINT64_MAX, [&](auto at, void* dest, auto size) {
        if (at >= file.size()) return std::size_t(0);
        const auto count = std::min<std::size_t>({ size, 7, file.size() - at });
        readTail |= at + count > init.size();
        std::memcpy(dest, file.data() + at, count);
        return count;
    });
    CHECK(!readTail);
    CHECK(tracks.size() == 1 && tracks.front().samples.size() == 2);
}

TEST(Mp4CaptionReaderDeliversFirstFragmentBeforeTheNextArrives) {
    const auto stsd = Box("stsd", Join({ Words({ 0, 1 }), Box("c608", Bytes{ 0, 0, 0, 0, 0, 0, 0, 1 }) }));
    const auto mdhd = Box("mdhd", Words({ 0, 0, 0, 1000, 1000, 0 }));
    const auto trak = Box("trak", Join({ Box("tkhd", Words({ 0, 0, 0, 7 })),
        Box("mdia", Join({ mdhd, Box("minf", Box("stbl", stsd)) })) }));
    const auto init = Box("moov", Join({ trak, Box("mvex", Box("trex", Words({ 0, 7, 1, 500, 0, 0 }))) }));
    const auto fragment = [](const Bytes& commands) {
        const auto cdat = Box("cdat", commands);
        const auto tfhd = Box("tfhd", Words({ 0x020010, 7, std::uint32_t(cdat.size()) }));
        const auto header = [&](std::uint32_t offset) {
            return Box("moof", Box("traf", Join({ tfhd, Box("trun", Words({ 1, 1, offset })) })));
        };
        return Join({ header(header(0).size() + 8), Box("mdat", cdat) });
    };
    struct LiveFixture final : kiln::net::HttpEngine {
        Bytes first, last;
        std::atomic<bool> allowLast{ false };
        kiln::net::HttpResponse Execute(const kiln::net::HttpRequest&, kiln::net::HttpCall& call) override {
            if (!call.bodySink) return { .status = 200 };
            if (!call.bodySink(200, -1, first)) return {};
            while (!allowLast.load() && !call.Cancelled()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            if (!call.Cancelled()) call.bodySink(200, -1, last);
            return { .status = 200 };
        }
    };
    auto server = std::make_shared<LiveFixture>();
    server->first = Join({ init, fragment({ Parity(0x14), Parity(0x29), Parity('H'), Parity('i') }) });
    server->last = fragment({ Parity(0x14), Parity(0x2c) });
    RemoteMp4Captions captions(server, "https://fixture.test/live.mov");
    const auto poll = [&](int timeUs, auto ready) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        do {
            auto update = captions.Poll(timeUs);
            if (ready(update) || update.failed) return update;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        } while (std::chrono::steady_clock::now() < deadline);
        return captions.Poll(timeUs);
    };
    const auto formats = poll(100'000, [](const auto& u) { return u.formats.has_value(); });
    CHECK(formats.formats && formats.formats->size() == 1);
    if (!formats.formats) return;
    const auto nextCue = [&](int at) { return poll(at, [](const auto& u) { return u.cue.has_value(); }).cue; };
    captions.Select(0);
    const auto first = nextCue(100'000);
    CHECK(first && first->startTimeUs == 0 && first->cues.size() == 1 && first->cues.front().text.Text() == "Hi");
    CHECK(!server->allowLast.load());
    server->allowLast = true;
    const auto clear = nextCue(600'000);
    CHECK(clear && clear->startTimeUs == 500'000 && clear->cues.empty());
    captions.Select(0);
    const auto back = nextCue(100'000);
    CHECK(back && back->cues.size() == 1 && back->cues.front().text.Text() == "Hi");
}

TEST(Mp4CaptionReaderIndexesHlsByteRangesAndKeepsDecodeTimeAcrossSegments) {
    const auto stsd = Box("stsd", Join({ Words({ 0, 1 }), Box("c608", Bytes{ 0, 0, 0, 0, 0, 0, 0, 1 }) }));
    const auto mdhd = Box("mdhd", Words({ 0, 0, 0, 1000, 1000, 0 }));
    const auto trak = Box("trak", Join({ Box("tkhd", Words({ 0, 0, 0, 7 })),
        Box("mdia", Join({ mdhd, Box("minf", Box("stbl", stsd)) })) }));
    const auto init = Box("moov", Join({ trak, Box("mvex", Box("trex", Words({ 0, 7, 1, 500, 0, 0 }))) }));
    auto reader = Mp4CaptionSegmentReader::Open(init);
    CHECK(reader && reader->Headers().size() == 1);
    if (!reader || reader->Headers().empty()) return;
    const auto format = reader->Headers()[0].format;
    CHECK_EQ(format.sampleMimeType, MimeTypes::APPLICATION_MP4CEA608);
    CHECK_EQ(format.id, "7");
    const auto segment = [](std::uint32_t offset, bool start, Bytes pairs) {
        const auto cdat = Box("cdat", pairs);
        const auto moof = [&](std::uint32_t base) {
            const auto tfdt = start ? Box("tfdt", Words({0, 8000})) : Bytes{};
            return Box("moof", Box("traf", Join({ Box("tfhd", Words({0x11, 7, 0, base, std::uint32_t(cdat.size())})),
                tfdt, Box("trun", Words({0, 1})) })));
        };
        return Join({ moof(offset + moof(0).size() + 8), Box("mdat", cdat) });
    };
    auto first = reader->Read(segment(10'000, true, { Parity(0x14), Parity(0x29), Parity('H'), Parity('i') }), 10'000, -6'000'000);
    auto second = reader->Read(segment(20'000, false, { Parity(0x14), Parity(0x2c) }), 20'000, -6'000'000);
    CHECK_EQ(first.size(), 1u);
    CHECK_EQ(second.size(), 1u);
    if (first.size() != 1 || second.size() != 1) return;
    CHECK_EQ(first[0].timeUs, 2'000'000);
    CHECK_EQ(second[0].timeUs, 2'500'000);
    CeaTrackBuffer captions({ format, format, Format{ .sampleMimeType = MimeTypes::APPLICATION_CEA608 } });
    captions.QueueMp4(first[0].track, first[0].timeUs, first[0].data);
    captions.QueueMp4(second[0].track, second[0].timeUs, second[0].data);
    CHECK(!captions.Advance(1'990'000, 0));
    auto show = captions.Advance(2'100'000, 0);
    CHECK(show && show->cues.size() == 1 && show->cues.front().text.Text() == "Hi");
    CHECK(!captions.Current(1));
    CHECK(!captions.Current(2));
    auto clear = captions.Advance(2'600'000, 0);
    CHECK(clear && clear->startTimeUs == 2'500'000 && clear->cues.empty());
}
