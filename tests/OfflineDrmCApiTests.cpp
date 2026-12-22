#include "Check.h"
#include <kiln/kiln_player.h>
#include "kiln/media/OfflineDrmLicenses.h"
#include "kiln/media/stream/DrmInitData.h"

using namespace kiln;
using namespace kiln::media;

TEST(CApiOfflineLicensesAnswerAndCanBeUsedAfterACancelledCall) {
    struct Reset { ~Reset() { media::detail::SetOfflineDrmFactory({}); } } reset;
    static kiln_offline_licenses* licenses;
    static bool cancelNow;
    struct Backend final : OfflineDrmLicenses {
        Result<KeySetId> Acquire(std::span<const std::uint8_t>, std::string_view, net::HttpCall&, std::string_view) override { return KeySetId{9, 8, 7}; }
        Result<KeySetId> Renew(std::span<const std::uint8_t>, net::HttpCall&) override { return KeySetId{}; }
        Result<void> Release(std::span<const std::uint8_t>, net::HttpCall&) override { return {}; }
        Result<OfflineDrmStatus> Query(std::span<const std::uint8_t>, net::HttpCall& call) override {
            if (cancelNow) kiln_offline_licenses_cancel(licenses);
            if (call.Cancelled()) return std::unexpected(PlaybackException{ PlaybackException::DrmLicenseAcquisitionFailed, "Cancelled" });
            return OfflineDrmStatus{ .licenseSeconds = 23 };
        }
    };
    media::detail::SetOfflineDrmFactory([](auto config) -> OfflineDrmLicenses::Result<std::unique_ptr<OfflineDrmLicenses>> {
        CHECK(config.scheme == stream::kClearkeyUuid && config.forceDefaultLicenseUri);
        return std::make_unique<Backend>();
    });
    kiln_license license;
    kiln_license_init(&license);
    license.scheme = "clearkey";
    license.force_url = true;
    licenses = kiln_offline_licenses_open(&license);
    CHECK(licenses && kiln_offline_licenses_is_ok(licenses));
    if (!licenses) return;
    const std::uint8_t byte = 1;
    std::uint8_t keys[4] = {};
    auto* acquired = kiln_offline_licenses_acquire(licenses, &byte, 1, nullptr, nullptr);
    CHECK(kiln_offline_license_answer_is_ok(acquired) && kiln_offline_license_answer_key_set_id(acquired, keys, 4) == 3 && keys[0] == 9);
    cancelNow = true;
    auto* cancelled = kiln_offline_licenses_query(licenses, &byte, 1);
    CHECK(!kiln_offline_license_answer_is_ok(cancelled) && kiln_offline_license_answer_error_code(cancelled) == PlaybackException::DrmLicenseAcquisitionFailed);
    cancelNow = false;
    auto* left = kiln_offline_licenses_query(licenses, &byte, 1);
    const kiln_opt_i64 valid = kiln_offline_license_answer_valid_seconds(left);
    CHECK(kiln_offline_license_answer_is_ok(left) && valid.set && valid.value == 23 && !kiln_offline_license_answer_playback_seconds(left).set);
    kiln_offline_licenses_close(licenses);
}
