#pragma once

#include "kiln/media/stream/HttpRangeSource.h"
#include "kiln/media/stream/MatroskaText.h"

#include <memory>

namespace kiln::media::stream {

    // Optional Matroska text extractor on a separate worker. HTTP seeks must not
    // delay the A/V extractor, including while opening metadata or selecting text.
    class RemoteMatroskaText {
    public:
        RemoteMatroskaText(std::shared_ptr<net::HttpEngine> http, std::string uri);
        ~RemoteMatroskaText();

        struct Update {
            std::optional<std::vector<MatroskaTextTrack>> tracks;
            std::vector<CuesWithTiming> cues;
        };
        Update Poll(std::int64_t positionUs);
        // Select also resets the parser and discards queued cues on seek.
        void Select(std::uint64_t track);
        bool Busy() const;

    private:
        struct Impl;
        std::unique_ptr<Impl> m_Impl;
    };

}
