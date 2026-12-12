#include "Check.h"
#include "kiln/media/stream/HttpRangeSource.h"

#include <condition_variable>
#include <thread>
#include <tuple>

using namespace kiln;
using namespace kiln::media::stream;

namespace {
    class HttpFixture final : public net::HttpEngine {
    public:
        Function<net::HttpResponse(const net::HttpRequest&, net::HttpCall&)> handle;
        net::HttpResponse Execute(const net::HttpRequest& request, net::HttpCall& call) override { return handle(request, call); }
    };
}

TEST(HttpRangeSourceCachesPagesAndKeepsResourceIdentity) {
    auto engine = std::make_shared<HttpFixture>();
    int requests = 0;
    engine->handle = [&](const auto& request, net::HttpCall&) -> net::HttpResponse {
        ++requests;
        CHECK_EQ(request.headers.Get("Accept-Encoding").value_or(""), "identity");
        if (requests == 1) {
            CHECK_EQ(request.headers.Get("Range").value_or(""), "bytes=0-65535");
            return { .status = 302, .headers = { { "Location", "/media.mkv" } } };
        }
        CHECK_EQ(request.url, "https://ex.test/media.mkv");
        if (requests == 2) {
            CHECK_EQ(request.headers.Get("Range").value_or(""), "bytes=0-65535");
            CHECK(!request.headers.Contains("If-Range"));
            return { .status = 206, .headers = { { "Content-Range", "bytes 0-65535/65540" }, { "ETag", "\"first\"" } }, .body = std::string(65536, 'a') };
        }
        CHECK_EQ(request.headers.Get("If-Range").value_or(""), "\"first\"");
        CHECK_EQ(request.headers.Get("Range").value_or(""), "bytes=65536-65539");
        return { .status = 206, .headers = { { "Content-Range", "bytes 65536-65539/65540" } }, .body = "last" };
    };
    HttpRangeSource src(engine, "https://ex.test/go");
    CHECK_EQ(src.Open(), 65540u);
    std::uint8_t data[4]{};
    CHECK_EQ(src.ReadAt(65534, data), 2u);
    CHECK_EQ(std::string_view(reinterpret_cast<char*>(data), 2), "aa");
    CHECK_EQ(src.ReadAt(0, data), 4u);
    CHECK_EQ(requests, 2);
    CHECK_EQ(src.ReadAt(65536, data), 4u);
    CHECK_EQ(std::string_view(reinterpret_cast<char*>(data), 4), "last");
    CHECK_EQ(src.ReadAt(65540, data), 0u);
    CHECK_EQ(requests, 3);
}

TEST(HttpRangeSourceRejectsInconsistentAndNonSeekableResponses) {
    auto engine = std::make_shared<HttpFixture>();
    for (auto [status, range, size] : { std::tuple{ 200, "bytes 0-3/4", 4 }, { 206, "bytes 1-3/4", 3 },
                                       { 206, "bytes 0-3/3", 4 }, { 206, "bytes 0-3/4", 3 }, { 206, "bytes 0-3/*", 4 } }) {
        engine->handle = [=](const auto&, auto&) -> net::HttpResponse {
            return { .status = status, .headers = { { "Content-Range", range } }, .body = std::string(size, 'a') };
        };
        HttpRangeSource src(engine, "https://ex.test/a");
        CHECK_EQ(src.Open(), 0u);
    }
    engine->handle = [](const auto&, net::HttpCall& call) -> net::HttpResponse {
        call.Progress(16'384, 1'000'000);
        CHECK(call.Cancelled());
        return { .status = 200 };
    };
    HttpRangeSource tooLarge(engine, "https://ex.test/no-ranges");
    CHECK_EQ(tooLarge.Open(), 0u);
}

TEST(HttpRangeSourceDoesNotMixDifferentRepresentations) {
    auto engine = std::make_shared<HttpFixture>();
    int requests = 0;
    engine->handle = [&](const auto&, auto&) -> net::HttpResponse {
        if (++requests == 1)
            return { .status = 206, .headers = { { "Content-Range", "bytes 0-65535/65537" }, { "ETag", "\"first\"" } }, .body = std::string(65536, 'a') };
        return { .status = 206, .headers = { { "Content-Range", "bytes 65536-65536/65537" }, { "ETag", "\"second\"" } }, .body = "x" };
    };
    HttpRangeSource src(engine, "https://ex.test/a");
    CHECK_EQ(src.Open(), 65537u);
    std::uint8_t byte[1]{};
    CHECK_EQ(src.ReadAt(65536, byte), 0u);
    CHECK_EQ(src.ReadAt(0, byte), 0u);
    CHECK_EQ(requests, 2);
}

TEST(HttpRangeSourceCancelsAnOutstandingRead) {
    auto engine = std::make_shared<HttpFixture>();
    std::mutex lock;
    std::condition_variable cv;
    bool started = false, aborted = false;
    engine->handle = [&](const auto&, net::HttpCall& call) -> net::HttpResponse {
        call.SetAbort([&] {
            std::lock_guard guard(lock);
            aborted = true;
            cv.notify_all();
        });
        std::unique_lock guard(lock);
        started = true;
        cv.notify_all();
        cv.wait(guard, [&] { return aborted; });
        return {};
    };
    HttpRangeSource src(engine, "https://ex.test/a");
    std::uint64_t length = 0;
    std::thread worker([&] { length = src.Open(); });
    {
        std::unique_lock guard(lock);
        cv.wait(guard, [&] { return started; });
    }
    src.Cancel();
    worker.join();
    CHECK(aborted);
    CHECK_EQ(length, 0u);
}
