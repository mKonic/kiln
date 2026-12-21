#include "OfflineDrmLicenses.h"
#include "kiln/PlatformPart.h"

#include <algorithm>

namespace kiln::media {
    namespace {
        detail::OfflineDrmFactory& Factory() {
            KILN_PLATFORM_PART(offline_drm);
            static detail::OfflineDrmFactory factory;
            return factory;
        }
    }

    OfflineDrmLicenses::Result<std::unique_ptr<OfflineDrmLicenses>> OfflineDrmLicenses::Create(MediaItem::DrmConfiguration config) {
        if (config.offlineLicenseKeySetId || std::ranges::all_of(config.scheme, [](auto byte) { return byte == 0; }))
            return std::unexpected(PlaybackException{ PlaybackException::DrmContentError, "Expected a DRM scheme and no playback key-set ID." });
        if (!Factory()) return std::unexpected(PlaybackException{ PlaybackException::DrmSchemeUnsupported, "Offline DRM is unavailable on this platform." });
        return Factory()(std::move(config));
    }

    void detail::SetOfflineDrmFactory(OfflineDrmFactory factory) { Factory() = std::move(factory); }
}
