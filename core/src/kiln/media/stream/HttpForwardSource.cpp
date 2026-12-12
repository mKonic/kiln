#include "kiln/media/stream/HttpForwardSource.h"

#include <algorithm>
#include <cstring>

namespace kiln::media::stream {

    HttpForwardSource::HttpForwardSource(std::shared_ptr<net::HttpEngine> engine, std::string uri)
        : m_Engine(std::move(engine)), m_Uri(std::move(uri)) {}

    HttpForwardSource::~HttpForwardSource() {
        Cancel();
        if (m_Worker.joinable()) m_Worker.join();
    }

    void HttpForwardSource::Cancel() {
        std::shared_ptr<net::HttpCall> call;
        {
            std::lock_guard lock(m_Mutex);
            m_Closed = true;
            call = m_Call;
        }
        m_Ready.notify_all();
        if (call) call->Cancel();
    }

    bool HttpForwardSource::Open() {
        std::unique_lock lock(m_Mutex);
        if (!m_Engine || m_Closed) return false;
        if (!m_Generation) {
            m_Window = std::make_unique_for_overwrite<std::uint8_t[]>(kCapacity);
            m_Worker = std::thread([this] { Run(); });
            ++m_Generation;
            m_Ready.notify_all();
        }
        m_Ready.wait(lock, [&] { return m_Closed || m_Begun || m_Done; });
        return m_Begun && !m_Closed;
    }

    std::optional<std::uint64_t> HttpForwardSource::Length() const {
        std::lock_guard lock(m_Mutex);
        return m_Length;
    }

    std::size_t HttpForwardSource::ReadAt(std::uint64_t position, std::span<std::uint8_t> bytes) {
        if (bytes.empty() || !Open()) return 0;
        std::unique_lock lock(m_Mutex);
        if (m_Closed || (m_Length && position >= *m_Length)) return 0;
        m_Wanted = position;
        if (position < m_Base) {
            const auto call = m_Call;
            ++m_Generation;
            m_Base = m_End = 0;
            m_Begun = m_Done = false;
            lock.unlock();
            m_Ready.notify_all();
            if (call) call->Cancel();
            lock.lock();
        }
        const auto keep = position > kReadBehind ? position - kReadBehind : 0;
        m_Base = std::max(m_Base, std::min(keep, m_End));
        m_Ready.notify_all();
        m_Ready.wait(lock, [&] { return m_Closed || m_Done || position < m_End; });
        if (m_Closed || position >= m_End || position < m_Base) return 0;
        const auto index = std::size_t(position % kCapacity);
        const auto n = std::size_t(std::min<std::uint64_t>({ bytes.size(), m_End - position, kCapacity - index }));
        std::memcpy(bytes.data(), m_Window.get() + index, n);
        return n;
    }

    bool HttpForwardSource::Receive(std::uint64_t generation, int status, std::int64_t length,
                                    std::span<const std::uint8_t> bytes) {
        std::unique_lock lock(m_Mutex);
        const auto stopped = [&] { return m_Closed || generation != m_Generation; };
        if (stopped() || status != 200) return false;
        if (!m_Begun && length >= 0) {
            if (m_Length && *m_Length != std::uint64_t(length)) return false;
            m_Length = std::uint64_t(length);
        }
        if (bytes.size() > UINT64_MAX - m_End || (m_Length && bytes.size() > *m_Length - m_End)) return false;
        m_Begun = true;
        m_Ready.notify_all();
        while (!bytes.empty()) {
            if (stopped()) return false;
            const auto keep = m_Wanted > kReadBehind ? m_Wanted - kReadBehind : 0;
            if (m_End < keep) {
                // A forward seek reads and discards the prefix on servers that
                // don't honor byte ranges, as DefaultHttpDataSource does.
                const auto skip = std::size_t(std::min<std::uint64_t>(bytes.size(), keep - m_End));
                m_End += skip;
                m_Base = m_End;
                bytes = bytes.subspan(skip);
                continue;
            }
            const auto index = std::size_t(m_End % kCapacity);
            const auto room = kCapacity - std::size_t(m_End - m_Base);
            if (!room) {
                m_Ready.wait(lock, [&] { return stopped() || m_End - m_Base < kCapacity; });
                continue;
            }
            const auto n = std::min({ bytes.size(), room, kCapacity - index });
            std::memcpy(m_Window.get() + index, bytes.data(), n);
            m_End += n;
            bytes = bytes.subspan(n);
            m_Ready.notify_all();
        }
        return true;
    }

    void HttpForwardSource::Run() {
        std::uint64_t generation = 0;
        std::unique_lock lock(m_Mutex);
        for (;;) {
            m_Ready.wait(lock, [&] { return m_Closed || generation != m_Generation; });
            if (m_Closed) return;
            generation = m_Generation;
            auto call = std::make_shared<net::HttpCall>();
            m_Call = call;
            lock.unlock();
            call->bodySink = [&](int status, std::int64_t length, std::span<const std::uint8_t> bytes) {
                return Receive(generation, status, length, bytes);
            };
            try {
                net::HttpRequest request{ .url = m_Uri };
                request.headers.Set("Accept-Encoding", "identity");
                int prior = 0;
                for (int redirects = 0; !call->Cancelled(); ++redirects) {
                    const auto response = m_Engine->Execute(request, *call);
                    auto next = net::detail::FollowUp(request, response, prior);
                    if (!next || redirects == 20) break;
                    prior = response.status;
                    request = std::move(*next);
                }
            } catch (const std::exception&) {}
            call->SetAbort(nullptr);
            lock.lock();
            m_Call.reset();
            if (generation == m_Generation) m_Done = true;
            m_Ready.notify_all();
        }
    }

}
