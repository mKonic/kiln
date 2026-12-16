#pragma once

#include "kiln/media/MediaItem.h"
#include "kiln/net/Http.h"

#include <expected>
#include <memory>
#include <span>

namespace kiln::media {
    struct OfflineDrmStatus {
        bool expired = false;
        // Populated only when the Widevine plugin reports these durations.
        std::optional<std::int64_t> licenseSeconds, playbackSeconds;
    };

    // An app-owned platform DRM plugin. Each operation opens and closes its own session;
    // key-set IDs are opaque and the app is responsible for storing or replacing them.
    // Call on a worker and serialize operations/destruction for each instance. A separate
    // thread may cancel the operation's HttpCall. No operation substitutes streaming keys.
    class OfflineDrmLicenses {
    public:
        using KeySetId = std::vector<std::uint8_t>;
        template<class T> using Result = std::expected<T, PlaybackException>;
        // The configuration supplies scheme, URL and headers. Pass prior key-set IDs to
        // Renew, Release and Query rather than setting offlineLicenseKeySetId here.
        static Result<std::unique_ptr<OfflineDrmLicenses>> Create(MediaItem::DrmConfiguration configuration);
        virtual ~OfflineDrmLicenses() = default;
        virtual Result<KeySetId> Acquire(std::span<const std::uint8_t> initData, std::string_view mimeType,
                                         net::HttpCall& call, std::string_view manifestLicense = {}) = 0;
        virtual Result<KeySetId> Renew(std::span<const std::uint8_t> keySetId, net::HttpCall& call) = 0;
        virtual Result<void> Release(std::span<const std::uint8_t> keySetId, net::HttpCall& call) = 0;
        virtual Result<OfflineDrmStatus> Query(std::span<const std::uint8_t> keySetId, net::HttpCall& call) = 0;
    };

    namespace detail {
        using OfflineDrmFactory = kiln::Function<OfflineDrmLicenses::Result<std::unique_ptr<OfflineDrmLicenses>>(MediaItem::DrmConfiguration)>;
        void SetOfflineDrmFactory(OfflineDrmFactory factory);
    }
}
