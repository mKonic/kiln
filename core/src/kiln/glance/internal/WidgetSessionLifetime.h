#pragma once

#include <algorithm>
#include <chrono>
#include <optional>

namespace kiln::glance::detail {
    // SessionWorker.TimeoutOptions; time begins when RemoteViews are successfully published,
    // or earlier if Android enters idle while the initial content is still preparing.
    class WidgetSessionLifetime {
    public:
        using Clock = std::chrono::steady_clock;
        using Time = Clock::time_point;
        void Published(Time now) {
            if (m_Published) return;
            m_Published = true;
            Shorten(now + std::chrono::seconds(45));
        }
        void Idle(Time now) { Shorten(now + std::chrono::seconds(5)); }
        void Event(Time now) {
            constexpr auto grace = std::chrono::seconds(5);
            if (m_Published && m_End && now < *m_End && *m_End - now < grace) *m_End += grace;
        }
        bool Expired(Time now) const { return m_End && now >= *m_End; }
        std::optional<Time> Deadline() const { return m_End; }

    private:
        void Shorten(Time end) { m_End = m_End ? std::min(*m_End, end) : end; }
        bool m_Published = false;
        std::optional<Time> m_End;
    };
}
