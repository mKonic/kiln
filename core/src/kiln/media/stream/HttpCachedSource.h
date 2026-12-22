#pragma once

#include "kiln/net/Http.h"

#include <array>
#include <chrono>
#include <condition_variable>
#include <map>
#include <span>
#include <thread>
#include <vector>

namespace kiln::media::stream {

    // A media file on the web for all who read it at once: what looks into the container, and the
    // reader of each track. They share what was received, and the address that the first request
    // was redirected to, so a jump is one request to the server that has the file.
    //
    // Each connection reads ahead of what is asked for, the further the more was read from it, and
    // goes on where it broke off. A server without ranges is read in order, from the start again
    // for what is behind. Every function is for any thread.
    class HttpCachedSource {
    public:
        struct Options {
            std::uint64_t minAhead = 1 << 20, maxAhead = 16 << 20;
            // Kept of what no connection is about to need.
            std::uint64_t keep = 8 << 20;
            // Between attempts to go on: once this, twice this...
            std::chrono::milliseconds retryDelay{ 1000 };
            int retries = 3;
            // A full connection that nothing is read from for this long is closed.
            std::chrono::milliseconds idle{ 10'000 };
        };
        enum class Error { None, Network, Status, Cleartext, Permission, Changed };

        HttpCachedSource(std::shared_ptr<net::HttpEngine> engine, std::string uri, Options options);
        HttpCachedSource(std::shared_ptr<net::HttpEngine> engine, std::string uri) : HttpCachedSource(std::move(engine), std::move(uri), Options()) {}
        ~HttpCachedSource();
        HttpCachedSource(const HttpCachedSource&) = delete;
        HttpCachedSource& operator=(const HttpCachedSource&) = delete;

        // Waits for the first answer.
        bool Open();
        // Unknown for a stream without an end, and until a response without a length ended.
        std::optional<std::uint64_t> Length() const;
        // False once the server sent the whole file for a part of it.
        bool UsesRanges() const;
        // Where the file was found.
        std::string Address() const;
        // Waits for what is at `position`; as much of `bytes` as is there. 0 at the end and when it
        // cannot be had (LastError).
        std::size_t ReadAt(std::uint64_t position, std::span<std::uint8_t> bytes);
        // What can be read from `position` without waiting.
        std::uint64_t AvailableFrom(std::uint64_t position) const;
        // Whether `count` bytes from `position`, or all up to the end, are there. If not, they are on
        // their way. True as well when they cannot be had: reading says so without a wait.
        bool Ready(std::uint64_t position, std::uint64_t count);
        Error LastError() const;
        int LastStatus() const;
        // Ends all reads, now and later.
        void Cancel();

    private:
        static constexpr std::uint64_t kPage = 16 * 1024;
        // What is this close ahead comes sooner from the connection than from a new one.
        static constexpr std::uint64_t kReach = 256 * 1024;
        static constexpr std::uint64_t kBehind = 256 * 1024;
        struct Page {
            std::unique_ptr<std::uint8_t[]> bytes;
            std::uint32_t filled = 0;
            std::uint64_t used = 0;
        };
        struct Connection {
            std::thread worker;
            std::shared_ptr<net::HttpCall> call;
            std::uint64_t generation = 0;   // of where it was last sent
            std::uint64_t begin = 0, end = 0, wanted = 0;
            std::uint64_t used = 0;
            bool running = false, done = false, failed = false;
        };

        void Run(Connection& c);
        bool Receive(Connection& c, std::uint64_t generation, std::uint64_t asked, std::uint64_t& at, int status, std::int64_t length,
                     const std::string& address, std::span<const std::uint8_t> bytes);
        std::uint64_t Available(std::uint64_t position) const;
        // The one that comes to what is missing at `position`, sent there if there is none.
        Connection& Towards(std::uint64_t position);
        void Send(Connection& c, std::uint64_t position);
        void Store(std::uint64_t at, std::span<const std::uint8_t> bytes);
        void Trim();
        std::uint64_t Ahead(const Connection& c) const;
        bool Stopped(const Connection& c, std::uint64_t generation) const { return m_Cancelled || generation != c.generation; }

        const std::shared_ptr<net::HttpEngine> m_Engine;
        const std::string m_Uri;
        const Options m_Options;
        mutable std::mutex m_Mutex;
        std::condition_variable m_Changed;
        std::string m_Address;
        std::optional<std::uint64_t> m_Length;
        std::map<std::uint64_t, Page> m_Pages;
        std::array<Connection, 3> m_Connections;
        std::uint64_t m_Clock = 0;
        bool m_Opened = false, m_Ranges = true, m_Cancelled = false;
        Error m_Error = Error::None;
        int m_Status = 0;
    };

}
