#include "Check.h"
#include <kiln/kiln.h>
#include "kiln/media/OfflineDrmLicenses.h"
#include "kiln/media/stream/DrmInitData.h"

#include <algorithm>

using namespace kiln;
using namespace kiln::media;

TEST(CApiOfflineLicenseCallsOwnResultsAndDoNotReuseCancelledTransfer) {
    struct Reset { ~Reset() { media::detail::SetOfflineDrmFactory({}); } } reset;
    struct Backend final : OfflineDrmLicenses {
        Result<KeySetId> Acquire(std::span<const std::uint8_t>, std::string_view, net::HttpCall&, std::string_view) override { return KeySetId{9, 8, 7}; }
        Result<KeySetId> Renew(std::span<const std::uint8_t>, net::HttpCall&) override { return KeySetId{}; }
        Result<void> Release(std::span<const std::uint8_t>, net::HttpCall&) override { return {}; }
        Result<OfflineDrmStatus> Query(std::span<const std::uint8_t>, net::HttpCall& call) override {
            if (call.Cancelled()) return std::unexpected(PlaybackException{ PlaybackException::DrmLicenseAcquisitionFailed, "Cancelled" });
            return OfflineDrmStatus{ .licenseSeconds = 23 };
        }
    };
    media::detail::SetOfflineDrmFactory([](auto config) -> OfflineDrmLicenses::Result<std::unique_ptr<OfflineDrmLicenses>> {
        CHECK(config.scheme == stream::kClearkeyUuid && config.forceDefaultLicenseUri);
        return std::make_unique<Backend>();
    });
    kiln_media_drm_configuration config;
    kiln_media_drm_configuration_init(&config);
    std::ranges::copy(stream::kClearkeyUuid, config.scheme_uuid);
    config.force_default_license_uri = true;
    int32_t error = -1;
    std::unique_ptr<kiln_offline_drm, decltype(&kiln_offline_drm_free)> manager(kiln_offline_drm_create(&config, &error), &kiln_offline_drm_free);
    CHECK(manager && error == 0);
    if (!manager) return;
    int callbacks = 0, drops = 0;
    struct Counts { int& callbacks; int& drops; int expectedError; } counts{ callbacks, drops, 0 };
    kiln_fn_offline_drm_result cb{ [](void* user, const kiln_offline_drm_result* result) {
        auto& c = *static_cast<Counts*>(user);
        ++c.callbacks;
        CHECK(result->error == c.expectedError);
        if (c.callbacks == 1) CHECK(result->key_set_id_size == 3 && result->key_set_id && result->key_set_id[0] == 9);
        if (c.callbacks == 4) CHECK(result->license_seconds == 23 && result->playback_seconds == -1);
    }, &counts, [](void* user) { ++static_cast<Counts*>(user)->drops; } };
    kiln_offline_drm_request request;
    kiln_offline_drm_request_init(&request);
    const std::uint8_t byte = 1;
    request.data = &byte;
    request.data_size = 1;
    kiln_offline_drm_execute(manager.get(), &request, nullptr, cb);
    std::unique_ptr<kiln_offline_drm_call, decltype(&kiln_offline_drm_call_free)> transfer(kiln_offline_drm_call_new(), &kiln_offline_drm_call_free);
    CHECK(transfer);
    if (!transfer) return;
    request.operation = KILN_OFFLINE_DRM_QUERY;
    kiln_offline_drm_call_cancel(transfer.get());
    counts.expectedError = PlaybackException::DrmLicenseAcquisitionFailed;
    kiln_offline_drm_execute(manager.get(), &request, transfer.get(), cb);
    counts.expectedError = PlaybackException::DrmDisallowedOperation;
    kiln_offline_drm_execute(manager.get(), &request, transfer.get(), cb);
    counts.expectedError = 0;
    kiln_offline_drm_execute(manager.get(), &request, nullptr, cb);
    CHECK(callbacks == 4 && drops == 4);
}
