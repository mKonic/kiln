#pragma once

#include "kiln/jvm/Jvm.h"
#include "kiln/media/MediaItem.h"
#include "kiln/net/Http.h"
#include <media/NdkMediaCrypto.h>

namespace kiln::media { struct OfflineDrmStatus; }

namespace kiln::android {
    struct DrmPlaybackError : std::runtime_error {
        DrmPlaybackError(media::PlaybackException::Code code, const std::string& message) : std::runtime_error(message), code(code) {}
        const media::PlaybackException::Code code;
    };

    struct DrmNotProvisioned : DrmPlaybackError {
        DrmNotProvisioned() : DrmPlaybackError(media::PlaybackException::DrmProvisioningFailed, "Android DRM requires provisioning.") {}
    };

    struct DrmResourceBusy : DrmPlaybackError {
        DrmResourceBusy() : DrmPlaybackError(media::PlaybackException::DrmSystemError, "Android has no free DRM sessions.") {}
    };

    class AndroidDrmSession {
    public:
        static std::unique_ptr<AndroidDrmSession> Open(const media::MediaItem::DrmConfiguration&,
            std::span<const std::uint8_t> initData, const char* containerMime, net::HttpCall& call,
            std::string_view manifestLicense = {});
        ~AndroidDrmSession();
        AndroidDrmSession(const AndroidDrmSession&) = delete;
        AndroidDrmSession& operator=(const AndroidDrmSession&) = delete;
        // A successful offline response can replace the opaque ID for this load.
        std::vector<std::uint8_t> TakeRenewedOfflineKeySetId() { return std::exchange(m_RenewedOfflineKeySetId, {}); }
        AMediaCrypto* Crypto() const { return m_Crypto; }
        bool RequiresSecureDecoder(std::string_view mime) const;
        // A new protection record can require new keys without rebinding the codec.
        void LoadKeys(const media::MediaItem::DrmConfiguration&, std::span<const std::uint8_t> initData,
                      const char* containerMime, net::HttpCall& call, std::string_view manifestLicense);

        // The player thread talks to MediaDrm; the IO dispatcher can post the resulting HTTP
        // request without retaining or accessing this session.
        net::HttpRequest MakeKeyRequest(const media::MediaItem::DrmConfiguration&, std::span<const std::uint8_t> initData,
                                        const char* containerMime, std::string_view manifestLicense);
        bool OfflineRenewalDue(const media::MediaItem::DrmConfiguration&);
        // With no initialization data or release scope this renews the restored offline license.
        net::HttpRequest MakeOfflineKeyRequest(const media::MediaItem::DrmConfiguration&,
            std::span<const std::uint8_t> initData = {}, std::string_view mime = {},
            std::span<const std::uint8_t> releaseId = {}, std::string_view manifestLicense = {});
        std::vector<std::uint8_t> AcceptOfflineKeyResponse(std::string_view, std::span<const std::uint8_t> releaseId = {});
        net::HttpRequest MakeProvisionRequest();
        void AcceptKeyResponse(std::string_view);
        void AcceptProvisionResponse(std::string_view);
        static std::string FetchResponse(net::HttpRequest, net::HttpCall&, bool provisioning);
        // The error for a sample that the codec could not decrypt.
        media::PlaybackException::Code DecryptionError() noexcept;
        void ListenForKeys(kiln::Function<void()> callback);

    private:
        friend class AndroidOfflineDrmLicenses;
        AndroidDrmSession() = default;
        static std::unique_ptr<AndroidDrmSession> CreatePeer(std::span<const std::uint8_t> scheme);
        std::vector<std::uint8_t> OpenSession(net::HttpCall&);
        void CloseOpenSession() noexcept;
        void RestoreOfflineKeys(std::span<const std::uint8_t>);
        media::OfflineDrmStatus ReadOfflineStatus();
        std::vector<std::uint8_t> ExchangeOffline(const media::MediaItem::DrmConfiguration&,
            std::span<const std::uint8_t> initData, std::string_view mime, std::span<const std::uint8_t> releaseId,
            net::HttpCall&, std::string_view manifestLicense);
        void Provision(net::HttpCall&);
        jvm::Global<jobject> m_Peer;
        std::vector<std::uint8_t> m_RenewedOfflineKeySetId;
        AMediaCrypto* m_Crypto = nullptr;
        std::uint64_t m_Listener = 0;
    };
}
