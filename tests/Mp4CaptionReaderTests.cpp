#include "Check.h"
#include "kiln/media/Cea608.h"
#include "kiln/media/stream/Mp4CaptionReader.h"
#include "kiln/media/stream/StreamUtil.h"

#include <bit>
#include <cstring>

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
