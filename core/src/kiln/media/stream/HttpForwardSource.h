#pragma once

#include "kiln/net/Http.h"

#include <condition_variable>
#include <span>
#include <thread>

namespace kiln::media::stream {

    // Offset reads from a sequential HTTP response. Forward skips consume the
    // current connection; backward seeks outside the retained window reopen it.
    // The consumer is single-threaded, except Cancel may interrupt any read.
    class HttpForwardSource {
    public:
        HttpForwardSource(std::shared_ptr<net::HttpEngine> engine, std::string uri);
        ~HttpForwardSource();
        bool Open();
        std::optional<std::uint64_t> Length() const;
        std::size_t ReadAt(std::uint64_t position, std::span<std::uint8_t> bytes);
        void Cancel();

    private:
        bool Receive(std::uint64_t generation, int status, std::int64_t length, std::span<const std::uint8_t> bytes);
        void Run();

        static constexpr std::size_t kCapacity = 64 * 1024, kReadBehind = 4096;
        std::shared_ptr<net::HttpEngine> m_Engine;
        std::string m_Uri;
        mutable std::mutex m_Mutex;
        std::condition_variable m_Ready;
        std::shared_ptr<net::HttpCall> m_Call;
        std::optional<std::uint64_t> m_Length;
        std::unique_ptr<std::uint8_t[]> m_Window;
        std::uint64_t m_Generation = 0, m_Base = 0, m_End = 0, m_Wanted = 0;
        bool m_Begun = false, m_Done = false, m_Closed = false;
        std::thread m_Worker;
    };

}
