#pragma once

#include "kiln/media/stream/CeaTransport.h"
#include "kiln/media/stream/HttpForwardSource.h"
#include "kiln/media/stream/HttpRangeSource.h"
#include "kiln/media/stream/TsCaptionServices.h"

#include <condition_variable>
#include <mutex>
#include <string_view>
#include <thread>

namespace kiln::android {

    std::optional<media::stream::CeaVideoCodec> CaptionVideoCodec(std::string_view mime);

    // The caption cursor uses an independent, cancellable HTTP reader. A late
    // PMT or a long CEA preroll after a seek does not block the A/V engine.
    class AndroidTsCaptions {
    public:
        struct Packet { std::int64_t timeUs; std::vector<std::uint8_t> data; };
        struct Update {
            std::optional<std::vector<media::Format>> formats;
            std::vector<Packet> packets;
            std::int64_t nextUs = media::kTimeUnset;
            bool ended = false;
        };

        AndroidTsCaptions(std::shared_ptr<net::HttpEngine> http, std::string uri, int videoTrack);
        ~AndroidTsCaptions();
        Update Poll(std::int64_t throughUs);
        void Restart(bool selected);
        bool Busy() const;

    private:
        bool WantsRead() const;
        void Run();

        media::stream::HttpRangeSource m_Source;
        media::stream::HttpForwardSource m_Forward;
        int m_VideoTrack;
        mutable std::mutex m_Mutex;
        std::condition_variable m_Ready;
        bool m_Closed = false, m_Preparing = true, m_Selected = false, m_Updated = false;
        std::uint64_t m_Selection = 0;
        std::int64_t m_ThroughUs = media::kTimeUnset;
        Update m_Update;
        std::thread m_Worker; // All state is initialized before the worker starts.
    };

}
