#pragma once

#include "kiln/media/Cue.h"
#include "kiln/media/TrackSelection.h"

#include <memory>

namespace kiln::media::stream {

    // Caption data arrives in video decode order. Apply it in presentation order,
    // keeping the latest display state of each manifest service even while unselected.
    class CeaTrackBuffer {
    public:
        explicit CeaTrackBuffer(const std::vector<Format>& formats);
        ~CeaTrackBuffer();
        void Queue(std::int64_t timeUs, std::span<const std::uint8_t> ccData);
        void QueueMp4(std::size_t track, std::int64_t timeUs, std::span<const std::uint8_t> pairs);
        void Discontinuity(std::int64_t timeUs);
        void Reset();
        std::optional<CuesWithTiming> Advance(std::int64_t positionUs, int selectedTrack);
        std::optional<CuesWithTiming> Current(int track) const;

    private:
        struct Impl;
        std::unique_ptr<Impl> m_Impl;
    };

}
