#include "Check.h"
#include "kiln/media/OfflineDrmLicenses.h"
#include "kiln/media/stream/DrmInitData.h"

using namespace kiln::media;

TEST(OfflineDrmRequiresExplicitSchemeAndSeparateKeySet) {
    auto missing = OfflineDrmLicenses::Create({});
    CHECK(!missing && missing.error().errorCode == PlaybackException::DrmContentError);
    MediaItem::DrmConfiguration config{ .scheme = stream::kClearkeyUuid, .offlineLicenseKeySetId = std::vector<std::uint8_t>{ 1 } };
    auto ambiguous = OfflineDrmLicenses::Create(config);
    CHECK(!ambiguous && ambiguous.error().errorCode == PlaybackException::DrmContentError);
#ifndef __ANDROID__
    config.offlineLicenseKeySetId.reset();
    auto unsupported = OfflineDrmLicenses::Create(config);
    CHECK(!unsupported && unsupported.error().errorCode == PlaybackException::DrmSchemeUnsupported);
#endif
}
