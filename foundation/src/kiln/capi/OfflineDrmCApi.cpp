#include "kiln/capi/CApiSupport.h"
#include "kiln/media/OfflineDrmLicenses.h"

#include <algorithm>
#include <atomic>

using namespace kiln;
using namespace kiln::capi;
using Error = media::PlaybackException;
using Licenses = media::OfflineDrmLicenses;

struct kiln_offline_drm { std::unique_ptr<Licenses> owner; };
struct kiln_offline_drm_call { net::HttpCall call; std::atomic_bool used = false; };

KILN_API kiln_offline_drm* kiln_offline_drm_create(const kiln_media_drm_configuration* in, int32_t* error) {
    try {
        if (error) *error = Error::DrmContentError;
        if (!in || in->size != sizeof(*in)) return nullptr;
        media::MediaItem::DrmConfiguration config;
        std::ranges::copy(in->scheme_uuid, config.scheme.begin());
        config.licenseUri = ToString(in->license_uri);
        config.forceDefaultLicenseUri = in->force_default_license_uri;
        for (std::size_t i = 0; in->headers && i < in->header_count; ++i) {
            const auto& field = in->headers[i];
            if (field.name && field.name[0] && field.value) config.licenseRequestHeaders.emplace_back(field.name, field.value);
        }
        auto manager = Licenses::Create(std::move(config));
        if (!manager) { if (error) *error = manager.error().errorCode; return nullptr; }
        auto* handle = new kiln_offline_drm{ std::move(*manager) };
        if (error) *error = 0;
        return handle;
    } catch (...) { if (error) *error = Error::DrmSystemError; return nullptr; }
}
KILN_API void kiln_offline_drm_free(kiln_offline_drm* licenses) { delete licenses; }
KILN_API kiln_offline_drm_call* kiln_offline_drm_call_new() {
    try { return new kiln_offline_drm_call; } catch (...) { return nullptr; }
}
KILN_API void kiln_offline_drm_call_cancel(kiln_offline_drm_call* call) {
    try { if (call) call->call.Cancel(); } catch (...) {}
}
KILN_API void kiln_offline_drm_call_free(kiln_offline_drm_call* call) { delete call; }
KILN_API void kiln_offline_drm_request_init(kiln_offline_drm_request* request) {
    if (request) *request = { .size = sizeof(*request) };
}
KILN_API void kiln_offline_drm_execute(kiln_offline_drm* licenses, const kiln_offline_drm_request* req,
                                     kiln_offline_drm_call* call, kiln_fn_offline_drm_result callback) {
    // Own the callback through return without allocating, including all invalid-input paths.
    const Owned<kiln_fn_offline_drm_result> owned(callback);
    if (!owned.f.call) return;
    kiln_offline_drm_result result{ .error_message = "", .license_seconds = -1, .playback_seconds = -1 };
    Licenses::KeySetId id;
    std::string message;
    const auto error = [&](const Error& e) {
        message = e.message;
        result.error = e.errorCode;
        result.error_message = message.c_str();
    };
    try {
        const auto request = ReadOptions(req, kiln_offline_drm_request_init);
        if (!licenses || !request.data || request.data_size == 0 || request.data_size > std::size_t(INT32_MAX)) {
            error({ Error::DrmContentError, "Invalid offline DRM request." });
        } else if (call && call->used.exchange(true)) {
            error({ Error::DrmDisallowedOperation, "Offline DRM call was already used." });
        } else {
            const std::span bytes(request.data, request.data_size);
            net::HttpCall uncancellable;
            auto& transfer = call ? call->call : uncancellable;
            switch (request.operation) {
                case KILN_OFFLINE_DRM_ACQUIRE:
                case KILN_OFFLINE_DRM_RENEW: {
                    auto key = request.operation == KILN_OFFLINE_DRM_ACQUIRE ?
                        licenses->owner->Acquire(bytes, ToString(request.mime_type), transfer, ToString(request.manifest_license_uri)) :
                        licenses->owner->Renew(bytes, transfer);
                    if (!key) error(key.error());
                    else {
                        id = std::move(*key);
                        result.key_set_id = id.data();
                        result.key_set_id_size = id.size();
                    }
                    break;
                }
                case KILN_OFFLINE_DRM_RELEASE: {
                    auto released = licenses->owner->Release(bytes, transfer);
                    if (!released) error(released.error());
                    break;
                }
                case KILN_OFFLINE_DRM_QUERY: {
                    auto status = licenses->owner->Query(bytes, transfer);
                    if (!status) error(status.error());
                    else {
                        result.expired = status->expired;
                        result.license_seconds = status->licenseSeconds.value_or(-1);
                        result.playback_seconds = status->playbackSeconds.value_or(-1);
                    }
                    break;
                }
                default: error({ Error::DrmContentError, "Unknown offline DRM operation." });
            }
        }
    } catch (...) {
        result = { .error = Error::DrmSystemError, .error_message = "Offline DRM operation failed.",
                   .license_seconds = -1, .playback_seconds = -1 };
    }
    CallbackScope scope;
    owned.f.call(owned.f.user, &result);
}
