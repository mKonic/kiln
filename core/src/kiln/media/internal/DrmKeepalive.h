#pragma once

#include "kiln/media/stream/DrmInitData.h"
#include <algorithm>
#include <chrono>
#include <memory>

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
}
