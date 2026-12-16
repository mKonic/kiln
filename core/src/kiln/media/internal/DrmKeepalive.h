#pragma once

#include "kiln/media/stream/DrmInitData.h"
#include <algorithm>
#include <chrono>
#include <memory>
#include <utility>
#include <vector>

namespace kiln::media::detail {
    // DefaultDrmSessionManager.DEFAULT_SESSION_KEEPALIVE_MS. The worker handles this
    // deadline even while paused, without holding a decoder or polling for expiry.
    using DrmKeepaliveClock = std::chrono::steady_clock;
    inline constexpr auto kDrmKeepalive = std::chrono::minutes(5);

    struct DrmKeepaliveIdentity {
        std::string mime;
        std::shared_ptr<const stream::DrmInitData> protection;
        std::optional<stream::Uuid> key;
    };

    inline bool CanReuseDrmSession(const DrmKeepaliveIdentity& prior, const DrmKeepaliveIdentity& next,
                                   const stream::Uuid& scheme, bool offline) {
        if (prior.mime != next.mime || prior.key != next.key) return false;
        if (prior.protection != next.protection && (!prior.protection || !next.protection || *prior.protection != *next.protection))
            return false;
        if (offline || next.key) return true;
        return next.protection && std::ranges::any_of(next.protection->schemeDatas, [&](const auto& item) {
            return item.Matches(scheme) && item.data && !item.data->empty();
        });
    }

    // Only the playback worker owns this pool. An entry owns a session, never a decoder.
    // The monotonic deadlines are in insertion order; reactivation removes the old deadline.
    template<class Session> class IdleDrmSessions {
    public:
        using TimePoint = DrmKeepaliveClock::time_point;

        void Retain(std::shared_ptr<Session> session, TimePoint now) {
            m_Entries.push_back({ std::move(session), now + kDrmKeepalive });
        }
        void Expire(TimePoint now) {
            const auto live = std::ranges::find_if(m_Entries, [now](const Entry& entry) { return entry.until > now; });
            m_Entries.erase(m_Entries.begin(), live);
        }
        std::optional<TimePoint> NextExpiry() const {
            if (m_Entries.empty()) return std::nullopt;
            return m_Entries.front().until;
        }
        Session* Find(auto matches) const {
            const auto it = std::ranges::find_if(m_Entries, [&](const Entry& entry) { return matches(*entry.session); });
            return it == m_Entries.end() ? nullptr : it->session.get();
        }
        std::shared_ptr<Session> Take(auto matches) {
            const auto it = std::ranges::find_if(m_Entries, [&](const Entry& entry) { return matches(*entry.session); });
            if (it == m_Entries.end()) return {};
            auto session = std::move(it->session);
            m_Entries.erase(it);
            return session;
        }
        bool Clear() {
            if (m_Entries.empty()) return false;
            m_Entries.clear();
            return true;
        }

    private:
        struct Entry { std::shared_ptr<Session> session; TimePoint until; };
        std::vector<Entry> m_Entries;
    };
}
