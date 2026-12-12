#pragma once

#include "kiln/media/stream/HttpRangeSource.h"
#include "kiln/media/stream/Mp4CaptionPlayback.h"

#include <condition_variable>
#include <thread>

namespace kiln::media::stream {

    class RemoteMp4Captions {
    public:
        struct Update {
            std::optional<std::vector<Format>> formats;
            std::optional<CuesWithTiming> cue;
            bool failed = false;
        };

        RemoteMp4Captions(std::shared_ptr<net::HttpEngine> engine, std::string uri);
        ~RemoteMp4Captions();
        void Select(std::optional<std::size_t> track);
        Update Poll(std::int64_t positionUs);
        bool Busy() const;

    private:
        bool WantsRead() const;
        void Run();

        HttpRangeSource m_Source;
        mutable std::mutex m_Mutex;
        std::condition_variable m_Ready;
        std::optional<std::size_t> m_Track;
        std::uint64_t m_Selection = 0;
        std::int64_t m_PositionUs = media::kTimeUnset, m_ScannedUs = media::kTimeUnset;
        Update m_Update;
        bool m_Closed = false, m_Preparing = true;
        std::thread m_Worker;
    };

}
