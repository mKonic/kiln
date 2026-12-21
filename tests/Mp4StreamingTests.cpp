// Fragmented MP4 segments read while they download: Mp4SegmentFeed, and SegmentStream resuming a
// broken download, as ContainerMediaChunk and Loader do.
#include "Check.h"

#include "kiln/media/stream/AdaptiveSource.h"
#include "kiln/media/stream/Mp4SegmentFeed.h"
#include "kiln/media/stream/SegmentStream.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace kiln;
using namespace kiln::media;
using namespace kiln::media::stream;
using Bytes = std::vector<std::uint8_t>;

namespace {
    Bytes Be(std::uint64_t v, int n) {
        Bytes b;
        for (int i = n - 1; i >= 0; --i) b.push_back(std::uint8_t(v >> (8 * i)));
        return b;
    }
    Bytes Join(std::initializer_list<Bytes> parts) {
        Bytes out;
        for (const auto& p : parts) out.insert(out.end(), p.begin(), p.end());
        return out;
    }
    Bytes Box(const char* type, const Bytes& body) { return Join({ Be(8 + body.size(), 4), Bytes(type, type + 4), body }); }

    // One track, id 1, 1000 ticks a second; samples last 100 ticks unless said otherwise.
    Bytes Init() {
        const Bytes tkhd = Box("tkhd", Join({ Be(0, 4), Be(0, 8), Be(1, 4), Bytes(68) }));
        const Bytes mdhd = Box("mdhd", Join({ Be(0, 4), Be(0, 8), Be(1000, 4), Bytes(8) }));
        const Bytes trex = Box("trex", Join({ Be(0, 4), Be(1, 4), Be(1, 4), Be(100, 4), Be(50, 4), Be(0, 4) }));
        return Join({ Box("ftyp", Bytes(8)), Box("moov", Join({ Box("trak", Join({ tkhd, Box("mdia", mdhd) })), Box("mvex", trex) })) });
    }
    Bytes Moof(std::uint32_t trackId, const std::vector<std::uint32_t>& sizes) {
        auto make = [&](std::uint32_t dataOffset) {
            Bytes trun = Join({ Be(0x201, 4), Be(sizes.size(), 4), Be(dataOffset, 4) });
            for (auto size : sizes) for (const std::uint8_t b : Be(size, 4)) trun.push_back(b);
            return Box("moof", Join({ Box("mfhd", Bytes(8)), Box("traf", Join({ Box("tfhd", Join({ Be(0x20000, 4), Be(trackId, 4) })), Box("tfdt", Bytes(8)), Box("trun", trun) })) }));
        };
        return make(std::uint32_t(make(0).size() + 8));
    }
    // sidx, then two fragments of ten and two samples: 1.2 s.
    Bytes Segment(std::uint8_t fill) {
        return Join({ Box("sidx", Bytes(24, 9)), Moof(1, std::vector<std::uint32_t>(10, 100)), Box("mdat", Bytes(1000, fill)), Moof(1, { 30, 40 }),
                      Box("mdat", Bytes(70, std::uint8_t(fill + 1))) });
    }
    Bytes Read(const Bytes& segment) {   // as the extractor gets it
        Bytes b = segment;
        std::ranges::copy(std::string("free"), b.begin() + 4);
        return b;
    }

    // A segment that follows another in a piece: its first header padded, nothing before it.
    Bytes Following(std::uint8_t fill) {
        return Join({ *PadFragment(Moof(1, std::vector<std::uint32_t>(10, 100)), 65536), Box("mdat", Bytes(1000, fill)), Moof(1, { 30, 40 }), Box("mdat", Bytes(70, std::uint8_t(fill + 1))) });
    }

    // Serves files through the call's sink, a few bytes at a time.
    class Trickle final : public net::HttpEngine {
    public:
        net::HttpResponse Execute(const net::HttpRequest& request, net::HttpCall& call) override {
            std::unique_lock lock(m_Mutex);
            const std::string range = request.headers.Get("Range").value_or("");
            requests.push_back(request.url + " " + range);
            net::HttpResponse r;
            r.url = request.url;
            const auto it = files.find(request.url);
            if (it == files.end()) {
                r.status = 404;
                return r;
            }
            Bytes body = it->second;
            const std::size_t whole = body.size();
            r.status = 200;
            std::size_t from = 0;
            if (!range.empty() && !ignoreRange) {
                from = std::size_t(std::stoll(range.substr(6)));
                const std::string to = range.substr(range.find('-') + 1);
                if (from >= whole) {
                    r.status = 416;
                    r.headers.Set("Content-Range", "bytes */" + std::to_string(whole));
                    return r;
                }
                body = Bytes(body.begin() + std::ptrdiff_t(from), to.empty() ? body.end() : body.begin() + std::stoll(to) + 1);
                r.status = 206;
            }
            if (!call.bodySink) {
                r.body.assign(body.begin(), body.end());
                return r;
            }
            for (std::size_t at = 0; at < body.size(); at += 7) {
                // Where the file stops for now, and where the connection breaks (once each).
                while (from + at >= limit[request.url] && limit[request.url] && !call.Cancelled()) m_Cv.wait_for(lock, std::chrono::milliseconds(2));
                if (call.Cancelled()) throw net::HttpError(net::HttpError::Kind::Cancelled, "cancelled");
                if (auto b = breaks.find(request.url); b != breaks.end() && from + at >= b->second) {
                    breaks.erase(b);
                    throw net::HttpError(net::HttpError::Kind::Io, "broken");
                }
                const auto bytes = std::span(body).subspan(at, std::min<std::size_t>(7, body.size() - at));
                lock.unlock();
                call.bodySink(r.status, std::int64_t(body.size()), bytes);
                lock.lock();
            }
            if (auto b = breaks.find(request.url); b != breaks.end() && from + body.size() <= b->second) {
                breaks.erase(b);
                throw net::HttpError(net::HttpError::Kind::Io, "broken at the end");
            }
            return r;
        }
        void Limit(const std::string& url, std::size_t bytes) {
            std::lock_guard lock(m_Mutex);
            limit[url] = bytes;
        }
        std::vector<std::string> Requests(const std::string& url) {
            std::lock_guard lock(m_Mutex);
            std::vector<std::string> out;
            for (const auto& r : requests)
                if (r.starts_with(url + " ")) out.push_back(r.substr(url.size() + 1));
            return out;
        }
        std::map<std::string, Bytes> files;
        std::map<std::string, std::size_t> limit, breaks;
        std::vector<std::string> requests;
        bool ignoreRange = false;

    private:
        std::mutex m_Mutex;
        std::condition_variable m_Cv;
    };

    struct Fixture {
        std::shared_ptr<Trickle> http = std::make_shared<Trickle>();
        Bytes all;   // the piece both segments make
        Fixture() {
            const std::string playlist = "#EXTM3U\n#EXT-X-VERSION:7\n#EXT-X-TARGETDURATION:2\n#EXT-X-MAP:URI=\"init.mp4\"\n#EXTINF:1.2,\na.m4s\n#EXTINF:1.2,\nb.m4s\n#EXT-X-ENDLIST\n";
            http->files["https://x/v.m3u8"] = Bytes(playlist.begin(), playlist.end());
            http->files["https://x/init.mp4"] = Init();
            http->files["https://x/a.m4s"] = Segment(1);
            http->files["https://x/b.m4s"] = Segment(5);
            all = Join({ Init(), Read(Segment(1)), Following(5) });
        }
        std::shared_ptr<AdaptiveSource> Open() { return AdaptiveSource::Open("https://x/v.m3u8", "", std::make_shared<SegmentFetcher>(http, nullptr)); }
    };
    template<typename F>
    bool WaitFor(F&& condition) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!condition()) {
            if (std::chrono::steady_clock::now() > deadline) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return true;
    }
    Bytes ReadAll(StreamPiece& piece) {
        Bytes out;
        std::uint8_t buffer[64];
        for (;;) {
            const std::int64_t n = piece.ReadAt(0, std::int64_t(out.size()), buffer, sizeof buffer);
            if (n <= 0) return out;
            out.insert(out.end(), buffer, buffer + n);
        }
    }
}

TEST(Mp4SegmentFeed_passesBytesOnAndTimesThem) {
    const Bytes init = Init(), segment = Segment(3);
    const std::int64_t moofAt = 32, dataAt = moofAt + std::int64_t(Moof(1, std::vector<std::uint32_t>(10, 100)).size()) + 8;
    Mp4SegmentFeed feed(init, 5000);
    Bytes out;
    for (std::size_t i = 0; i < segment.size(); ++i) {
        feed.Append(std::span(segment).subspan(i, 1));
        const Bytes ready = feed.Take();
        out.insert(out.end(), ready.begin(), ready.end());
        const std::int64_t received = std::int64_t(i) + 1;
        if (received >= moofAt && received < dataAt - 8) CHECK_EQ(std::int64_t(out.size()), moofAt);   // held
        CHECK_EQ(feed.HasFragment(), received >= dataAt - 8);
        if (received == dataAt + 99) CHECK_EQ(feed.LoadedDurationUs(), std::int64_t(0));
        if (received == dataAt + 100) CHECK_EQ(feed.LoadedDurationUs(), std::int64_t(100'000));
        if (received == dataAt + 1000) CHECK_EQ(feed.LoadedDurationUs(), std::int64_t(1'000'000));
    }
    CHECK_EQ(feed.LoadedDurationUs(), std::int64_t(1'200'000));
    CHECK(out == Read(segment));
    CHECK_EQ(feed.Received(), std::int64_t(segment.size()));
}

TEST(Mp4SegmentFeed_rewritesTrackIdsAndKeepsOddEnds) {
    // Smooth Streaming: the fragment's id gives way to the initialization segment's.
    const Bytes segment = Join({ Moof(77, { 10 }), Box("mdat", Bytes(10, 4)) });
    Mp4SegmentFeed feed(Init(), 0, 1);
    feed.Append(segment);
    CHECK(feed.Take() == Join({ Moof(1, { 10 }), Box("mdat", Bytes(10, 4)) }));
    CHECK_EQ(feed.LoadedDurationUs(), std::int64_t(100'000));
    // A header cut short, a box running to the end, and bytes that are no box come through as they are.
    for (const Bytes& odd : { Bytes{ 0, 0, 0 }, Join({ Moof(1, { 10 }), Bytes{ 0, 0, 1, 0, 'm', 'o', 'o', 'f', 1 } }), Join({ Be(0, 4), Bytes{ 'm', 'd', 'a', 't', 1, 2 } }), Bytes{ 0, 0, 0, 3, 1, 2, 3, 4, 5 } }) {
        Mp4SegmentFeed f(Init(), 0);
        f.Append(odd);
        f.Finish();
        CHECK(f.Take() == odd);
    }
}

TEST(SegmentStream_mp4_isReadWhileItDownloads) {
    Fixture f;
    const std::size_t half = 32 + Moof(1, std::vector<std::uint32_t>(10, 100)).size() + 8 + 500;
    f.http->limit["https://x/a.m4s"] = half;
    SegmentStream stream(f.Open(), {});
    stream.Start(0);
    CHECK(WaitFor([&] { return stream.BufferedPositionUs() == 500'000; }));
    const auto piece = stream.FirstPiece();
    CHECK(piece && piece->CanOpen() && !piece->IsComplete());
    Bytes start(Init().size() + half);
    CHECK_EQ(piece->ReadAt(0, 0, start.data(), start.size()), std::int64_t(start.size()));
    CHECK(std::equal(start.begin(), start.end(), f.all.begin()));
    f.http->Limit("https://x/a.m4s", 0);
    CHECK(WaitFor([&] { return stream.IsEnded(); }));
    CHECK_EQ(stream.BufferedPositionUs(), std::int64_t(2'400'000));
    CHECK(piece->IsLast());
    // Starting again while a segment is on its way.
    f.http->Limit("https://x/b.m4s", half);
    stream.Start(1'300'000);
    CHECK(WaitFor([&] { return stream.BufferedPositionUs() == 1'700'000; }));
    stream.Start(0);
    CHECK(WaitFor([&] { return stream.BufferedPositionUs() == 1'700'000; }));
    f.http->Limit("https://x/b.m4s", 0);
    CHECK(ReadAll(*stream.FirstPiece()) == f.all);
}

TEST(SegmentStream_mp4_resumesABrokenDownload) {
    for (const bool ignoreRange : { false, true }) {
        Fixture f;
        f.http->ignoreRange = ignoreRange;
        f.http->breaks["https://x/a.m4s"] = 700;                   // in the data
        f.http->breaks["https://x/b.m4s"] = 63;                    // in the first fragment's header
        SegmentStream stream(f.Open(), {});
        stream.Start(0);
        CHECK(WaitFor([&] { return stream.FirstPiece() != nullptr; }));
        CHECK(ReadAll(*stream.FirstPiece()) == f.all);
        CHECK_EQ(stream.Error(), std::string());
        CHECK(f.http->Requests("https://x/a.m4s") == (std::vector<std::string>{ "", "bytes=700-" }));
        CHECK(f.http->Requests("https://x/b.m4s") == (std::vector<std::string>{ "", "bytes=63-" }));
    }
    // Broken after the last byte: the server has nothing more (416), and the segment is whole.
    Fixture f;
    f.http->breaks["https://x/a.m4s"] = 1 << 20;
    SegmentStream stream(f.Open(), {});
    stream.Start(0);
    CHECK(WaitFor([&] { return stream.FirstPiece() != nullptr; }));
    CHECK(ReadAll(*stream.FirstPiece()) == f.all);
    CHECK_EQ(f.http->Requests("https://x/a.m4s").size(), std::size_t(2));
}

TEST(PadFragment_movesTheDataAlong) {
    // tfhd without a base, a trun with a data offset, and saio entries in the header (senc) and past it.
    const Bytes saio = Box("saio", Join({ Be(0, 4), Be(2, 4), Be(40, 4), Be(500, 4) }));
    const Bytes moof = Box("moof", Box("traf", Join({ Box("tfhd", Join({ Be(0x20000, 4), Be(1, 4) })), Box("trun", Join({ Be(1, 4), Be(1, 4), Be(300, 4) })), saio })));
    const auto padded = PadFragment(moof, 10'000);
    CHECK(padded.has_value());
    CHECK_EQ(padded->size(), std::size_t(10'000));
    const std::uint32_t lead = std::uint32_t(kFragmentLead - 8), shift = std::uint32_t(10'000 - moof.size());
    const Bytes moved = Box("traf", Join({ Box("tfhd", Join({ Be(0x20000, 4), Be(1, 4) })), Box("trun", Join({ Be(1, 4), Be(1, 4), Be(300 + shift, 4) })),
                                           Box("saio", Join({ Be(0, 4), Be(2, 4), Be(40 + lead, 4), Be(500 + shift, 4) })) }));
    CHECK(*padded == Box("moof", Join({ Box("free", Bytes(lead - 8)), moved, Box("free", Bytes(shift - lead - 8)) })));
    CHECK(PadFragment(moof, moof.size() + lead).has_value());
    CHECK(!PadFragment(moof, moof.size() + lead + 7));   // no room for the last free box's header
    CHECK(!PadFragment(moof, moof.size() + lead - 1));
}

TEST(SegmentStream_mp4_nextHeaderIsReadableBeforeItsSegment) {
    Fixture f;
    f.http->limit["https://x/a.m4s"] = Segment(1).size() - 20;   // the end of the first segment is not even in
    f.http->limit["https://x/b.m4s"] = 1;
    SegmentStream stream(f.Open(), {});
    stream.Start(0);
    CHECK(WaitFor([&] { return stream.BufferedPositionUs() == 1'100'000; }));
    const auto piece = stream.FirstPiece();
    const std::int64_t end = std::int64_t(Init().size() + Segment(1).size());
    std::uint8_t header[2048];
    for (const std::int64_t at : { std::int64_t(0), std::int64_t(8), std::int64_t(6144) }) {
        CHECK_EQ(piece->ReadAt(0, end + at, header, sizeof header), std::int64_t(sizeof header));
        CHECK(std::equal(header, header + sizeof header, f.all.begin() + end + at));
    }
    f.http->Limit("https://x/a.m4s", 0);
    f.http->Limit("https://x/b.m4s", 0);
    CHECK(ReadAll(*piece) == f.all);
    CHECK_EQ(piece->ReadAt(0, std::int64_t(f.all.size()), header, 8), std::int64_t(0));   // the end is the end
}

TEST(SegmentStream_mp4_aHeaderThatDoesNotFitStartsAPiece) {
    Fixture f;
    const Bytes moof = Moof(1, std::vector<std::uint32_t>(20'000, 1));
    f.http->files["https://x/b.m4s"] = Join({ moof, Box("mdat", Bytes(20'000, 6)) });
    SegmentStream stream(f.Open(), {});
    stream.Start(0);
    CHECK(WaitFor([&] { return stream.IsEnded(); }));
    const auto first = stream.FirstPiece();
    CHECK(ReadAll(*first) == Join({ Init(), Read(Segment(1)) }));
    CHECK(first->Next() && first->Next()->IsLast());
    CHECK(ReadAll(*first->Next()) == Join({ Init(), f.http->files["https://x/b.m4s"] }));
    CHECK_EQ(first->Next()->StartUs(), std::int64_t(1'200'000));
}
