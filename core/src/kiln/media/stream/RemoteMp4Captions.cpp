#include "kiln/media/stream/RemoteMp4Captions.h"

namespace kiln::media::stream {

    RemoteMp4Captions::RemoteMp4Captions(std::shared_ptr<net::HttpEngine> engine, std::string uri)
        : m_Source(std::move(engine), std::move(uri)), m_Worker([this] { Run(); }) {}

    RemoteMp4Captions::~RemoteMp4Captions() {
        {
            std::lock_guard lock(m_Mutex);
            m_Closed = true;
        }
        m_Source.Cancel();
        m_Ready.notify_one();
        m_Worker.join();
    }

    void RemoteMp4Captions::Select(std::optional<std::size_t> track) {
        std::lock_guard lock(m_Mutex);
        ++m_Selection;
        m_Track = track;
        m_PositionUs = m_ScannedUs = media::kTimeUnset;
        m_Update.cue.reset();
        m_Update.failed = false;
        m_Ready.notify_one();
    }

    RemoteMp4Captions::Update RemoteMp4Captions::Poll(std::int64_t positionUs) {
        std::lock_guard lock(m_Mutex);
        m_PositionUs = positionUs;
        auto result = std::exchange(m_Update, {});
        m_Ready.notify_one();
        return result;
    }

    bool RemoteMp4Captions::WantsRead() const {
        return m_Track && m_PositionUs != m_ScannedUs && !m_Update.cue;
    }

    bool RemoteMp4Captions::Busy() const {
        std::lock_guard lock(m_Mutex);
        return m_Preparing || m_Update.formats.has_value() || m_Update.cue.has_value() || m_Update.failed || WantsRead();
    }

    void RemoteMp4Captions::Run() {
        const auto read = [&](std::uint64_t at, void* bytes, std::size_t size) {
            return m_Source.ReadAt(at, std::span(static_cast<std::uint8_t*>(bytes), size));
        };
        std::vector<Mp4CaptionTrack> tracks;
        try {
            if (m_Source.Open()) tracks = ReadMp4CaptionTracks(m_Source.Length().value_or(UINT64_MAX), read);
        } catch (const std::exception&) {}
        if (tracks.empty()) m_Source.Cancel();
        std::optional<Mp4CaptionPlayback> player;
        std::unique_lock lock(m_Mutex);
        m_Preparing = false;
        if (m_Closed || tracks.empty()) return;
        m_Update.formats.emplace();
        for (const auto& track : tracks) m_Update.formats->push_back(track.format);
        std::uint64_t serial = 0;
        for (;;) {
            m_Ready.wait(lock, [&] { return m_Closed || serial != m_Selection || WantsRead(); });
            if (m_Closed) return;
            if (serial != m_Selection) {
                serial = m_Selection;
                player.reset();
                if (m_Track && *m_Track < tracks.size()) player.emplace(tracks[*m_Track]);
                else m_Track.reset();
            }
            if (!player || !WantsRead()) continue;
            const auto now = m_PositionUs;
            lock.unlock();
            std::optional<CuesWithTiming> cue;
            bool advanced = false, failed = false;
            try {
                cue = player->Advance(now, read);
                advanced = !player->Due(now);
            } catch (const std::exception&) { failed = true; }
            lock.lock();
            if (serial != m_Selection) continue;
            if (advanced) m_ScannedUs = now;
            if (failed) m_Track.reset();
            m_Update.failed = failed;
            m_Update.cue = std::move(cue);
        }
    }

}
