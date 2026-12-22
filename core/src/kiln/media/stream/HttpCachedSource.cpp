#include "kiln/media/stream/HttpCachedSource.h"

#include <algorithm>
#include <cstring>

namespace kiln::media::stream {

    HttpCachedSource::HttpCachedSource(std::shared_ptr<net::HttpEngine> engine, std::string uri, Options options)
        : m_Engine(std::move(engine)), m_Uri(std::move(uri)), m_Options(options), m_Address(m_Uri) {}

    HttpCachedSource::~HttpCachedSource() {
        Cancel();
        for (auto& c : m_Connections)
            if (c.worker.joinable()) c.worker.join();
    }

    void HttpCachedSource::Cancel() {
        std::array<std::shared_ptr<net::HttpCall>, 3> calls;
        {
            std::lock_guard lock(m_Mutex);
            m_Cancelled = true;
            for (std::size_t i = 0; i < calls.size(); ++i) calls[i] = m_Connections[i].call;
        }
        m_Changed.notify_all();
        for (auto& call : calls)
            if (call) call->Cancel();
    }

    bool HttpCachedSource::Open() {
        std::unique_lock lock(m_Mutex);
        if (!m_Engine || m_Cancelled) return false;
        if (m_Opened) return true;
        Connection& c = m_Connections[0];
        if (!c.generation || c.failed) Send(c, 0);
        m_Changed.wait(lock, [&] { return m_Cancelled || m_Opened || c.failed; });
        return m_Opened && !m_Cancelled;
    }

    std::optional<std::uint64_t> HttpCachedSource::Length() const {
        std::lock_guard lock(m_Mutex);
        return m_Length;
    }
    bool HttpCachedSource::UsesRanges() const {
        std::lock_guard lock(m_Mutex);
        return m_Ranges;
    }
    std::string HttpCachedSource::Address() const {
        std::lock_guard lock(m_Mutex);
        return m_Address;
    }
    HttpCachedSource::Error HttpCachedSource::LastError() const {
        std::lock_guard lock(m_Mutex);
        return m_Error;
    }
    int HttpCachedSource::LastStatus() const {
        std::lock_guard lock(m_Mutex);
        return m_Status;
    }

    std::uint64_t HttpCachedSource::AvailableFrom(std::uint64_t position) const {
        std::lock_guard lock(m_Mutex);
        return Available(position);
    }
    std::uint64_t HttpCachedSource::Available(std::uint64_t position) const {
        std::uint64_t at = position;
        for (auto page = m_Pages.find(at / kPage); page != m_Pages.end() && page->first == at / kPage; ++page) {
            const auto end = page->first * kPage + page->second.filled;
            if (end <= at) break;
            at = end;
            if (page->second.filled < kPage) break;
        }
        return at - position;
    }

    bool HttpCachedSource::Ready(std::uint64_t position, std::uint64_t count) {
        std::lock_guard lock(m_Mutex);
        const auto have = Available(position);
        if (m_Cancelled || !m_Opened || have >= count || (m_Length && position + have >= *m_Length)) return true;
        Connection& c = Towards(position + have);
        c.wanted = position;
        c.used = ++m_Clock;
        m_Changed.notify_all();
        return c.failed;
    }

    HttpCachedSource::Connection& HttpCachedSource::Towards(std::uint64_t position) {
        for (auto& c : m_Connections)
            if (c.generation && c.begin <= position && c.end <= position && (!m_Ranges || position - c.end <= kReach)) return c;
        // Without ranges there is one, which begins anew.
        Connection& c = m_Ranges ? *std::ranges::min_element(m_Connections, {}, &Connection::used) : m_Connections[0];
        Send(c, position);
        return c;
    }

    std::size_t HttpCachedSource::ReadAt(std::uint64_t position, std::span<std::uint8_t> bytes) {
        if (bytes.empty() || !Open()) return 0;
        std::unique_lock lock(m_Mutex);
        const auto stored = [&] {
            const auto page = m_Pages.find(position / kPage);
            return page != m_Pages.end() && page->second.filled > position % kPage ? &page->second : nullptr;
        };
        Connection* mine = nullptr;
        std::uint64_t generation = 0;
        for (;;) {
            if (m_Cancelled || (m_Length && position >= *m_Length)) return 0;
            if (Page* page = stored()) {
                // Reading on moves the connection on.
                for (auto& c : m_Connections)
                    if (c.generation && c.begin <= position && position < c.end) {
                        c.wanted = position;
                        c.used = ++m_Clock;
                        m_Changed.notify_all();
                    }
                const auto from = std::size_t(position % kPage), n = std::min(bytes.size(), std::size_t(page->filled) - from);
                std::memcpy(bytes.data(), page->bytes.get() + from, n);
                page->used = ++m_Clock;
                return n;
            }
            if (mine && mine->generation == generation) {
                if (mine->failed) return 0;
                if (mine->done && position >= mine->end) return 0;
                if (position < mine->end) mine = nullptr;   // it was here, and is not kept any more
            } else mine = nullptr;
            if (!mine) {
                mine = &Towards(position);
                // It gave up for an earlier read: this one has it try again.
                if (mine->failed) Send(*mine, position);
                generation = mine->generation;
            }
            mine->wanted = position;
            mine->used = ++m_Clock;
            m_Changed.notify_all();
            m_Changed.wait(lock, [&] {
                return m_Cancelled || stored() || mine->generation != generation || mine->failed || mine->done || position < mine->end;
            });
        }
    }

    // Has a connection read from there. With the lock.
    void HttpCachedSource::Send(Connection& c, std::uint64_t position) {
        ++c.generation;
        c.begin = c.end = m_Ranges ? position / kPage * kPage : 0;
        c.wanted = position;
        c.used = ++m_Clock;
        c.done = c.failed = false;
        // The one it is on ends by itself: its bytes are refused. One that waits for the server does not.
        if (c.call)
            if (auto call = c.call) {
                m_Mutex.unlock();
                call->Cancel();
                m_Mutex.lock();
            }
        if (!c.running) {
            if (c.worker.joinable()) c.worker.join();
            c.running = true;
            c.worker = std::thread([this, &c] { Run(c); });
        }
        m_Changed.notify_all();
    }

    std::uint64_t HttpCachedSource::Ahead(const Connection& c) const {
        const auto read = c.wanted > c.begin ? c.wanted - c.begin : 0;
        return std::clamp(read * 2, m_Options.minAhead, m_Options.maxAhead);
    }

    void HttpCachedSource::Store(std::uint64_t at, std::span<const std::uint8_t> bytes) {
        while (!bytes.empty()) {
            Page& page = m_Pages[at / kPage];
            const auto from = std::size_t(at % kPage), n = std::min(bytes.size(), std::size_t(kPage) - from);
            if (from <= page.filled) {
                if (!page.bytes) page.bytes = std::make_unique_for_overwrite<std::uint8_t[]>(kPage);
                if (from + n > page.filled) {
                    std::memcpy(page.bytes.get() + from, bytes.data(), n);
                    page.filled = std::uint32_t(from + n);
                }
            }
            page.used = ++m_Clock;
            at += n;
            bytes = bytes.subspan(n);
        }
        Trim();
    }

    // Lets go of what was used the longest ago, but for what a connection has ready.
    void HttpCachedSource::Trim() {
        const auto needed = [&](std::uint64_t page) {
            const auto at = page * kPage;
            return std::ranges::any_of(m_Connections, [&](const Connection& c) {
                return c.generation && at + kPage + kBehind > c.wanted && at < c.end;
            });
        };
        const auto keep = m_Options.keep / kPage;
        if (m_Pages.size() <= keep) return;
        std::vector<std::pair<std::uint64_t, std::uint64_t>> spare;   // when used, page
        for (const auto& [index, page] : m_Pages)
            if (!needed(index)) spare.emplace_back(page.used, index);
        if (spare.size() <= keep) return;
        // An eighth at a time: looking at all of them for every page adds up.
        const auto drop = spare.size() - keep + keep / 8;
        std::ranges::nth_element(spare, spare.begin() + std::ptrdiff_t(std::min(drop, spare.size() - 1)));
        for (std::size_t i = 0; i < std::min(drop, spare.size()); ++i) m_Pages.erase(spare[i].second);
    }

    bool HttpCachedSource::Receive(Connection& c, std::uint64_t generation, std::uint64_t asked, std::uint64_t& at, int status, std::int64_t length,
                                   const std::string& address, std::span<const std::uint8_t> bytes) {
        std::unique_lock lock(m_Mutex);
        if (Stopped(c, generation)) return false;
        if (at == UINT64_MAX) {
            if (status != 200 && status != 206) return false;
            if (status == 200 && asked) {
                // The whole file for a part of it: this is read past what comes before.
                m_Ranges = false;
                c.begin = c.end = 0;
            }
            at = status == 206 ? asked : 0;
            if (length >= 0) {
                const auto total = at + std::uint64_t(length);
                if (m_Length && *m_Length != total) {
                    m_Error = Error::Changed;
                    return false;
                }
                m_Length = total;
            }
            m_Address = address;
            m_Status = status;
            m_Error = Error::None;
            m_Opened = true;
        }
        if (m_Length && bytes.size() > *m_Length - std::min(at, *m_Length)) return false;
        Store(at, bytes);
        at += bytes.size();
        c.end = std::max(c.end, at);
        m_Changed.notify_all();
        const auto full = [&] { return c.end > c.wanted && c.end - c.wanted >= Ahead(c); };
        // Closed when it stays full: a server ends it anyhow, and it goes on when there is room.
        if (full() && !m_Changed.wait_for(lock, m_Options.idle, [&] { return Stopped(c, generation) || !full(); })) return false;
        return !Stopped(c, generation);
    }

    void HttpCachedSource::Run(Connection& c) {
        std::unique_lock lock(m_Mutex);
        std::uint64_t generation = 0;
        int failures = 0;
        // An address that was found can run out: then the first one tells the new one.
        bool anew = false;
        const auto room = [&] { return c.end <= c.wanted || c.end - c.wanted < Ahead(c) / 2; };
        while (!m_Cancelled) {
            if (generation != c.generation) {
                generation = c.generation;
                failures = 0;
                anew = false;
            }
            if (c.done || c.failed || !room()) {
                m_Changed.wait(lock, [&] { return Stopped(c, generation) || (!c.done && !c.failed && room()); });
                continue;
            }
            const auto asked = m_Ranges ? c.end : 0, before = c.end;
            auto call = std::make_shared<net::HttpCall>();
            c.call = call;
            net::HttpRequest request{ .url = anew ? m_Uri : m_Address };
            lock.unlock();

            request.headers.Set("Accept-Encoding", "identity");
            request.headers.Set("Range", "bytes=" + std::to_string(asked) + "-");
            std::uint64_t at = UINT64_MAX;
            call->bodySink = [&](int status, std::int64_t length, std::span<const std::uint8_t> bytes) {
                return Receive(c, generation, asked, at, status, length, request.url, bytes);
            };
            net::HttpResponse response;
            Error error = Error::Network;
            bool whole = false;
            try {
                int prior = 0;
                for (int redirects = 0;; ++redirects) {
                    response = m_Engine->Execute(request, *call);
                    if (call->Cancelled()) break;
                    auto next = net::detail::FollowUp(request, response, prior);
                    if (!next || redirects == 20) break;
                    prior = response.status;
                    request = std::move(*next);
                }
                whole = response.Ok() && !call->Cancelled();
                if (response.status && !response.Ok()) error = Error::Status;
            } catch (const net::HttpError& e) {
                if (e.kind == net::HttpError::Kind::Cleartext) error = Error::Cleartext;
                if (e.kind == net::HttpError::Kind::Permission) error = Error::Permission;
            } catch (const std::exception&) {}
            call->SetAbort(nullptr);
            // An empty file sends nothing.
            if (whole && at == UINT64_MAX) Receive(c, generation, asked, at, response.status, 0, request.url, {});

            lock.lock();
            c.call.reset();
            if (Stopped(c, generation)) continue;
            if (c.end > before) {
                failures = 0;
                anew = false;
            }
            if (response.status == 416 || (whole && at != UINT64_MAX && (!m_Length || c.end >= *m_Length))) {
                if (!m_Length) m_Length = c.end;
                c.done = true;
            } else if (m_Length && c.end >= *m_Length) {
                c.done = true;
            } else if (!room()) {
                // Closed for being full.
            } else {
                if (response.status) m_Status = response.status;
                const bool changed = m_Error == Error::Changed;
                if (!changed) m_Error = error;
                // Without a length there is no telling where a stream without ranges would go on, and
                // what the server or the system refuses it refuses again; but the address may have run out.
                const bool final = changed || error == Error::Cleartext || error == Error::Permission || (!m_Length && m_Opened && !m_Ranges) ||
                                   (error == Error::Status && response.status < 500 && (anew || request.url == m_Uri));
                if (final || failures >= m_Options.retries) {
                    c.failed = true;
                } else {
                    anew = error == Error::Status || failures;
                    if (failures++) m_Changed.wait_for(lock, m_Options.retryDelay * (failures - 1), [&] { return Stopped(c, generation); });
                }
            }
            m_Changed.notify_all();
        }
        c.running = false;
    }

}
