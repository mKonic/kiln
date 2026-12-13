#include "AndroidDrmSession.h"
#include "kiln/media/stream/DrmInitData.h"

#include <limits>

namespace kiln::android {
    namespace {
        using Error = media::PlaybackException;

        jclass Bridge() {
            static const auto bridge = jvm::FindClass("dev/kiln/KilnMediaDrmSession");
            return bridge.get();
        }

        bool IsException(JNIEnv* env, const jvm::JavaException& error, const char* type) {
            return env->IsInstanceOf(error.throwable.get(), jvm::FindClass(type).get());
        }

        struct Request {
            std::string url;
            std::vector<std::uint8_t> data;
        };

        Request ReadRequest(JNIEnv* env, jobject value) {
            jvm::Local<jobjectArray> array(static_cast<jobjectArray>(value), env);
            if (!array || env->GetArrayLength(array.get()) != 2) return {};
            jvm::Local<jstring> uri(static_cast<jstring>(env->GetObjectArrayElement(array.get(), 0)), env);
            jvm::Local<jbyteArray> bytes(static_cast<jbyteArray>(env->GetObjectArrayElement(array.get(), 1)), env);
            jvm::Check(env);
            return { jvm::ToString(env, uri.get()), jvm::ToBytes(env, bytes.get()) };
        }

        std::string Post(net::HttpRequest request, net::HttpCall& call, Error::Code failure) {
            if ((!request.url.starts_with("https://") && !request.url.starts_with("http://")) || call.Cancelled())
                throw DrmPlaybackError(failure, "No available DRM server URL.");
            request.method = "POST";
            request.followRedirects = false; // do not forward application license headers to another origin
            auto engine = net::GetHttpEngine();
            if (!engine) throw DrmPlaybackError(failure, "No HTTP engine for DRM requests.");
            constexpr std::size_t maxResponseBytes = 4 * 1024 * 1024;
            std::string body;
            struct ResetSink { net::HttpCall& call; ~ResetSink() { call.bodySink = {}; } } reset{ call };
            call.bodySink = [&](int, std::int64_t length, std::span<const std::uint8_t> bytes) {
                if (length > std::int64_t(maxResponseBytes) || bytes.size() > maxResponseBytes - body.size()) return false;
                body.append(reinterpret_cast<const char*>(bytes.data()), bytes.size());
                return true;
            };
            net::HttpResponse reply;
            try { reply = engine->Execute(request, call); }
            catch (const net::HttpError&) { throw DrmPlaybackError(failure, "The DRM server request failed."); }
            if (!reply.Ok() || body.empty() || call.Cancelled())
                throw DrmPlaybackError(failure, "The DRM server did not return a successful response.");
            return body;
        }

        jvm::Local<jbyteArray> ToJavaBytes(JNIEnv* env, std::string_view bytes) {
            return jvm::ToJava(env, std::span(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()));
        }

        void Provision(JNIEnv* env, jobject peer, net::HttpCall& call) {
            try {
                auto method = jvm::detail::Method(env, Bridge(), "provisionRequest", "()[Ljava/lang/Object;");
                jobject value = env->CallObjectMethod(peer, method);
                jvm::Check(env);
                auto request = ReadRequest(env, value);
                if (request.data.empty()) throw DrmPlaybackError(Error::DrmProvisioningFailed, "No DRM provisioning request.");
                std::string body = "{\"signedRequest\":\"";
                body.append(reinterpret_cast<const char*>(request.data.data()), request.data.size());
                body += "\"}";
                auto reply = Post({ .url = std::move(request.url), .headers = {{"Content-Type", "application/json; charset=utf-8"}},
                                    .body = std::move(body) }, call, Error::DrmProvisioningFailed);
                method = jvm::detail::Method(env, Bridge(), "provideProvisioning", "([B)V");
                auto bytes = ToJavaBytes(env, reply);
                env->CallVoidMethod(peer, method, bytes.get());
                jvm::Check(env);
            } catch (const jvm::JavaException& e) {
                if (IsException(env, e, "android/media/DeniedByServerException"))
                    throw DrmPlaybackError(Error::DrmDeviceRevoked, "DRM provisioning was denied.");
                throw DrmPlaybackError(Error::DrmProvisioningFailed, "Android DRM provisioning failed.");
            }
        }
    }

    std::unique_ptr<AndroidDrmSession> AndroidDrmSession::Open(const media::MediaItem::DrmConfiguration& config,
        std::span<const std::uint8_t> initData, const char* containerMime, net::HttpCall& call, std::string_view manifestLicense) {
        const auto& offline = config.offlineLicenseKeySetId;
        if (offline && (offline->empty() || offline->size() > std::size_t(std::numeric_limits<jsize>::max())))
            throw DrmPlaybackError(Error::DrmContentError, "Invalid offline DRM key-set ID.");
        auto session = std::unique_ptr<AndroidDrmSession>(new AndroidDrmSession());
        auto* env = jvm::Env();
        try {
            const auto cls = Bridge();
            const auto create = jvm::detail::StaticMethod(env, cls, "create", "([B)Ldev/kiln/KilnMediaDrmSession;");
            const auto scheme = jvm::ToJava(env, std::span(config.scheme));
            const jvm::Local<jobject> peer(env->CallStaticObjectMethod(cls, create, scheme.get()), env);
            jvm::Check(env);
            if (!peer) throw DrmPlaybackError(Error::DrmSchemeUnsupported, "The Android DRM scheme is unavailable.");
            session->m_Peer = jvm::Global(peer.get(), env);
            const auto open = jvm::detail::Method(env, cls, "open", "()[B");
            std::vector<std::uint8_t> id;
            for (bool provisioned = false;; provisioned = true) {
                try {
                    jvm::Local<jbyteArray> value(static_cast<jbyteArray>(env->CallObjectMethod(peer.get(), open)), env);
                    jvm::Check(env);
                    id = jvm::ToBytes(env, value.get());
                    if (id.empty()) throw DrmPlaybackError(Error::DrmSystemError, "Android did not open a DRM session.");
                    break;
                } catch (const jvm::JavaException& error) {
                    if (!IsException(env, error, "android/media/NotProvisionedException")) throw;
                    if (provisioned) throw DrmPlaybackError(Error::DrmProvisioningFailed, "Android DRM still requires provisioning.");
                    Provision(env, peer.get(), call);
                }
            }
            if (offline) {
                const auto restore = jvm::detail::Method(env, cls, "restoreOfflineKeys", "([B)I");
                const auto keySet = jvm::ToJava(env, std::span(*offline));
                jvm::Check(env);
                if (!keySet) throw DrmPlaybackError(Error::DrmSystemError, "Could not load the offline DRM key-set ID.");
                const auto result = env->CallIntMethod(peer.get(), restore, keySet.get());
                jvm::Check(env);
                if (result == 1) throw DrmPlaybackError(Error::DrmLicenseExpired, "The offline DRM license expired.");
                if (result != 0) throw DrmPlaybackError(Error::DrmLicenseAcquisitionFailed, "Android could not restore the offline DRM license.");
            } else session->LoadKeys(config, initData, containerMime, call, manifestLicense);
            if (call.Cancelled()) throw DrmPlaybackError(Error::DrmLicenseAcquisitionFailed, "DRM license request cancelled.");
            session->m_Crypto = AMediaCrypto_new(config.scheme.data(), id.data(), id.size());
            if (!session->m_Crypto) throw DrmPlaybackError(Error::DrmSystemError, "Could not bind Android MediaCrypto to the DRM session.");
            return session;
        } catch (const jvm::JavaException& error) {
            if (IsException(env, error, "android/media/UnsupportedSchemeException"))
                throw DrmPlaybackError(Error::DrmSchemeUnsupported, "The Android DRM scheme is unavailable.");
            if (IsException(env, error, "android/media/DeniedByServerException"))
                throw DrmPlaybackError(Error::DrmLicenseAcquisitionFailed, "The Android DRM plugin rejected the license.");
            throw DrmPlaybackError(Error::DrmSystemError, "The Android DRM plugin failed.");
        }
    }

    void AndroidDrmSession::LoadKeys(const media::MediaItem::DrmConfiguration& config,
        std::span<const std::uint8_t> initData, const char* containerMime, net::HttpCall& call, std::string_view manifestLicense) {
        auto* env = jvm::Env();
        try {
            const auto cls = Bridge();
            const auto key = jvm::detail::Method(env, cls, "keyRequest", "([BLjava/lang/String;)[Ljava/lang/Object;");
            const auto provide = jvm::detail::Method(env, cls, "provideKeys", "([B)V");
            const auto data = jvm::ToJava(env, initData);
            const auto mime = jvm::ToJava(env, containerMime);
            bool provisioned = false;
            for (;;) {
                try {
                    if (call.Cancelled()) throw DrmPlaybackError(Error::DrmLicenseAcquisitionFailed, "DRM license request cancelled.");
                    jobject value = env->CallObjectMethod(m_Peer.get(), key, data.get(), mime.get());
                    jvm::Check(env);
                    auto request = ReadRequest(env, value);
                    if (request.data.empty()) throw DrmPlaybackError(Error::DrmContentError, "Android did not produce a DRM license request.");
                    net::HttpRequest http;
                    if (config.forceDefaultLicenseUri) http.url = config.licenseUri;
                    else if (!request.url.empty()) http.url = std::move(request.url);
                    else http.url = manifestLicense.empty() ? std::string_view(config.licenseUri) : manifestLicense;
                    http.headers.Set("Content-Type", config.scheme == media::stream::kClearkeyUuid ? "application/json" : "application/octet-stream");
                    if (config.scheme == media::stream::kPlayreadyUuid) {
                        http.headers.Set("Content-Type", "text/xml");
                        http.headers.Set("SOAPAction", "http://schemas.microsoft.com/DRM/2007/03/protocols/AcquireLicense");
                    }
                    for (const auto& [name, value] : config.licenseRequestHeaders) http.headers.Set(name, value);
                    http.body.assign(reinterpret_cast<const char*>(request.data.data()), request.data.size());
                    auto reply = Post(std::move(http), call, Error::DrmLicenseAcquisitionFailed);
                    auto response = ToJavaBytes(env, reply);
                    env->CallVoidMethod(m_Peer.get(), provide, response.get());
                    jvm::Check(env);
                    return;
                } catch (const jvm::JavaException& error) {
                    if (!IsException(env, error, "android/media/NotProvisionedException")) throw;
                    if (std::exchange(provisioned, true))
                        throw DrmPlaybackError(Error::DrmProvisioningFailed, "Android DRM still requires provisioning.");
                    Provision(env, m_Peer.get(), call);
                }
            }
        } catch (const jvm::JavaException& error) {
            if (IsException(env, error, "android/media/DeniedByServerException"))
                throw DrmPlaybackError(Error::DrmLicenseAcquisitionFailed, "The Android DRM plugin rejected the license.");
            throw DrmPlaybackError(Error::DrmSystemError, "The Android DRM plugin failed.");
        }
    }

    AndroidDrmSession::~AndroidDrmSession() {
        if (m_Crypto) AMediaCrypto_delete(m_Crypto);
        if (m_Peer) try {
            auto* env = jvm::Env();
            const auto close = jvm::detail::Method(env, Bridge(), "close", "()V");
            env->CallVoidMethod(m_Peer.get(), close);
            jvm::Check(env);
        } catch (const std::exception&) {}
    }

    bool AndroidDrmSession::RequiresSecureDecoder(std::string_view mime) const {
        try {
            auto* env = jvm::Env();
            const auto method = jvm::detail::Method(env, Bridge(), "requiresSecureDecoder", "(Ljava/lang/String;)Z");
            const auto type = jvm::ToJava(env, mime);
            const bool secure = env->CallBooleanMethod(m_Peer.get(), method, type.get());
            jvm::Check(env);
            return secure;
        } catch (const std::exception&) {
            throw DrmPlaybackError(Error::DrmSystemError, "Android did not report its secure-decoder requirement.");
        }
    }
}
