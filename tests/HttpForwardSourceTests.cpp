#include "Check.h"
#include "kiln/media/stream/HttpForwardSource.h"

#include <array>
#include <chrono>

using namespace kiln;
using namespace kiln::media::stream;

TEST(HttpForwardSourceReadsBeforeEofAndReopensOutsideItsWindow) {
    struct Server final : net::HttpEngine {
        std::mutex mutex;
        std::condition_variable ready;
        std::atomic<int> requests{0};
        std::atomic<bool> sentRest{false};
        bool allowRest = false;
        net::HttpResponse Execute(const net::HttpRequest&, net::HttpCall& call) override {
            const auto first = ++requests == 1;
            std::vector<std::uint8_t> body(270'000);
            for (std::size_t i = 0; i < body.size(); ++i) body[i] = i % 251;
            auto bytes = std::span(body);
            if (!call.bodySink || !call.bodySink(200, -1, bytes.first(32))) return {};
            if (first) {
                std::unique_lock lock(mutex);
                ready.wait_for(lock, std::chrono::seconds(2), [&] { return allowRest; });
                sentRest.store(true);
            }
            if (!call.bodySink(200, -1, bytes.subspan(32))) return {};
            return { .status = 200 };
        }
    };
    auto server = std::make_shared<Server>();
    HttpForwardSource source(server, "https://fixture.test/sequential");
    CHECK(source.Open());
    CHECK(!source.Length());
    std::array<std::uint8_t, 16> first{};
    CHECK_EQ(source.ReadAt(0, first), first.size());
    CHECK_EQ(first.back(), 15);
    CHECK(!server->sentRest.load());
    {
        std::lock_guard lock(server->mutex);
        server->allowRest = true;
    }
    server->ready.notify_all();
    std::array<std::uint8_t, 1> sample{};
    CHECK_EQ(source.ReadAt(220'000, sample), 1u);
    CHECK_EQ(sample.front(), 220'000 % 251);
    CHECK_EQ(source.ReadAt(0, first), first.size());
    CHECK_EQ(first.back(), 15);
    CHECK_EQ(server->requests.load(), 2);
    // The writer may be blocked at the end of the window, not in network I/O.
    source.Cancel();
    CHECK_EQ(source.ReadAt(0, sample), 0u);
}
