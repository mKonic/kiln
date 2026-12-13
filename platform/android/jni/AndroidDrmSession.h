#pragma once

#include "kiln/jvm/Jvm.h"
#include "kiln/media/MediaItem.h"
#include "kiln/net/Http.h"
#include <media/NdkMediaCrypto.h>

namespace kiln::android {
    struct DrmPlaybackError : std::runtime_error {
        DrmPlaybackError(media::PlaybackException::Code code, const char* message) : std::runtime_error(message), code(code) {}
        const media::PlaybackException::Code code;
    };

    class AndroidDrmSession {
    public:
        static std::unique_ptr<AndroidDrmSession> Open(const media::MediaItem::DrmConfiguration&,
            std::span<const std::uint8_t> initData, const char* containerMime, net::HttpCall& call,
            std::string_view manifestLicense = {});
        ~AndroidDrmSession();
        AndroidDrmSession(const AndroidDrmSession&) = delete;
        AndroidDrmSession& operator=(const AndroidDrmSession&) = delete;
        AMediaCrypto* Crypto() const { return m_Crypto; }
        bool RequiresSecureDecoder(std::string_view mime) const;
        // A new protection record can require new keys without rebinding the codec.
        void LoadKeys(const media::MediaItem::DrmConfiguration&, std::span<const std::uint8_t> initData,
                      const char* containerMime, net::HttpCall& call, std::string_view manifestLicense);

    private:
        AndroidDrmSession() = default;
        jvm::Global<jobject> m_Peer;
        AMediaCrypto* m_Crypto = nullptr;
    };
}
