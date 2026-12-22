#pragma once
// Sound and video for tests: players play silence of a given length, by the test's clock. Any test
// of an app that plays something makes one before the app makes its player:
//
//     kiln::test::SilentPlayers sounds;
//     sounds.Add("https://example.com/*", 60'000);
//     ...
//     t.MainClock().AdvanceTimeBy(30'000);     // half of it
#include "kiln/media/Player.h"

#include <cstdint>
#include <memory>
#include <string>

namespace kiln::test {

    class SilentPlayers {
    public:
        SilentPlayers();
        ~SilentPlayers();
        SilentPlayers(const SilentPlayers&) = delete;
        SilentPlayers& operator=(const SilentPlayers&) = delete;

        // How long this address plays; one that ends in * is for all that start so. The last added
        // counts. What is not here fails as without a connection.
        void Add(std::string address, std::int64_t durationMs);

        struct Known;
    private:
        std::shared_ptr<Known> m_Known;
        kiln::Function<std::unique_ptr<media::PlayerEngine>()> m_Real;
    };

}
