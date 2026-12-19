#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <optional>

namespace kiln::media::detail {
    // VideoTimebaseConverter: a recording's frame times on the uptime clock, which the sound uses.
    // Frames the camera sends straight to an encoder are already on it. Frames drawn by OpenGL keep
    // the sensor's clock, which counts time asleep when the camera says REALTIME, and some cameras
    // use another than they say: once the clocks differ, the first frame tells which.
    class RecordingTimebase {
    public:
        struct Clock {
            std::int64_t uptimeUs = 0, realtimeUs = 0;
        };

        explicit RecordingTimebase(bool realtime, bool inconsistent = false) : m_Realtime(realtime), m_Inconsistent(inconsistent) {}

        std::int64_t ToUptime(std::int64_t frameUs, Clock now) {
            if (!m_FrameRealtime) {
                // UPTIME_REALTIME_DIFF_THRESHOLD_US.
                const bool detect = m_Inconsistent || now.realtimeUs - now.uptimeUs > 3'000'000;
                m_FrameRealtime = detect ? std::abs(frameUs - now.realtimeUs) < std::abs(frameUs - now.uptimeUs) : m_Realtime;
                m_OffsetUs = std::max<std::int64_t>(0, now.realtimeUs - now.uptimeUs);
            }
            return *m_FrameRealtime ? frameUs - m_OffsetUs : frameUs;
        }
        // A capture's sensor time, in the domain ToUptime returns. Call it after ToUptime.
        std::int64_t SensorToUptime(std::int64_t sensorUs, bool sensorRealtime) const {
            return sensorRealtime || m_FrameRealtime.value_or(false) ? sensorUs - m_OffsetUs : sensorUs;
        }

    private:
        bool m_Realtime, m_Inconsistent;
        std::optional<bool> m_FrameRealtime;
        std::int64_t m_OffsetUs = 0;
    };
}
