#include "kiln/media/stream/RemoteMatroskaText.h"

#include "kiln/media/stream/HttpForwardSource.h"

#include <condition_variable>
#include <thread>

namespace kiln::media::stream {

    struct RemoteMatroskaText::Impl {
        explicit Impl(std::shared_ptr<net::HttpEngine> http, std::string uri)
            : source(http, uri), forward(std::move(http), std::move(uri)), worker([this] { Run(); }) {}
        ~Impl() {
            {
                std::lock_guard lock(mutex);
                closed = true;
            }
            source.Cancel();
            forward.Cancel();
            cv.notify_one();
            worker.join();
        }
        bool WantsScan() const { return scanning && positionUs != kTimeUnset && throughUs <= positionUs && update.cues.empty(); }
        void Run() {
            std::unique_ptr<MatroskaTextExtractor> reader;
            try {
                const auto size = source.Open();
                if (size) reader = MatroskaTextExtractor::Open(size, [&](auto at, auto data) { return source.ReadAt(at, data); });
                else if (forward.Open()) reader = MatroskaTextExtractor::Open(forward.Length().value_or(UINT64_MAX),
                    [&](auto at, auto data) { return forward.ReadAt(at, data); }, false);
            } catch (const std::exception&) {
                // An unreadable subtitle source leaves A/V playback alone.
            }
            if (!reader || reader->Tracks().empty()) {
                forward.Cancel();
                reader.reset();
            }
            std::unique_lock lock(mutex);
            preparing = false;
            if (!reader || closed) return;
            update.tracks = reader->Tracks();
            std::uint64_t serial = 0;
            for (;;) {
                cv.wait(lock, [&] { return closed || serial != selection || WantsScan(); });
                if (closed) return;
                if (serial != selection) {
                    serial = selection;
                    try {
                        scanning = reader->Select(track);
                    } catch (const std::exception&) { scanning = false; }
                }
                if (!WantsScan()) continue;
                auto through = throughUs;
                const auto now = positionUs;
                lock.unlock();
                bool more = false;
                std::vector<CuesWithTiming> cues;
                try {
                    more = reader->ScanThrough(256, now, through, cues);
                } catch (const std::exception&) {}
                lock.lock();
                if (serial != selection) continue;
                throughUs = through;
                scanning = more;
                update.cues = std::move(cues);
            }
        }

        HttpRangeSource source;
        HttpForwardSource forward;
        mutable std::mutex mutex;
        std::condition_variable cv;
        bool closed = false, preparing = true, scanning = false;
        std::uint64_t track = 0, selection = 0;
        std::int64_t positionUs = 0, throughUs = kTimeUnset;
        Update update;
        std::thread worker; // last: reads the other members
    };

    RemoteMatroskaText::RemoteMatroskaText(std::shared_ptr<net::HttpEngine> http, std::string uri)
        : m_Impl(std::make_unique<Impl>(std::move(http), std::move(uri))) {}
    RemoteMatroskaText::~RemoteMatroskaText() = default;

    RemoteMatroskaText::Update RemoteMatroskaText::Poll(std::int64_t positionUs) {
        auto& state = *m_Impl;
        Update result;
        {
            std::lock_guard lock(state.mutex);
            state.positionUs = positionUs;
            result = std::exchange(state.update, {});
        }
        state.cv.notify_one();
        return result;
    }
    void RemoteMatroskaText::Select(std::uint64_t track) {
        auto& state = *m_Impl;
        {
            std::lock_guard lock(state.mutex);
            state.track = track;
            ++state.selection;
            // The next poll supplies the new clock, after the A/V seek. Scanning
            // at the previous playback position could discard still-active cues.
            state.positionUs = kTimeUnset;
            state.throughUs = kTimeUnset;
            state.update.cues.clear();
            state.scanning = track != 0;
        }
        state.cv.notify_one();
    }
    bool RemoteMatroskaText::Busy() const {
        std::lock_guard lock(m_Impl->mutex);
        return m_Impl->preparing || m_Impl->update.tracks.has_value() || !m_Impl->update.cues.empty() || m_Impl->WantsScan();
    }

}
