#include "Check.h"
#include "kiln/media/stream/HttpCachedSource.h"

using namespace kiln;
using namespace kiln::media::stream;

namespace {
    std::uint8_t ByteAt(std::uint64_t i) { return std::uint8_t(i % 251); }

    // A file behind a redirect.
    struct FileServer final : net::HttpEngine {
        std::uint64_t size = 3'000'000;
        bool ranges = true, length = true;
        std::uint64_t breakAfter = UINT64_MAX;   // bytes of one answer
        int refuse = 0;                          // the status of what comes next, once
        std::mutex mutex;
        std::vector<std::string> asked;

        net::HttpResponse Execute(const net::HttpRequest& request, net::HttpCall& call) override {
            const auto range = request.headers.Get("Range").value_or("");
            int refused = 0;
            std::uint64_t cut = 0;
            {
                std::lock_guard lock(mutex);
                asked.push_back(request.url.substr(request.url.rfind('/') + 1) + " " + range);
                if (!request.url.ends_with("/go")) refused = std::exchange(refuse, 0);
                cut = breakAfter;
            }
            if (request.url.ends_with("/go")) return { .status = 302, .headers = { { "Location", "/file" } } };
            if (refused) return { .status = refused };
            const std::uint64_t from = ranges ? std::stoull(range.substr(6)) : 0;
            if (from >= size && size) return { .status = 416 };
            const int status = ranges ? 206 : 200;
            std::array<std::uint8_t, 16384> bytes;
            for (std::uint64_t at = from; at < size;) {
                if (at - from >= cut) throw net::HttpError(net::HttpError::Kind::Io, "broke");
                const auto n = std::min<std::uint64_t>({ bytes.size(), size - at, cut - (at - from) });
                for (std::uint64_t i = 0; i < n; ++i) bytes[i] = ByteAt(at + i);
                if (!call.bodySink(status, length ? std::int64_t(size - from) : -1, std::span(bytes).first(n))) return { .status = status };
                at += n;
            }
            return { .status = status };
        }
        std::vector<std::string> Asked() {
            std::lock_guard lock(mutex);
            return asked;
        }
    };
    constexpr HttpCachedSource::Options kNoWaits{ .retryDelay = std::chrono::milliseconds(0) };

    bool Reads(HttpCachedSource& source, std::uint64_t at, std::size_t count) {
        std::vector<std::uint8_t> bytes(count);
        for (std::size_t have = 0; have < count;) {
            const auto n = source.ReadAt(at + have, std::span(bytes).subspan(have));
            if (!n) return false;
            have += n;
        }
        for (std::size_t i = 0; i < count; ++i)
            if (bytes[i] != ByteAt(at + i)) return false;
        return true;
    }
}

TEST(HttpCachedSourceJumpsWithoutTheRedirects) {
    auto server = std::make_shared<FileServer>();
    HttpCachedSource source(server, "https://ex.test/go", kNoWaits);
    CHECK(source.Open());
    CHECK_EQ(source.Length().value_or(0), 3'000'000u);
    CHECK_EQ(source.Address(), "https://ex.test/file");
    CHECK(Reads(source, 0, 100'000));
    CHECK(Reads(source, 2'500'000, 100'000));
    const std::vector<std::string> wanted{ "go bytes=0-", "file bytes=0-", "file bytes=2490368-" };
    CHECK(server->Asked() == wanted);
    // Both places are still there.
    CHECK(Reads(source, 5, 50'000));
    CHECK(Reads(source, 2'500'000, 50'000));
    CHECK_EQ(server->Asked().size(), 3u);
    std::array<std::uint8_t, 8> none{};
    CHECK_EQ(source.ReadAt(3'000'000, none), 0u);
    CHECK(source.LastError() == HttpCachedSource::Error::None);
}

TEST(HttpCachedSourceReadsAllOfAFileWithLittleKept) {
    auto server = std::make_shared<FileServer>();
    HttpCachedSource source(server, "https://ex.test/file", { .minAhead = 64 << 10, .maxAhead = 128 << 10, .keep = 128 << 10, .retryDelay = std::chrono::milliseconds(0) });
    CHECK(Reads(source, 0, 3'000'000));
    CHECK_EQ(server->Asked().size(), 1u);
    // What was let go of is asked for again.
    CHECK(Reads(source, 1'000'000, 200'000));
    CHECK_EQ(server->Asked().size(), 2u);
}

TEST(HttpCachedSourceGoesOnWhereItBrokeOff) {
    auto server = std::make_shared<FileServer>();
    server->breakAfter = 700'000;
    HttpCachedSource source(server, "https://ex.test/go", kNoWaits);
    CHECK(Reads(source, 0, 3'000'000));
    CHECK_EQ(server->Asked()[2], "file bytes=700000-");
}

TEST(HttpCachedSourceAsksAnewWhenTheFoundAddressRanOut) {
    auto server = std::make_shared<FileServer>();
    HttpCachedSource source(server, "https://ex.test/go", kNoWaits);
    CHECK(Reads(source, 0, 1000));
    {
        std::lock_guard lock(server->mutex);
        server->refuse = 403;
    }
    CHECK(Reads(source, 2'500'000, 1000));
    const auto asked = server->Asked();
    CHECK_EQ(asked[asked.size() - 2], "go bytes=2490368-");
}

TEST(HttpCachedSourceReadsPastWhatAServerWithoutRangesSends) {
    auto server = std::make_shared<FileServer>();
    server->ranges = false;
    for (const bool length : { true, false }) {
        server->length = length;
        HttpCachedSource source(server, "https://ex.test/file", kNoWaits);
        CHECK(Reads(source, 0, 1000));
        CHECK(Reads(source, 2'900'000, 100'000));
        CHECK(!source.UsesRanges());
        CHECK(Reads(source, 100, 1000));
        CHECK(Reads(source, 2'000'000, 1000));
        std::array<std::uint8_t, 8> none{};
        CHECK_EQ(source.ReadAt(3'000'000, none), 0u);
        CHECK_EQ(source.Length().value_or(0), 3'000'000u);
    }
}

TEST(HttpCachedSourceSaysWhyItCannot) {
    auto server = std::make_shared<FileServer>();
    server->refuse = 404;
    HttpCachedSource missing(server, "https://ex.test/file", kNoWaits);
    CHECK(!missing.Open());
    CHECK(missing.LastError() == HttpCachedSource::Error::Status);
    CHECK_EQ(missing.LastStatus(), 404);
    CHECK_EQ(server->Asked().size(), 1u);
    // It is there by now.
    CHECK(Reads(missing, 0, 1000));

    server->breakAfter = 0;
    HttpCachedSource gone(server, "https://ex.test/file", kNoWaits);
    CHECK(!gone.Open());
    CHECK(gone.LastError() == HttpCachedSource::Error::Network);

    auto empty = std::make_shared<FileServer>();
    empty->size = 0;
    empty->ranges = false;
    HttpCachedSource nothing(empty, "https://ex.test/file", kNoWaits);
    CHECK(nothing.Open());
    CHECK_EQ(nothing.Length().value_or(1), 0u);
}

TEST(HttpCachedSourceIsCancelledWhileItWaits) {
    struct Silent final : net::HttpEngine {
        std::mutex mutex;
        std::condition_variable changed;
        bool asked = false, stop = false;
        net::HttpResponse Execute(const net::HttpRequest&, net::HttpCall& call) override {
            call.SetAbort([this] {
                { std::lock_guard lock(mutex); stop = true; }
                changed.notify_all();
            });
            std::unique_lock lock(mutex);
            asked = true;
            changed.notify_all();
            changed.wait(lock, [&] { return stop; });
            throw net::HttpError(net::HttpError::Kind::Cancelled, "cancelled");
        }
    };
    auto server = std::make_shared<Silent>();
    HttpCachedSource source(server, "https://ex.test/file");
    bool opened = true;
    std::thread reader([&] { opened = source.Open(); });
    {
        std::unique_lock lock(server->mutex);
        server->changed.wait(lock, [&] { return server->asked; });
    }
    source.Cancel();
    reader.join();
    CHECK(!opened);
}
