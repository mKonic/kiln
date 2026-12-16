#pragma once

#include "kiln/media/OfflineDrmLicenses.h"

namespace kiln::media::detail {
    // DefaultDrmSession takes the smaller of Widevine's license and playback durations.
    // A missing property is TIME_UNSET at the pin and also takes the renewal branch.
    inline constexpr std::int64_t kOfflineRenewalThresholdSeconds = 60;
    inline bool WidevineOfflineRenewalDue(const OfflineDrmStatus& status) {
        return !status.licenseSeconds || !status.playbackSeconds ||
            *status.licenseSeconds <= kOfflineRenewalThresholdSeconds ||
            *status.playbackSeconds <= kOfflineRenewalThresholdSeconds;
    }
}
