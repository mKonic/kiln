// kiln's adaptive stream loader (AdaptiveSource, SegmentStream) against a fake HTTP engine:
// HLS variants and renditions, live playlist refreshes, AES-128, ABR, track exclusion after a
// 404, and DASH templates and segment indices. The behaviours follow HlsMediaPeriod,
// DefaultHlsPlaylistTracker, HlsChunkSource, DashMediaSource and DefaultDashChunkSource.
#include "Check.h"

#include "kiln/media/smoothstreaming/SsInitSegment.h"
#include "kiln/media/Ttml.h"
#include "kiln/media/stream/AdaptiveSource.h"
#include "kiln/media/stream/Streaming.h"
#include "kiln/media/stream/Mp4SegmentFeed.h"
#include "kiln/media/stream/Mp4Text.h"
#include "kiln/media/stream/SegmentProbe.h"
#include "kiln/media/stream/SegmentStream.h"

#include <algorithm>
#include <atomic>
#include <set>
#include <chrono>
#include <cstring>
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
    class FakeHttp final : public net::HttpEngine {
    public:
        net::HttpResponse Execute(const net::HttpRequest& request, net::HttpCall& call) override {
            std::lock_guard lock(m_Mutex);
            requests.push_back(request.url);
            net::HttpResponse r;
            r.url = request.url;
            if (auto redirect = redirects.find(request.url); redirect != redirects.end()) {
                r.status = 302;
                r.headers.Set("Location", redirect->second);
                return r;
            }
            auto it = bodies.find(request.url);
            if (it == bodies.end() || failing.count(request.url)) {
                r.status = 404;
                return r;
            }
            std::string body = it->second;
            if (auto range = request.headers.Get("Range")) {
                const std::size_t dash = range->find('-');
                const std::int64_t from = std::stoll(range->substr(6, dash - 6));
                const std::string to = range->substr(dash + 1);
                const std::int64_t end = to.empty() ? std::int64_t(body.size()) : std::stoll(to) + 1;
                body = body.substr(std::size_t(from), std::size_t(end - from));
                r.status = 206;
                r.headers.Set("Content-Range", "bytes " + std::to_string(from) + "-" + std::to_string(end - 1) + "/*");
            } else {
                r.status = 200;
            }
            call.Progress(std::int64_t(body.size()), std::int64_t(body.size()));
            r.body = std::move(body);
            return r;
        }
        void Set(const std::string& url, std::string body) {
            std::lock_guard lock(m_Mutex);
            bodies[url] = std::move(body);
        }
        void Set(const std::string& url, const Bytes& body) { Set(url, std::string(body.begin(), body.end())); }
        int Count(const std::string& url) {
            std::lock_guard lock(m_Mutex);
            return int(std::count(requests.begin(), requests.end(), url));
        }
        std::map<std::string, std::string> bodies, redirects;
        std::set<std::string> failing;
        std::vector<std::string> requests;

    private:
        std::mutex m_Mutex;
    };

    class FixedMeter final : public BandwidthMeter, public TransferListener {
    public:
        explicit FixedMeter(std::int64_t bitrate) : bitrate(bitrate) {}
        std::int64_t GetBitrateEstimate() override { return bitrate; }
        TransferListener* GetTransferListener() override { return this; }
        void OnTransferStart(bool, bool) override { ++starts; }
        void OnBytesTransferred(bool, int bytes, bool) override { transferred += bytes; }
        void OnTransferEnd(bool, bool) override { ++ends; }
        std::atomic<std::int64_t> bitrate;
        std::atomic<int> starts{ 0 }, ends{ 0 };
        std::atomic<std::int64_t> transferred{ 0 };
    };

    // A TS segment: PAT, PMT, a video and an audio PES with PTS ptsBase (90 kHz), the next video PES.
    Bytes TsSegment(std::int64_t pts, std::uint8_t fill) {
        auto packet = [](int pid, bool start, int cc, const Bytes& payload) {
            Bytes p(188, 0xff);
            p[0] = 0x47;
            p[1] = std::uint8_t((start ? 0x40 : 0) | ((pid >> 8) & 0x1f));
            p[2] = std::uint8_t(pid & 0xff);
            const std::size_t stuffing = 184 - payload.size();
            p[3] = std::uint8_t(0x30 | (cc & 0x0f));
            p[4] = std::uint8_t(stuffing - 1);
            if (stuffing > 1) p[5] = 0;
            std::memcpy(&p[4 + stuffing], payload.data(), payload.size());
            return p;
        };
        auto pes = [&](int streamId, std::int64_t t) {
            return Bytes{ 0x00, 0x00, 0x01, std::uint8_t(streamId), 0x00, 0x00, 0x80, 0x80, 0x05,
                          std::uint8_t(0x21 | ((t >> 29) & 0x0e)), std::uint8_t((t >> 22) & 0xff), std::uint8_t(((t >> 14) & 0xfe) | 1),
                          std::uint8_t((t >> 7) & 0xff), std::uint8_t(((t << 1) & 0xfe) | 1), fill, fill };
        };
        Bytes out;
        for (const Bytes& p : { packet(0, true, 0, { 0x00, 0x00, 0xb0, 13, 0x00, 0x01, 0xc1, 0x00, 0x00, 0x00, 0x01, 0xe1, 0x00, 0, 0, 0, 0 }),
                                packet(0x100, true, 0, { 0x00, 0x02, 0xb0, 23, 0x00, 0x01, 0xc1, 0x00, 0x00, 0xe1, 0x01, 0xf0, 0x00, 0x1b, 0xe1, 0x01,
                                                         0xf0, 0x00, 0x0f, 0xe1, 0x02, 0xf0, 0x00, 0, 0, 0, 0 }),
                                packet(0x101, true, 0, pes(0xe0, pts)), packet(0x102, true, 0, pes(0xc0, pts)), packet(0x101, true, 1, pes(0xe0, pts + 3000)) })
            out.insert(out.end(), p.begin(), p.end());
        return out;
    }

    template<typename F>
    bool WaitFor(F&& condition, int ms = 3000) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (!condition()) {
            if (std::chrono::steady_clock::now() > deadline) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return true;
    }

    // Everything a piece holds, read the way an extractor does.
    Bytes ReadAll(StreamPiece& piece, int reader = 0) {
        Bytes out;
        std::uint8_t buffer[1000];
        for (;;) {
            const std::int64_t n = piece.ReadAt(reader, std::int64_t(out.size()), buffer, sizeof buffer);
            if (n <= 0) break;
            out.insert(out.end(), buffer, buffer + n);
        }
        return out;
    }

    const char* kMultivariant = R"(#EXTM3U
#EXT-X-INDEPENDENT-SEGMENTS
#EXT-X-STREAM-INF:BANDWIDTH=500000,RESOLUTION=640x360,CODECS="avc1.64001e,mp4a.40.2"
low/index.m3u8
#EXT-X-STREAM-INF:BANDWIDTH=2000000,RESOLUTION=1280x720,CODECS="avc1.64001f,mp4a.40.2"
high/index.m3u8
)";
    std::string MediaPlaylist(int firstSequence, int count, bool ended, const std::string& extraHeader = "") {
        std::string s = "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:4\n#EXT-X-MEDIA-SEQUENCE:" + std::to_string(firstSequence) + "\n" + extraHeader;
        for (int i = firstSequence; i < firstSequence + count; ++i) s += "#EXTINF:4.0,\nseg" + std::to_string(i) + ".ts\n";
        if (ended) s += "#EXT-X-ENDLIST\n";
        return s;
    }

    struct HlsFixture {
        std::shared_ptr<FakeHttp> http = std::make_shared<FakeHttp>();
        FixedMeter meter{ 1'000'000 };
        std::shared_ptr<SegmentFetcher> fetcher = std::make_shared<SegmentFetcher>(http, &meter);
        std::atomic<std::int64_t> nowMs{ 1'000'000 };
        HlsFixture() {
            http->Set("https://x/master.m3u8", kMultivariant);
            for (const char* v : { "low", "high" }) {
                http->Set(std::string("https://x/") + v + "/index.m3u8", MediaPlaylist(0, 3, true));
                for (int i = 0; i < 3; ++i)
                    http->Set(std::string("https://x/") + v + "/seg" + std::to_string(i) + ".ts", TsSegment(900'000 + i * 360'000, std::uint8_t(v[0] + i)));
            }
        }
        std::shared_ptr<AdaptiveSource> Open(const std::string& uri = "https://x/master.m3u8") {
            return AdaptiveSource::Open(uri, "", fetcher, [this] { return nowMs.load(); });
        }
    };
}

TEST(AdaptiveStream_inferProtocol) {
    CHECK(AdaptiveSource::InferProtocol("https://a/b.m3u8?x=1", "") == AdaptiveSource::Protocol::Hls);
    CHECK(AdaptiveSource::InferProtocol("https://a/b.MPD", "") == AdaptiveSource::Protocol::Dash);
    CHECK(AdaptiveSource::InferProtocol("https://a/b", "application/x-mpegURL") == AdaptiveSource::Protocol::Hls);
    CHECK(AdaptiveSource::InferProtocol("https://a/b", "application/dash+xml") == AdaptiveSource::Protocol::Dash);
    CHECK(!AdaptiveSource::InferProtocol("https://a/b.mp4", "").has_value());
    // Util.inferContentType: .ism / .isml, with a /Manifest suffix that may ask for HLS or DASH.
    CHECK(AdaptiveSource::InferProtocol("https://a/v.ism", "") == AdaptiveSource::Protocol::SmoothStreaming);
    CHECK(AdaptiveSource::InferProtocol("https://a/v.isml/Manifest", "") == AdaptiveSource::Protocol::SmoothStreaming);
    CHECK(AdaptiveSource::InferProtocol("https://a/v.ism/manifest?token=1", "") == AdaptiveSource::Protocol::SmoothStreaming);
    CHECK(AdaptiveSource::InferProtocol("https://a/v.ism/Manifest(format=mpd-time-csf)", "") == AdaptiveSource::Protocol::Dash);
    CHECK(AdaptiveSource::InferProtocol("https://a/v.isml/Manifest(format=m3u8-aapl)", "") == AdaptiveSource::Protocol::Hls);
    CHECK(AdaptiveSource::InferProtocol("https://a/b", "application/vnd.ms-sstr+xml") == AdaptiveSource::Protocol::SmoothStreaming);
    CHECK(InferHlsContainer("https://a/s.ts?t=1") == SegmentContainer::Ts);
    CHECK(InferHlsContainer("https://a/s.aac") == SegmentContainer::PackedAudio);
    CHECK(InferHlsContainer("https://a/s.m4s") == SegmentContainer::Mp4);
    CHECK(InferHlsContainer("https://a/s.vtt") == SegmentContainer::WebVtt);
}

TEST(AdaptiveStream_hls_variantsFormOneVideoGroupWithMuxedAudio) {
    HlsFixture f;
    auto source = f.Open();
    CHECK(source->GetProtocol() == AdaptiveSource::Protocol::Hls);
    CHECK_EQ(source->Groups().size(), std::size_t(1));
    const StreamGroup& g = source->Groups()[0];
    CHECK_EQ(g.id, std::string("main"));
    CHECK(g.type == TrackType::Video);
    CHECK(g.primary);
    CHECK(!g.discoverTsCaptions); // codec declarations allow chunkless track discovery
    CHECK_EQ(g.formats.size(), std::size_t(2));
    CHECK_EQ(g.formats[1].sampleMimeType, std::string("video/avc"));
    CHECK_EQ(g.formats[1].codecs, std::string("avc1.64001f"));
    CHECK_EQ(g.formats[1].height, 720);
    CHECK_EQ(g.formats[1].bitrate, 2'000'000);
    CHECK(g.embeddedAudio.has_value());
    CHECK_EQ(g.embeddedAudio->sampleMimeType, std::string("audio/mp4a-latm"));
    const StreamWindow w = source->Window();
    CHECK(!w.dynamic);
    CHECK_EQ(w.durationUs, std::int64_t(12'000'000));
    CHECK_EQ(w.defaultPositionUs, std::int64_t(0));
    const SegmentTimeline t = source->Segments(0, 1);
    CHECK(t.ended);
    CHECK(t.container == SegmentContainer::Ts);
    CHECK_EQ(t.segments.size(), std::size_t(3));
    CHECK_EQ(t.segments[2].url, std::string("https://x/high/seg2.ts"));
    CHECK_EQ(t.segments[2].startUs, std::int64_t(8'000'000));
    CHECK_EQ(t.segments[2].sequence, std::int64_t(2));
}

TEST(AdaptiveStream_hls_exposesMuxedCaptionServicesWithoutSubtitleUrls) {
    HlsFixture f;
    f.http->Set("https://x/master.m3u8", R"(#EXTM3U
#EXT-X-MEDIA:TYPE=CLOSED-CAPTIONS,GROUP-ID="cc",NAME="English",LANGUAGE="en-US",DEFAULT=YES,AUTOSELECT=YES,INSTREAM-ID="CC1"
#EXT-X-MEDIA:TYPE=CLOSED-CAPTIONS,GROUP-ID="cc",NAME="Spanish",LANGUAGE="es",INSTREAM-ID="SERVICE12"
#EXT-X-STREAM-INF:BANDWIDTH=500000,RESOLUTION=640x360,CODECS="avc1.64001e,mp4a.40.2",CLOSED-CAPTIONS="cc"
low/index.m3u8
)");
    const auto source = f.Open();
    CHECK_EQ(source->Groups().size(), 1u);
    CHECK(!source->Groups().front().discoverTsCaptions);
    const auto& captions = source->Groups().front().embeddedCaptions;
    CHECK_EQ(captions.size(), 2u);
    if (captions.size() != 2) return;
    CHECK_EQ(captions[0].sampleMimeType, MimeTypes::APPLICATION_CEA608);
    CHECK_EQ(captions[0].accessibilityChannel, 1);
    CHECK(captions[0].selectionFlags & kSelectionFlagDefault);
    CHECK_EQ(captions[1].sampleMimeType, MimeTypes::APPLICATION_CEA708);
    CHECK_EQ(captions[1].accessibilityChannel, 12);
    CHECK_EQ(captions[1].language, "es");
    CHECK(captions[1].cueReplacementBehavior == CueReplacementBehavior::Replace);
}

TEST(AdaptiveStream_hls_redirect_resolvesAgainstTheUrlThatAnswered) {
    HlsFixture f;
    f.http->redirects["https://short/s"] = "https://x/master.m3u8";
    auto source = f.Open("https://short/s");
    CHECK(source->GetProtocol() == AdaptiveSource::Protocol::Hls);
    CHECK_EQ(source->Segments(0, 0).segments[0].url, std::string("https://x/low/seg0.ts"));
}

TEST(AdaptiveStream_hls_audioRenditionsGroupedByName) {
    HlsFixture f;
    f.http->Set("https://x/master.m3u8", R"(#EXTM3U
#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID="aac",NAME="English",LANGUAGE="en",DEFAULT=YES,URI="en/index.m3u8"
#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID="aac",NAME="Deutsch",LANGUAGE="de",URI="de/index.m3u8"
#EXT-X-STREAM-INF:BANDWIDTH=500000,RESOLUTION=640x360,CODECS="avc1.64001e,mp4a.40.2",AUDIO="aac"
low/index.m3u8
)");
    auto source = f.Open();
    CHECK_EQ(source->Groups().size(), std::size_t(3));
    CHECK(!source->Groups()[0].embeddedAudio.has_value());   // the audio comes from the renditions
    CHECK_EQ(source->Groups()[1].id, std::string("audio:English"));
    CHECK(source->Groups()[1].type == TrackType::Audio);
    CHECK_EQ(source->Groups()[2].formats[0].language, std::string("de"));
}

TEST(AdaptiveStream_hls_mediaPlaylistAlone) {
    HlsFixture f;
    auto source = f.Open("https://x/low/index.m3u8");
    CHECK_EQ(source->Groups().size(), std::size_t(1));
    CHECK_EQ(source->Groups()[0].formats.size(), std::size_t(1));
    CHECK(source->Groups()[0].embeddedAudio.has_value());
    CHECK(source->Groups()[0].discoverTsCaptions);
    CHECK_EQ(source->Segments(0, 0).segments.size(), std::size_t(3));
}

TEST(AdaptiveStream_hls_explicitCaptionNoneDisablesTsDiscovery) {
    HlsFixture f;
    f.http->Set("https://x/master.m3u8", R"(#EXTM3U
#EXT-X-STREAM-INF:BANDWIDTH=500000,RESOLUTION=640x360,CLOSED-CAPTIONS=NONE
low/index.m3u8
)");
    const auto source = f.Open();
    CHECK_EQ(source->Groups().size(), 1u);
    CHECK(source->Groups().front().embeddedCaptions.empty());
    CHECK(!source->Groups().front().discoverTsCaptions);
}

TEST(AdaptiveStream_hls_fixedTrack_loadsOnePieceWithTsTimestamps) {
    HlsFixture f;
    auto source = f.Open();
    SegmentStream::Config config;
    config.tracks = { 0 };
    SegmentStream stream(source, config);
    stream.Start(0);
    CHECK(WaitFor([&] { return stream.IsEnded(); }));
    auto piece = stream.FirstPiece();
    CHECK(piece != nullptr);
    CHECK(piece->CanOpen());
    CHECK(piece->IsLast());
    CHECK_EQ(piece->Track(), 0);
    // The first PTS (10 s) maps to the first segment's start (0).
    CHECK(piece->TimeOffsetUs() == std::optional<std::int64_t>(0));
    Bytes expected;
    for (int i = 0; i < 3; ++i) {
        const std::string& s = f.http->bodies["https://x/low/seg" + std::to_string(i) + ".ts"];
        expected.insert(expected.end(), s.begin(), s.end());
    }
    CHECK(ReadAll(*piece) == expected);
    CHECK_EQ(stream.BufferedPositionUs(), std::int64_t(12'000'000));
    CHECK(f.meter.starts.load() >= 4);   // the playlists and segments are measured
    CHECK_EQ(f.meter.starts.load(), f.meter.ends.load());
}

TEST(AdaptiveStream_hls_startPosition_choosesTheContainingSegment) {
    HlsFixture f;
    auto source = f.Open();
    SegmentStream::Config config;
    config.tracks = { 1 };
    SegmentStream stream(source, config);
    stream.Start(0);
    CHECK(WaitFor([&] { return stream.IsEnded(); }));
    stream.Start(5'000'000);
    CHECK(WaitFor([&] { return stream.IsEnded(); }));
    auto piece = stream.FirstPiece();
    CHECK_EQ(piece->StartUs(), std::int64_t(4'000'000));
    // Segment 1's PTS (14 s) on the timeline the first load set up.
    CHECK(piece->TimeOffsetUs() == std::optional<std::int64_t>(4'000'000));
}

TEST(AdaptiveStream_hls_adaptive_switchesRenditionIntoANewPiece) {
    HlsFixture f;
    f.meter.bitrate = 100'000'000;   // plenty: the high variant
    auto source = f.Open();
    SegmentStream::Config config;
    config.bandwidthMeter = &f.meter;
    config.minBufferUs = config.maxBufferUs = 6'000'000;   // two segments ahead at a time
    SegmentStream stream(source, config);
    stream.Start(0);
    CHECK(WaitFor([&] { return stream.FirstPiece() != nullptr; }));
    auto first = stream.FirstPiece();
    CHECK_EQ(first->Track(), 1);
    CHECK(WaitFor([&] { return stream.BufferedPositionUs() == 8'000'000; }));
    // Bandwidth drops: the next segment comes from the low variant, in a piece of its own.
    f.meter.bitrate = 300'000;
    stream.SetPlaybackPosition(7'000'000);
    CHECK(WaitFor([&] { return stream.IsEnded(); }));
    CHECK(first->Ended());
    auto second = first->Next();
    CHECK(second != nullptr);
    CHECK_EQ(second->Track(), 0);
    CHECK_EQ(second->StartUs(), std::int64_t(8'000'000));
    CHECK(second->IsLast());
    CHECK(second->TimeOffsetUs() == std::optional<std::int64_t>(8'000'000));
    CHECK_EQ(stream.SelectedTrack(), 0);
}

TEST(AdaptiveStream_hls_404_excludesTheTrack) {
    HlsFixture f;
    f.meter.bitrate = 100'000'000;
    f.http->failing.insert("https://x/high/seg0.ts");
    auto source = f.Open();
    SegmentStream::Config config;
    config.bandwidthMeter = &f.meter;
    SegmentStream stream(source, config);
    stream.Start(0);
    CHECK(WaitFor([&] { return stream.FirstPiece() != nullptr; }));
    CHECK_EQ(stream.FirstPiece()->Track(), 0);
    CHECK(stream.Error().empty());
}

TEST(AdaptiveStream_hls_aes128) {
    HlsFixture f;
    const Bytes key = { 0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6, 0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c };
    const Bytes cipher = { 0x0b, 0xd3, 0xb0, 0x37, 0x0b, 0xd8, 0xec, 0x6a, 0x41, 0x93, 0xcf, 0xeb, 0x80, 0x2b, 0x13, 0x93, 0xd8, 0xda, 0xfa, 0x58, 0x5a, 0x8b,
                           0x04, 0xb1, 0x11, 0x91, 0xb6, 0x94, 0x54, 0x9e, 0x8f, 0xfa, 0x66, 0xa7, 0x6b, 0x89, 0x6a, 0xf8, 0xe4, 0x10, 0x8b, 0xcf, 0xd6, 0x94,
                           0x89, 0x42, 0x96, 0x9c, 0xc0, 0x3e, 0x1e, 0x67, 0x8f, 0xf8, 0x6d, 0xcc, 0xd6, 0x7a, 0xea, 0x4a, 0x8f, 0x5e, 0xd3, 0xbf };
    f.http->Set("https://x/key.bin", key);
    f.http->Set("https://x/enc.m3u8", "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXT-X-KEY:METHOD=AES-128,URI=\"key.bin\",IV=0x000102030405060708090a0b0c0d0e0f\n"
                                      "#EXTINF:4.0,\nenc.aac\n#EXT-X-ENDLIST\n");
    f.http->Set("https://x/enc.aac", cipher);
    auto source = f.Open("https://x/enc.m3u8");
    SegmentStream stream(source, {});
    stream.Start(0);
    CHECK(WaitFor([&] { return stream.IsEnded(); }));
    auto piece = stream.FirstPiece();
    CHECK(piece->Container() == SegmentContainer::PackedAudio);
    const Bytes plain = ReadAll(*piece);
    CHECK_EQ(std::string(plain.begin(), plain.end()), std::string("kiln adaptive streaming: AES-128 segment decryption check!"));
    // Packed audio without an ID3 timestamp starts at the segment's start.
    CHECK(piece->TimeOffsetUs() == std::optional<std::int64_t>(0));
}

TEST(AdaptiveStream_hls_drmKeyChangesSplitPiecesWithoutChangingInit) {
    HlsFixture f;
    f.http->Set("https://x/protected.m3u8", R"(#EXTM3U
#EXT-X-VERSION:7
#EXT-X-TARGETDURATION:2
#EXT-X-MAP:URI="init.mp4"
#EXT-X-KEY:METHOD=SAMPLE-AES,KEYFORMAT="com.microsoft.playready",URI="data:text/plain;base64,Zmlyc3Q="
#EXTINF:2,
a0.m4s
#EXTINF:2,
a1.m4s
#EXT-X-KEY:METHOD=SAMPLE-AES,KEYFORMAT="com.microsoft.playready",URI="data:text/plain;base64,c2Vjb25k"
#EXTINF:2,
b.m4s
#EXT-X-KEY:METHOD=NONE
#EXTINF:2,
clear.m4s
#EXT-X-ENDLIST
)");
    for (auto* file : { "init.mp4", "a0.m4s", "a1.m4s", "b.m4s", "clear.m4s" })
        f.http->Set(std::string("https://x/") + file, std::string(file));
    auto source = f.Open("https://x/protected.m3u8");
    const auto timeline = source->Segments(0, 0);
    CHECK(timeline.segments.size() == 4);
    if (timeline.segments.size() != 4) return;
    const auto& a = timeline.segments[0];
    const auto& b = timeline.segments[2];
    CHECK(a.drmInitData && b.drmInitData && *a.drmInitData != *b.drmInitData);
    CHECK(a.drmInitData && a.drmInitData->schemeType == "cbcs" && a.drmInitData->schemeDatas.front().uuid == kPlayreadyUuid);
    CHECK(a.drmInitData == timeline.segments[1].drmInitData && !timeline.segments[3].drmInitData);
    CHECK(a.init == b.init && a.discontinuity == b.discontinuity && a.keyUrl.empty() && b.keyUrl.empty());
    SegmentStream stream(source, {});
    stream.Start(0);
    CHECK(WaitFor([&] { return stream.IsEnded(); }));
    const auto first = stream.FirstPiece();
    const auto second = first ? first->Next() : nullptr;
    const auto clear = second ? second->Next() : nullptr;
    CHECK(first && first->Protection() && a.drmInitData && *first->Protection() == *a.drmInitData && first->StartUs() == 0);
    CHECK(second && second->Protection() && b.drmInitData && *second->Protection() == *b.drmInitData && second->StartUs() == 4'000'000);
    CHECK(clear && !clear->Protection() && clear->StartUs() == 6'000'000 && !clear->Next());
}

TEST(AdaptiveStream_dash_drmFollowsTheSelectedPeriod) {
    HlsFixture f;
    const auto period = [](const char* t, std::string_view kid = {}) {
        const auto protection = kid.empty() ? std::string{} :
            "<ContentProtection schemeIdUri=\"urn:mpeg:dash:mp4protection:2011\" value=\"cenc\" cenc:default_KID=\"" + std::string(kid) + "\"/>";
        return std::string("<Period start=\"") + t + "\"><AdaptationSet id=\"1\" contentType=\"audio\" mimeType=\"audio/mp4\" codecs=\"mp4a.40.2\">" + protection +
            "<Representation id=\"r\" bandwidth=\"64000\"><SegmentTemplate timescale=\"1\" duration=\"2\" "
            "initialization=\"init.mp4\" media=\"audio.m4s\"/></Representation></AdaptationSet></Period>";
    };
    f.http->Set("https://d/protected.mpd", "<MPD xmlns:cenc=\"urn:mpeg:cenc:2013\" type=\"static\" mediaPresentationDuration=\"PT8S\">" + period("PT0S") +
        period("PT2S", "11223344-5566-7788-9900-aabbccddeeff") + period("PT4S", "22223344-5566-7788-9900-aabbccddeeff") + period("PT6S") + "</MPD>");
    auto source = f.Open("https://d/protected.mpd");
    const auto timeline = source->Segments(0, 0);
    CHECK(timeline.segments.size() == 4);
    if (timeline.segments.size() != 4) return;
    const auto& first = timeline.segments[1];
    const auto& second = timeline.segments[2];
    CHECK(!timeline.segments.front().drmInitData && !timeline.segments.back().drmInitData);
    CHECK(first.drmInitData && second.drmInitData && *first.drmInitData != *second.drmInitData);
    CHECK(first.drmInitData && first.drmInitData->schemeDatas.front().uuid == kCommonPsshUuid);
    CHECK(second.drmInitData && second.drmInitData->schemeType == "cenc" && second.discontinuity == 2 && second.startUs == 4'000'000);
}

TEST(AdaptiveStream_hls_live_refreshesAndWaitsForSegments) {
    HlsFixture f;
    f.http->Set("https://x/live.m3u8", MediaPlaylist(10, 4, false));
    for (int i = 10; i < 20; ++i) f.http->Set("https://x/seg" + std::to_string(i) + ".ts", TsSegment(900'000 + i * 360'000, std::uint8_t(i)));
    auto source = f.Open("https://x/live.m3u8");
    StreamWindow w = source->Window();
    CHECK(w.dynamic);
    CHECK_EQ(w.durationUs, std::int64_t(16'000'000));
    CHECK_EQ(w.liveConfiguration->targetOffsetMs, std::int64_t(12000));   // three target durations
    // No hold back and no item speeds: unit speed (HlsMediaSource.updateLiveConfiguration); no
    // program date-time: no wall-clock window start.
    CHECK(w.liveConfiguration->minPlaybackSpeed == 1.f && w.liveConfiguration->maxPlaybackSpeed == 1.f);
    CHECK_EQ(w.windowStartTimeMs, kTimeUnset);
    CHECK_EQ(w.defaultPositionUs, std::int64_t(4'000'000));      // the segment containing 16 - 12 s
    SegmentStream stream(source, {});
    stream.Start(w.startUs + w.defaultPositionUs);
    CHECK(WaitFor([&] { return stream.BufferedPositionUs() == 16'000'000; }));
    CHECK_EQ(stream.FirstPiece()->StartUs(), std::int64_t(4'000'000));
    CHECK(!stream.IsEnded());
    // The playlist slides on; it is loaded again after the target duration.
    f.http->Set("https://x/live.m3u8", MediaPlaylist(12, 4, false));
    f.nowMs += 4000;
    CHECK(WaitFor([&] { return stream.BufferedPositionUs() == 24'000'000; }));
    // Start time of the new playlist: segment 12 starts 8 s after segment 10.
    w = source->Window();
    CHECK_EQ(w.startUs, std::int64_t(8'000'000));
    // The end tag ends the stream.
    f.http->Set("https://x/live.m3u8", MediaPlaylist(12, 5, true));
    f.nowMs += 4000;
    CHECK(WaitFor([&] { return stream.IsEnded(); }));
    CHECK_EQ(stream.BufferedPositionUs(), std::int64_t(28'000'000));
    CHECK(stream.FirstPiece()->Next() == nullptr);   // one piece throughout
}

// The window is of the variant that plays, not of the first one: that one is not loaded again.
TEST(AdaptiveStream_hls_live_windowFollowsThePlayingVariant) {
    HlsFixture f;
    for (const char* v : { "low", "high" }) f.http->Set(std::string("https://x/") + v + "/index.m3u8", MediaPlaylist(10, 4, false));
    auto source = f.Open();
    CHECK_EQ(source->Window().startUs, std::int64_t(0));
    const auto group = source->Groups().at(0);
    const auto high = std::ranges::find(group.formats, 1280, &Format::width) - group.formats.begin();
    CHECK_EQ(source->Segments(0, int(high)).segments.front().startUs, std::int64_t(0));
    for (int first : { 12, 15 }) {
        f.http->Set("https://x/high/index.m3u8", MediaPlaylist(first, 4, false));
        f.nowMs += 4000;
        CHECK_EQ(source->Segments(0, int(high)).segments.front().startUs, std::int64_t(first - 10) * 4'000'000);
        CHECK_EQ(source->Window().startUs, std::int64_t(first - 10) * 4'000'000);
        CHECK(source->Window().dynamic);
    }
    // Back at the other one: on the same timeline, and it is what the window follows again.
    f.http->Set("https://x/low/index.m3u8", MediaPlaylist(16, 4, false));
    f.nowMs += 4000;
    CHECK_EQ(source->Segments(0, 1 - int(high)).segments.front().startUs, std::int64_t(24'000'000));
    CHECK_EQ(source->Window().startUs, std::int64_t(24'000'000));
}

TEST(AdaptiveStream_piece_readersAndEviction) {
    HlsFixture f;
    auto source = f.Open();
    SegmentStream::Config config;
    config.tracks = { 0 };
    config.readers = 2;
    SegmentStream stream(source, config);
    stream.Start(0);
    CHECK(WaitFor([&] { return stream.IsEnded(); }));
    auto piece = stream.FirstPiece();
    const Bytes a = ReadAll(*piece, 0);
    // The other reader still holds the segments back: it reads the same bytes.
    CHECK(ReadAll(*piece, 1) == a);
    CHECK(!piece->IsWaiting(0));
    // Both read to the end: early segments are gone, a read there fails.
    std::uint8_t byte = 0;
    CHECK_EQ(piece->ReadAt(0, 0, &byte, 1), std::int64_t(-1));
    CHECK_EQ(piece->ReadAt(0, std::int64_t(a.size()), &byte, 1), std::int64_t(0));
}

// --- DASH ------------------------------------------------------------------------------------------
namespace {
    const char* kTemplateMpd = R"(<?xml version="1.0"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="static" mediaPresentationDuration="PT8S" minBufferTime="PT2S">
  <Period id="0" start="PT0S">
    <AdaptationSet id="1" mimeType="video/mp4" segmentAlignment="true">
      <SegmentTemplate timescale="1000" duration="2000" initialization="init-$RepresentationID$.mp4" media="$RepresentationID$-$Number$.m4s" startNumber="1" presentationTimeOffset="500"/>
      <Representation id="v1" bandwidth="400000" width="640" height="360" codecs="avc1.4d401e"/>
      <Representation id="v2" bandwidth="1500000" width="1280" height="720" codecs="avc1.4d401f"/>
    </AdaptationSet>
    <AdaptationSet id="2" mimeType="audio/mp4" lang="en">
      <SegmentTemplate timescale="1000" duration="2000" initialization="init-$RepresentationID$.mp4" media="$RepresentationID$-$Number$.m4s" startNumber="1"/>
      <Representation id="a1" bandwidth="128000" codecs="mp4a.40.2" audioSamplingRate="48000"/>
    </AdaptationSet>
  </Period>
</MPD>
)";
}

TEST(AdaptiveStream_dash_template_groupsSegmentsAndOffsets) {
    HlsFixture f;
    f.http->Set("https://d/m.mpd", kTemplateMpd);
    for (const char* r : { "v1", "v2", "a1" }) {
        f.http->Set(std::string("https://d/init-") + r + ".mp4", std::string("INIT") + r);
        for (int n = 1; n <= 4; ++n) f.http->Set(std::string("https://d/") + r + "-" + std::to_string(n) + ".m4s", std::string("SEG") + r + std::to_string(n));
    }
    auto source = AdaptiveSource::Open("https://d/m.mpd", "", f.fetcher, [&] { return f.nowMs.load(); });
    CHECK(source->GetProtocol() == AdaptiveSource::Protocol::Dash);
    CHECK_EQ(source->Groups().size(), std::size_t(2));
    CHECK(source->Groups()[0].type == TrackType::Video);
    CHECK(source->Groups()[0].primary);
    CHECK_EQ(source->Groups()[0].formats.size(), std::size_t(2));
    CHECK(source->Groups()[1].type == TrackType::Audio);
    CHECK_EQ(source->Window().durationUs, std::int64_t(8'000'000));
    const SegmentTimeline t = source->Segments(0, 1);
    CHECK(t.ended);
    CHECK(t.container == SegmentContainer::Mp4);
    CHECK_EQ(t.segments.size(), std::size_t(4));
    CHECK_EQ(t.segments[0].url, std::string("https://d/v2-1.m4s"));
    CHECK_EQ(t.segments[3].startUs, std::int64_t(6'000'000));
    CHECK_EQ(t.segments[0].timeOffsetUs, std::int64_t(-500'000));   // period start - presentation time offset
    CHECK(t.segments[0].init != nullptr);
    CHECK_EQ(t.segments[0].init->url, std::string("https://d/init-v2.mp4"));

    SegmentStream::Config config;
    config.group = 1;
    SegmentStream audio(source, config);
    audio.Start(3'000'000);
    CHECK(WaitFor([&] { return audio.IsEnded(); }));
    auto piece = audio.FirstPiece();
    CHECK_EQ(piece->StartUs(), std::int64_t(2'000'000));
    // The platform's MP4 extractor counts from the piece's first fragment: its segment's start.
    CHECK(piece->TimeOffsetUs() == std::optional<std::int64_t>(2'000'000));
    const Bytes bytes = ReadAll(*piece);
    CHECK_EQ(std::string(bytes.begin(), bytes.end()), std::string("INITa1SEGa12SEGa13SEGa14"));
}

TEST(AdaptiveStream_dash_readsCaptionServicesFromGroupedVideoSets) {
    HlsFixture f;
    const auto open = [&](std::string scheme, std::string value) {
        f.http->Set("https://d/cc.mpd", R"(<MPD type="static" mediaPresentationDuration="PT2S">
          <Period><AdaptationSet id="1" mimeType="video/mp4">
            <SupplementalProperty schemeIdUri="urn:mpeg:dash:adaptation-set-switching:2016" value="2"/>
            <Representation id="v1" codecs="avc1.64001e" bandwidth="128"><BaseURL>v1.mp4</BaseURL></Representation>
          </AdaptationSet><AdaptationSet id="2" mimeType="video/mp4">
            <Accessibility schemeIdUri=")" + scheme + R"(" value=")" + value + R"("/>
            <Representation id="v2" codecs="avc1.64001e" bandwidth="256"><BaseURL>v2.mp4</BaseURL></Representation>
          </AdaptationSet></Period></MPD>)");
        auto s = AdaptiveSource::Open("https://d/cc.mpd", "", f.fetcher, [&] { return f.nowMs.load(); });
        CHECK_EQ(s->Groups().size(), 1u);
        return s->Groups().front().embeddedCaptions;
    };
    auto captions = open("urn:scte:dash:cc:cea-608:2015", "CC1=eng;CC3=spa");
    CHECK_EQ(captions.size(), 2u);
    if (captions.size() == 2) {
        CHECK_EQ(captions[0].sampleMimeType, MimeTypes::APPLICATION_CEA608);
        CHECK_EQ(captions[0].language, NormalizeLanguageCode("eng"));
        CHECK_EQ(captions[1].accessibilityChannel, 3);
        CHECK_EQ(captions[1].id, "2:cea608:3");
    }
    captions = open("urn:scte:dash:cc:cea-708:2015", "1=lang:eng;4=lang:spa,er:1");
    CHECK_EQ(captions.size(), 2u);
    if (captions.size() == 2) {
        CHECK_EQ(captions[1].sampleMimeType, MimeTypes::APPLICATION_CEA708);
        CHECK_EQ(captions[1].accessibilityChannel, 4);
    }
    captions = open("urn:scte:dash:cc:cea-708:2015", "1=lang:eng;invalid");
    CHECK_EQ(captions.size(), 1u);
    if (!captions.empty()) {
        CHECK_EQ(captions[0].accessibilityChannel, -1);
        CHECK_EQ(captions[0].id, "2:cea708");
    }
}

TEST(AdaptiveStream_dash_ttmlDocumentsKeepTheirPeriodTimeline) {
    HlsFixture f;
    f.http->Set("https://d/ttml.mpd", R"(<MPD type="static" mediaPresentationDuration="PT6S">
        <Period start="PT0S" duration="PT2S"><AdaptationSet id="7" mimeType="application/ttml+xml" lang="en">
          <Representation id="sub" bandwidth="16"><BaseURL>first.xml</BaseURL></Representation>
        </AdaptationSet></Period>
        <Period start="PT2S" duration="PT4S"><AdaptationSet id="7" mimeType="application/ttml+xml" lang="en">
          <SegmentTemplate timescale="1000" media="text-$Number$.xml" presentationTimeOffset="500"
                           duration="2000" startNumber="1"/>
          <Representation id="sub" bandwidth="16"/>
        </AdaptationSet></Period></MPD>)");
    f.http->Set("https://d/text-1.xml", R"(<tt xmlns="http://www.w3.org/ns/ttml"><body><p begin="1s" end="2s">One</p></body></tt>)");
    f.http->Set("https://d/text-2.xml", R"(<tt xmlns="http://www.w3.org/ns/ttml"><body><p begin="2.75s" end="3.5s">Two</p></body></tt>)");
    auto source = AdaptiveSource::Open("https://d/ttml.mpd", "", f.fetcher, [&] { return f.nowMs.load(); });
    CHECK_EQ(source->Groups().size(), 1u);
    if (source->Groups().empty()) return;
    CHECK(source->Groups()[0].type == TrackType::Text);
    const auto timeline = source->Segments(0, 0);
    CHECK(timeline.container == SegmentContainer::Ttml);
    SegmentStream stream(source, {});
    stream.Start(2'000'000);
    CHECK(WaitFor([&] { return stream.IsEnded(); }));
    auto piece = stream.FirstPiece();
    for (int index = 0; index < 2; ++index) {
        CHECK(piece && piece->IsComplete() && piece->Container() == SegmentContainer::Ttml);
        if (!piece) return;
        const auto offset = piece->TimeOffsetUs();
        // DashManifestParser ignores presentationTimeOffset for standalone text.
        CHECK_EQ(offset.value_or(kTimeUnset), 2'000'000);
        const auto cues = TtmlParser().ParseAll(ReadAll(*piece));
        CHECK_EQ(cues.size(), 1u);
        if (!cues.empty()) {
            CHECK_EQ(cues[0].startTimeUs + offset.value_or(0), index == 0 ? 3'000'000 : 4'750'000);
            CHECK(cues[0].cues.size() == 1 && cues[0].cues[0].text.Text() == (index == 0 ? "One" : "Two"));
        }
        piece = piece->Next();
    }
}

TEST(AdaptiveStream_dash_segmentBase_loadsTheSidx) {
    HlsFixture f;
    f.http->Set("https://d/s.mpd", R"(<?xml version="1.0"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="static" mediaPresentationDuration="PT5S">
  <Period>
    <AdaptationSet mimeType="audio/mp4">
      <Representation id="a" bandwidth="64000" codecs="mp4a.40.2">
        <BaseURL>audio.mp4</BaseURL>
        <SegmentBase indexRange="8-63"><Initialization range="0-7"/></SegmentBase>
      </Representation>
    </AdaptationSet>
  </Period>
</MPD>
)");
    Bytes file = { 0, 0, 0, 8, 'f', 't', 'y', 'p' };
    const Bytes sidx = { 0, 0, 0, 56, 's', 'i', 'd', 'x', 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0x03, 0xe8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2,
                         0, 0, 0, 4, 0, 0, 0x07, 0xd0, 0x90, 0, 0, 0, 0, 0, 0, 5, 0, 0, 0x0b, 0xb8, 0x90, 0, 0, 0 };
    file.insert(file.end(), sidx.begin(), sidx.end());
    for (char c : std::string("AAAABBBBB")) file.push_back(std::uint8_t(c));
    f.http->Set("https://d/audio.mp4", file);
    auto source = AdaptiveSource::Open("https://d/s.mpd", "", f.fetcher, [&] { return f.nowMs.load(); });
    const SegmentTimeline t = source->Segments(0, 0);
    CHECK_EQ(t.segments.size(), std::size_t(2));
    CHECK_EQ(t.segments[1].offset, std::int64_t(68));
    CHECK_EQ(t.segments[1].length, std::int64_t(5));
    CHECK_EQ(t.segments[1].startUs, std::int64_t(2'000'000));
    CHECK_EQ(t.segments[1].durationUs, std::int64_t(3'000'000));
    CHECK_EQ(f.http->Count("https://d/audio.mp4"), 1);   // the init and index ranges in one request
    CHECK_EQ(source->Segments(0, 0).segments.size(), std::size_t(2));
    CHECK_EQ(f.http->Count("https://d/audio.mp4"), 1);   // kept
    SegmentStream stream(source, {});
    stream.Start(0);
    CHECK(WaitFor([&] { return stream.IsEnded(); }));
    CHECK_EQ(f.http->Count("https://d/audio.mp4"), 3);   // then the two segments, and not the init again
    const Bytes bytes = ReadAll(*stream.FirstPiece());
    CHECK_EQ(bytes.size(), std::size_t(17));   // the initialization range and the two fragments
    CHECK_EQ(std::string(bytes.begin() + 8, bytes.end()), std::string("AAAABBBBB"));
}

TEST(AdaptiveStream_dash_segmentBase_loadsWebmCues) {
    const auto element = [](std::uint32_t id, const Bytes& body) {
        Bytes out;
        for (int shift = 24; shift >= 0; shift -= 8)
            if (id >> shift) out.push_back(std::uint8_t(id >> shift));
        out.push_back(0x40);   // a two-byte size
        out.push_back(std::uint8_t(body.size()));
        out.insert(out.end(), body.begin(), body.end());
        return out;
    };
    const auto join = [](std::initializer_list<Bytes> parts) {
        Bytes out;
        for (const auto& part : parts) out.insert(out.end(), part.begin(), part.end());
        return out;
    };
    const auto track = [&](std::uint8_t number, std::uint8_t type) { return element(0xae, join({ element(0xd7, { number }), element(0x83, { type }) })); };
    const auto cue = [&](std::uint8_t time, std::uint8_t onTrack, std::uint8_t cluster) {
        return element(0xbb, join({ element(0xb3, { time }), element(0xb7, join({ element(0xf7, { onTrack }), element(0xf1, { cluster }) })) }));
    };
    // 10 ms timecodes and 500 of them; the video is track 2. Clusters of four and five bytes.
    const Bytes info = element(0x1549a966, join({ element(0x2ad7b1, { 0x98, 0x96, 0x80 }), element(0x4489, { 0x43, 0xfa, 0, 0 }) }));
    const Bytes tracks = element(0x1654ae6b, join({ track(1, 2), track(2, 1) }));
    const std::size_t before = info.size() + tracks.size();
    const auto cuesAt = [&](std::uint8_t first) {
        // Out of order, with another track's cue and one past the end.
        return element(0x1c53bb6b, join({ cue(200, 2, std::uint8_t(first + 4)), cue(0, 1, first), cue(0, 2, first), element(0xbb, join({ element(0xb3, { 1, 0xf5 }),
                                           element(0xb7, join({ element(0xf7, { 2 }), element(0xf1, { std::uint8_t(first + 8) }) })) })) }));
    };
    const Bytes cues = cuesAt(std::uint8_t(before + cuesAt(0).size()));
    const Bytes head = element(0x1a45dfa3, {});
    Bytes file = join({ head, element(0x18538067, join({ info, tracks, cues, { 'A', 'A', 'A', 'A', 'B', 'B', 'B', 'B', 'B' } })) });
    const std::size_t indexAt = file.size() - 9 - cues.size();

    const Bytes header(file.begin(), file.begin() + std::ptrdiff_t(indexAt));
    CHECK(!ParseCues(header, {}));
    CHECK(!ParseCues({}, cues));
    CHECK(!ParseSidx(file, 0));

    // The ranges adjoining, as packagers write them, and apart.
    for (const bool apart : { false, true }) {
        HlsFixture f;
        f.http->Set("https://d/s.mpd", std::format(R"(<?xml version="1.0"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="static" mediaPresentationDuration="PT5S">
  <Period>
    <AdaptationSet mimeType="video/webm">
      <Representation id="v" bandwidth="64000" codecs="vp9">
        <BaseURL>video.webm</BaseURL>
        <SegmentBase indexRange="{}-{}"><Initialization range="0-{}"/></SegmentBase>
      </Representation>
    </AdaptationSet>
  </Period>
</MPD>
)", indexAt, indexAt + cues.size() - 1, indexAt - 1));
        Bytes served = file;
        if (apart) {
            // Cues after the clusters.
            served = join({ head, element(0x18538067, join({ info, tracks, { 'A', 'A', 'A', 'A', 'B', 'B', 'B', 'B', 'B' }, cuesAt(std::uint8_t(before)) })) });
            f.http->Set("https://d/s.mpd", std::format(R"(<?xml version="1.0"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="static" mediaPresentationDuration="PT5S">
  <Period><AdaptationSet mimeType="video/webm"><Representation id="v" bandwidth="64000" codecs="vp9"><BaseURL>video.webm</BaseURL>
    <SegmentBase indexRange="{}-{}"><Initialization range="0-{}"/></SegmentBase>
  </Representation></AdaptationSet></Period>
</MPD>
)", indexAt + 9, served.size() - 1, indexAt - 1));
        }
        f.http->Set("https://d/video.webm", served);
        auto source = AdaptiveSource::Open("https://d/s.mpd", "", f.fetcher, [&] { return f.nowMs.load(); });
        const SegmentTimeline t = source->Segments(0, 0);
        CHECK(t.container == SegmentContainer::WebM);
        CHECK_EQ(t.segments.size(), std::size_t(2));
        if (t.segments.size() != 2) continue;
        CHECK_EQ(t.segments[0].startUs, std::int64_t(0));
        CHECK_EQ(t.segments[0].durationUs, std::int64_t(2'000'000));
        CHECK_EQ(t.segments[1].startUs, std::int64_t(2'000'000));
        CHECK_EQ(t.segments[1].durationUs, std::int64_t(3'000'000));
        SegmentStream stream(source, {});
        stream.Start(0);
        CHECK(WaitFor([&] { return stream.IsEnded(); }));
        // A piece per segment, each with the initialization in front.
        std::shared_ptr<StreamPiece> piece = stream.FirstPiece();
        for (const std::string_view cluster : { "AAAA", "BBBBB" }) {
            CHECK(piece && piece->IsComplete());
            if (!piece) break;
            const Bytes bytes = ReadAll(*piece);
            CHECK_EQ(std::string(bytes.begin(), bytes.begin() + std::ptrdiff_t(indexAt)), std::string(header.begin(), header.end()));
            CHECK(std::string(bytes.begin() + std::ptrdiff_t(indexAt), bytes.end()).starts_with(cluster));   // the last one runs to the end of the file
            piece = piece->Next();
        }
        CHECK(!piece);
        // The initialization once (with the index, or for it), the index when it is apart, and two segments.
        CHECK_EQ(f.http->Count("https://d/video.webm"), apart ? 4 : 3);
    }
}

// Nothing is read before the position is known: it would be the wrong part, or read twice.
TEST(AdaptiveStream_readsNothingBeforeItStarts) {
    HlsFixture f;
    auto source = f.Open();
    SegmentStream stream(source, {});
    CHECK(!WaitFor([&] { return f.http->Count("https://x/low/seg0.ts") + f.http->Count("https://x/high/seg0.ts") > 0 || stream.IsLoading(); }, 50));
    stream.Start(4'500'000);
    CHECK(WaitFor([&] { return stream.IsEnded(); }));
    CHECK_EQ(f.http->Count("https://x/low/seg0.ts") + f.http->Count("https://x/high/seg0.ts"), 0);
}

TEST(AdaptiveStream_dash_live_window) {
    HlsFixture f;
    // Two minutes after availabilityStartTime, 4 s segments, a 60 s time shift buffer.
    f.nowMs = 1'700'000'120'000;
    f.http->Set("https://d/live.mpd", R"(<?xml version="1.0"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="dynamic" availabilityStartTime="2023-11-14T22:13:20Z" minimumUpdatePeriod="PT10S" timeShiftBufferDepth="PT60S" suggestedPresentationDelay="PT12S">
  <Period id="p" start="PT0S">
    <AdaptationSet mimeType="video/mp4">
      <SegmentTemplate timescale="1" duration="4" media="v-$Number$.m4s" initialization="v-init.mp4" startNumber="0"/>
      <Representation id="v" bandwidth="500000" width="640" height="360" codecs="avc1.4d401e"/>
    </AdaptationSet>
  </Period>
</MPD>
)");
    auto source = AdaptiveSource::Open("https://d/live.mpd", "", f.fetcher, [&] { return f.nowMs.load(); });
    const StreamWindow w = source->Window();
    CHECK(w.dynamic);
    CHECK_EQ(w.startUs + w.durationUs, std::int64_t(120'000'000));   // the last complete segment ends now
    CHECK_EQ(w.durationUs, std::int64_t(60'000'000));
    CHECK_EQ(w.liveConfiguration->targetOffsetMs, std::int64_t(12000));
    CHECK_EQ(w.defaultPositionUs, std::int64_t(48'000'000));
    CHECK_EQ(w.windowStartTimeMs, std::int64_t(1'700'000'060'000));
    CHECK_EQ(w.liveConfiguration->minOffsetMs, std::int64_t(0));
    CHECK_EQ(w.liveConfiguration->maxOffsetMs, std::int64_t(60'000));
    CHECK(w.liveConfiguration->minPlaybackSpeed == 1.f && w.liveConfiguration->maxPlaybackSpeed == 1.f);
    const SegmentTimeline t = source->Segments(0, 0);
    CHECK(!t.ended);
    CHECK(!t.segments.empty());
    CHECK_EQ(t.segments.back().EndUs(), std::int64_t(120'000'000));
}

// DashMediaSource.updateLiveConfiguration: the item's values win over the manifest's
// ServiceDescription, within the window; the target then sticks.
TEST(AdaptiveStream_dash_live_configurationFromItemAndServiceDescription) {
    HlsFixture f;
    f.nowMs = 1'700'000'120'000;
    f.http->Set("https://d/ll.mpd", R"(<?xml version="1.0"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="dynamic" availabilityStartTime="2023-11-14T22:13:20Z" minimumUpdatePeriod="PT10S" timeShiftBufferDepth="PT60S">
  <ServiceDescription id="0">
    <Latency target="4000" min="2000" max="8000"/>
    <PlaybackRate min="0.96" max="1.04"/>
  </ServiceDescription>
  <Period id="p" start="PT0S">
    <AdaptationSet mimeType="video/mp4">
      <SegmentTemplate timescale="1" duration="4" media="v-$Number$.m4s" initialization="v-init.mp4" startNumber="0"/>
      <Representation id="v" bandwidth="500000" width="640" height="360" codecs="avc1.4d401e"/>
    </AdaptationSet>
  </Period>
</MPD>
)");
    auto source = AdaptiveSource::Open("https://d/ll.mpd", "", f.fetcher, [&] { return f.nowMs.load(); });
    StreamWindow w = source->Window();
    CHECK_EQ(w.liveConfiguration->targetOffsetMs, std::int64_t(4000));
    CHECK_EQ(w.liveConfiguration->minOffsetMs, std::int64_t(2000));
    CHECK_EQ(w.liveConfiguration->maxOffsetMs, std::int64_t(8000));
    CHECK(w.liveConfiguration->minPlaybackSpeed == 0.96f && w.liveConfiguration->maxPlaybackSpeed == 1.04f);

    auto overridden = AdaptiveSource::Open("https://d/ll.mpd", "", f.fetcher, [&] { return f.nowMs.load(); });
    MediaItem::LiveConfiguration item;
    item.targetOffsetMs = 6000;
    item.maxOffsetMs = 20'000;
    item.maxPlaybackSpeed = 1.1f;
    overridden->SetLiveConfiguration(item);
    w = overridden->Window();
    CHECK_EQ(w.liveConfiguration->targetOffsetMs, std::int64_t(6000));
    CHECK_EQ(w.liveConfiguration->maxOffsetMs, std::int64_t(20'000));
    CHECK(w.liveConfiguration->minPlaybackSpeed == 0.96f && w.liveConfiguration->maxPlaybackSpeed == 1.1f);
    f.nowMs += 4000;
    CHECK_EQ(overridden->Window().liveConfiguration->targetOffsetMs, std::int64_t(6000));
}

namespace {
    // A box: size, type, body.
    Bytes Box(const char* type, const Bytes& body) {
        Bytes out(8);
        const std::uint32_t size = std::uint32_t(body.size() + 8);
        out[0] = std::uint8_t(size >> 24), out[1] = std::uint8_t(size >> 16), out[2] = std::uint8_t(size >> 8), out[3] = std::uint8_t(size);
        std::memcpy(&out[4], type, 4);
        out.insert(out.end(), body.begin(), body.end());
        return out;
    }
    Bytes Cat(std::initializer_list<Bytes> parts) {
        Bytes out;
        for (const auto& p : parts) out.insert(out.end(), p.begin(), p.end());
        return out;
    }
    Bytes Words(std::initializer_list<std::uint32_t> values) {
        Bytes bytes;
        for (auto value : values)
            bytes.insert(bytes.end(), { std::uint8_t(value >> 24), std::uint8_t(value >> 16), std::uint8_t(value >> 8), std::uint8_t(value) });
        return bytes;
    }
    Bytes Mp4TextInit(const char* codec, std::uint32_t duration = 0, std::uint32_t size = 0) {
        const auto stsd = Box("stsd", Cat({ Words({ 0, 1 }), Box(codec, Bytes(8)) }));
        const auto mdia = Box("mdia", Cat({ Box("mdhd", Words({ 0, 0, 0, 1000, 0 })), Box("minf", Box("stbl", stsd)) }));
        const auto trak = Box("trak", Cat({ Box("tkhd", Words({ 0, 0, 0, 1, 0, 0 })), mdia }));
        return Box("moov", Cat({ trak, Box("mvex", Box("trex", Words({ 0, 1, 1, duration, size, 0 }))) }));
    }
    // A SmoothStreaming fragment: moof (mfhd, traf with tfhd for trackId) and an mdat.
    Bytes SsFragment(std::uint32_t trackId, std::uint8_t fill) {
        const Bytes tfhd = Box("tfhd", { 0, 0, 0, 0, std::uint8_t(trackId >> 24), std::uint8_t(trackId >> 16), std::uint8_t(trackId >> 8), std::uint8_t(trackId) });
        return Cat({ Box("moof", Cat({ Box("mfhd", { 0, 0, 0, 0, 0, 0, 0, 1 }), Box("traf", tfhd) })), Box("mdat", Bytes(4, fill)) });
    }
    // The body of the first box of type found depth-first within containers.
    std::optional<Bytes> FindBox(const Bytes& bytes, const std::string& path) {
        Bytes current = bytes;
        std::size_t from = 0;
        std::string rest = path;
        while (!rest.empty()) {
            const std::string type = rest.substr(0, 4);
            rest = rest.size() > 5 ? rest.substr(5) : "";
            bool found = false;
            std::size_t at = from;
            while (at + 8 <= current.size()) {
                const std::uint32_t size = std::uint32_t(current[at]) << 24 | std::uint32_t(current[at + 1]) << 16 | std::uint32_t(current[at + 2]) << 8 | current[at + 3];
                if (size < 8 || at + size > current.size()) return std::nullopt;
                if (std::memcmp(&current[at + 4], type.data(), 4) == 0) {
                    current = Bytes(current.begin() + std::ptrdiff_t(at + 8), current.begin() + std::ptrdiff_t(at + size));
                    found = true;
                    break;
                }
                at += size;
            }
            if (!found) return std::nullopt;
            from = 0;
            // Containers with a fixed header before their children.
            if (type == "stsd") from = 8;
            else if (type == "avc1") from = 78;
            else if (type == "mp4a") from = 28;
        }
        return current;
    }

    constexpr const char* kSsVod = R"ISM(<?xml version="1.0"?>
<SmoothStreamingMedia MajorVersion="2" MinorVersion="2" Duration="80000000">
  <StreamIndex Type="video" Url="QualityLevels({bitrate})/Fragments(video={start time})">
    <QualityLevel Index="0" Bitrate="400000" FourCC="H264" MaxWidth="640" MaxHeight="360" CodecPrivateData="00000001674D401EE8802802DD80B501010140000003004000000C83C60C4480000000000168EBEF20"/>
    <QualityLevel Index="1" Bitrate="1200000" FourCC="H264" MaxWidth="1280" MaxHeight="720" CodecPrivateData="000000016764001FACD9405005BB011000000300100000030320F1831960000000000168EBECB22C"/>
    <c t="0" d="40000000"/>
    <c d="40000000"/>
  </StreamIndex>
  <StreamIndex Type="audio" Url="QualityLevels({bitrate})/Fragments(audio={start time})" Language="eng">
    <QualityLevel Index="0" Bitrate="128000" FourCC="AACL" SamplingRate="44100" Channels="2" CodecPrivateData="1210"/>
    <c t="0" d="40000000" r="2"/>
  </StreamIndex>
  <StreamIndex Type="text" Subtype="CAPT" Url="QualityLevels({bitrate})/Fragments(text={start time})">
    <QualityLevel Index="0" Bitrate="1000" FourCC="TTML"/>
    <c t="0" d="40000000"/>
  </StreamIndex>
</SmoothStreamingMedia>)ISM";
}

// SsMediaPeriod / DefaultSsChunkSource: a group per stream element, chunks from the template, and
// a movie box written for the QualityLevel; the fragments' tfhd track ids are set to its track.
TEST(FragmentedMp4TextVttUsesTrackDefaultsAndReplacesCues) {
    const auto init = Mp4TextInit("wvtt", 500);
    const auto subtitle = Box("vttc", Box("payl", { 'F', 'i', 'r', 's', 't' }));
    const auto empty = Box("vtte", {});
    auto header = [&](std::uint32_t offset) {
        return Box("moof", Box("traf", Cat({ Box("tfhd", Words({ 0x20000, 1 })), Box("tfdt", Words({ 0x01000000, 0, 1000 })),
            Box("trun", Words({ 0x01000a01, 2, offset, std::uint32_t(subtitle.size()), std::uint32_t(-50), std::uint32_t(empty.size()), 0 })) })));
    };
    const auto data = Cat({ header(header(0).size() + 8), Box("mdat", Cat({ subtitle, empty })) });
    const auto cues = ParseMp4Text(init, data, 47'000, 3'000'000, MimeTypes::APPLICATION_MP4VTT);
    CHECK_EQ(cues.size(), 2u);
    if (cues.size() != 2) return;
    CHECK_EQ(cues[0].startTimeUs, 3'950'000);
    CHECK_EQ(cues[1].startTimeUs, 4'500'000);
    CHECK_EQ(cues[0].durationUs, kTimeUnset);
    CHECK(cues[0].cues.size() == 1 && cues[0].cues[0].text.Text() == "First");
    CHECK(cues[1].cues.empty());
    CHECK(ParseMp4Text(init, data, 47'000, 0, MimeTypes::APPLICATION_TTML).empty());
    CHECK_THROWS(ParseMp4Text(init, Cat({ header(11), Box("mdat", Cat({ subtitle, empty })) }), 0, 0, MimeTypes::APPLICATION_MP4VTT));
}

TEST(FragmentedMp4TextTtmlUsesAbsoluteDocumentTimeAndFileOffsets) {
    const std::string document = R"(<tt xmlns="http://www.w3.org/ns/ttml"><body><p begin="4s" end="5s">Four</p></body></tt>)";
    const auto init = Mp4TextInit("stpp", 1000, document.size());
    const auto fragment = [](std::uint32_t absoluteOffset) {
        return Box("moof", Box("traf", Cat({ Box("tfhd", Words({ 1, 1, 0, absoluteOffset })),
            Box("tfdt", Words({ 0, 3000 })), Box("trun", Words({ 0, 1 })) })));
    };
    const auto bytes = Cat({ fragment(500 + fragment(0).size() + 8), Box("mdat", Bytes(document.begin(), document.end())) });
    auto cues = ParseMp4Text(init, bytes, 500, -300'000, MimeTypes::APPLICATION_TTML);
    CHECK_EQ(cues.size(), 1u);
    if (cues.empty()) return;
    CHECK_EQ(cues[0].startTimeUs, 3'700'000);
    CHECK_EQ(cues[0].durationUs, 1'000'000);
    CHECK(cues[0].cues.size() == 1 && cues[0].cues[0].text.Text() == "Four");
}

TEST(AdaptiveStream_ss_vod) {
    HlsFixture f;
    f.http->Set("https://s/v.ism/Manifest", kSsVod);
    for (int i = 0; i < 2; ++i) f.http->Set("https://s/v.ism/QualityLevels(1200000)/Fragments(video=" + std::to_string(i * 40'000'000) + ")", SsFragment(7, std::uint8_t('a' + i)));
    auto source = f.Open("https://s/v.ism/Manifest");
    CHECK(source->GetProtocol() == AdaptiveSource::Protocol::SmoothStreaming);
    const auto& groups = source->Groups();
    CHECK_EQ(groups.size(), std::size_t(3));
    CHECK(groups[0].id == "0" && groups[0].type == TrackType::Video && groups[0].primary && groups[0].formats.size() == 2);
    CHECK(groups[1].type == TrackType::Audio && groups[1].formats[0].language == "eng");
    CHECK(groups[2].type == TrackType::Text && groups[2].formats[0].roleFlags == kRoleFlagCaption);
    const StreamWindow w = source->Window();
    CHECK(!w.dynamic && w.startUs == 0 && w.durationUs == 8'000'000 && !w.liveConfiguration);

    const SegmentTimeline video = source->Segments(0, 1);
    CHECK(video.ended && video.container == SegmentContainer::Mp4);
    CHECK_EQ(video.segments.size(), std::size_t(2));
    CHECK_EQ(video.segments[1].url, std::string("https://s/v.ism/QualityLevels(1200000)/Fragments(video=40000000)"));
    CHECK(video.segments[1].startUs == 4'000'000 && video.segments[1].durationUs == 4'000'000);
    CHECK(video.segments[0].init && video.segments[0].init->data && video.segments[0].fragmentTrackId == 1);
    // The movie box: avcC from the SPS (High, level 3.1) with 4-byte NAL lengths; trex for track 1.
    const Bytes& init = *video.segments[0].init->data;
    auto avcC = FindBox(init, "moov/trak/mdia/minf/stbl/stsd/avc1/avcC");
    CHECK(avcC && avcC->size() > 8 && (*avcC)[1] == 0x64 && (*avcC)[3] == 0x1f && ((*avcC)[4] & 3) == 3 && ((*avcC)[5] & 0x1f) == 1);
    auto tkhd = FindBox(init, "moov/trak/tkhd");
    CHECK(tkhd && (*tkhd)[15] == 1);   // track_ID
    auto trex = FindBox(init, "moov/mvex/trex");
    CHECK(trex && (*trex)[7] == 1);
    // Audio: esds with the AudioSpecificConfig; the text track (TTML) gets no movie box.
    const SegmentTimeline audio = source->Segments(1, 0);
    CHECK_EQ(audio.segments.size(), std::size_t(2));
    auto esds = FindBox(*audio.segments[0].init->data, "moov/trak/mdia/minf/stbl/stsd/mp4a/esds");
    CHECK(esds.has_value());
    const Bytes asc = { 0x12, 0x10 };
    CHECK(esds && std::search(esds->begin(), esds->end(), asc.begin(), asc.end()) != esds->end());
    CHECK(!source->Segments(2, 0).segments[0].init);

    // Read through a piece: the movie box, then the fragments with track id 1.
    SegmentStream::Config config;
    config.group = 0;
    config.tracks = { 1 };
    SegmentStream stream(source, config);
    stream.Start(0);
    CHECK(WaitFor([&] { return stream.IsEnded(); }));
    const Bytes bytes = ReadAll(*stream.FirstPiece());
    CHECK(std::equal(init.begin(), init.end(), bytes.begin()));
    const Bytes rest(bytes.begin() + std::ptrdiff_t(init.size()), bytes.end());
    // (the second one's header made the size the reader was told while it was on its way).
    const Bytes second = SsFragment(1, 'b');
    const std::ptrdiff_t header = std::ptrdiff_t(second.size()) - 12;
    CHECK(rest == Cat({ SsFragment(1, 'a'), *PadFragment(std::span(second).first(std::size_t(header)), 65536), Bytes(second.begin() + header, second.end()) }));
}

TEST(AdaptiveStream_ss_live_windowAndRefresh) {
    HlsFixture f;
    auto manifest = [](int first) {
        std::string chunks;
        for (int i = first; i < first + 5; ++i) chunks += "<c t=\"" + std::to_string(std::int64_t(i) * 20'000'000) + "\" d=\"20000000\"/>";
        return std::string(R"(<SmoothStreamingMedia MajorVersion="2" MinorVersion="2" Duration="0" IsLive="TRUE" DVRWindowLength="0">)") +
               R"ISM(<StreamIndex Type="audio" Url="Q({bitrate})/F(a={start time})"><QualityLevel Index="0" Bitrate="64000" FourCC="AACL" SamplingRate="48000" Channels="2"/>)ISM" + chunks +
               "</StreamIndex></SmoothStreamingMedia>";
    };
    f.http->Set("https://s/live.isml/manifest", manifest(100));
    auto source = f.Open("https://s/live.isml/manifest");
    StreamWindow w = source->Window();
    CHECK(w.dynamic && w.liveConfiguration && w.windowStartTimeMs == kTimeUnset);
    CHECK(w.startUs == 200'000'000 && w.durationUs == 10'000'000);
    CHECK_EQ(w.defaultPositionUs, std::int64_t(5'000'000));   // within 30 s of the start: the middle (min 5 s)
    SegmentTimeline t = source->Segments(0, 0);
    CHECK(!t.ended && t.segments.front().sequence == 0 && t.segments.back().sequence == 4);
    // 5 s later the manifest loads again; the chunk numbers go on across it.
    f.http->Set("https://s/live.isml/manifest", manifest(102));
    f.nowMs += 5000;
    t = source->Segments(0, 0);
    CHECK(t.segments.front().sequence == 2 && t.segments.back().sequence == 6);
    CHECK_EQ(t.segments.front().startUs, std::int64_t(204'000'000));
}

TEST(AdaptiveStream_ss_fragmentTrackIds) {
    Bytes fragments = Cat({ Box("styp", { 'i', 's', 'o', '6' }), SsFragment(9, 1), SsFragment(3, 2) });
    ss::SetFragmentTrackIds(fragments, 1);
    CHECK(fragments == Cat({ Box("styp", { 'i', 's', 'o', '6' }), SsFragment(1, 1), SsFragment(1, 2) }));
    // Formats no sample entry describes get no movie box.
    Format ttml;
    ttml.sampleMimeType = MimeTypes::APPLICATION_TTML;
    CHECK(!ss::BuildInitSegment(ttml, TrackType::Text, 10'000'000, 1));
    Format ac3;
    ac3.sampleMimeType = MimeTypes::AUDIO_AC3;
    ac3.sampleRate = 48000;
    ac3.channelCount = 6;
    ac3.bitrate = 384'000;
    auto dac3 = FindBox(*ss::BuildInitSegment(ac3, TrackType::Audio, 10'000'000, 1), "moov/trak/mdia/minf/stbl/stsd");
    CHECK(dac3.has_value());
    // dac3: fscod 0, bsid 8, bsmod 0, acmod 7 (3/2), lfeon 1, bit_rate_code 14 (384 kbps).
    const std::uint32_t v = 0u << 22 | 8u << 17 | 7u << 11 | 1u << 10 | 14u << 5;
    const Bytes dac3Body = { std::uint8_t(v >> 16), std::uint8_t(v >> 8), std::uint8_t(v) };
    CHECK(std::search(dac3->begin(), dac3->end(), dac3Body.begin(), dac3Body.end()) != dac3->end());
}

// The tests name kiln_streaming, which nothing else refers to.
TEST(StreamingIsInAnAppThatNamesIt) {
    CHECK(kiln::media::stream::Streaming() != nullptr);
}
