#include "AndroidDrmSession.h"
#include "kiln/PlatformPart.h"
#include "AndroidMedia.h"
#include "kiln/media/OfflineDrmLicenses.h"
#include "kiln/media/internal/DrmExceptionWorkaround.h"
#include "kiln/media/internal/OfflineDrmRenewal.h"
#include "kiln/media/stream/DrmInitData.h"

#include <android/api-level.h>
#include <limits>
#include <map>
#include <mutex>

namespace kiln::android {
    namespace {
        using Error = media::PlaybackException;
        using KeyListener = kiln::Function<void()>;
        std::mutex g_KeyListenersMutex;
        std::map<std::uint64_t, std::shared_ptr<KeyListener>> g_KeyListeners;
        std::uint64_t g_NextKeyListener = 1;

        void JNICALL OnKeyRequired(JNIEnv*, jclass, jlong token) {
            std::shared_ptr<KeyListener> listener;
            {
                std::lock_guard lock(g_KeyListenersMutex);
                if (auto it = g_KeyListeners.find(std::uint64_t(token)); it != g_KeyListeners.end()) listener = it->second;
            }
            if (listener) (*listener)();
        }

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

        net::HttpRequest LicenseRequest(const media::MediaItem::DrmConfiguration& config, Request request, std::string_view manifestLicense) {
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
            return http;
        }

        void CheckCancelled(const net::HttpCall& call) {
            if (call.Cancelled()) throw DrmPlaybackError(Error::DrmLicenseAcquisitionFailed, "DRM license request cancelled.");
        }

        void CheckKeySetId(std::span<const std::uint8_t> id) {
            if (id.empty() || id.size() > std::size_t(std::numeric_limits<jsize>::max()))
                throw DrmPlaybackError(Error::DrmContentError, "Invalid offline DRM key-set ID.");
        }

        using ConstructorFailure = media::detail::DrmConstructorFailure;

        ConstructorFailure FailedConstructor(const jvm::JavaException& error) {
            return media::detail::DetectDrmConstructorFailure(android_get_device_api_level(), error.className, error.what());
        }

        bool NeedsProvisioning(JNIEnv* env, const jvm::JavaException& error) {
            return IsException(env, error, "android/media/NotProvisionedException") ||
                FailedConstructor(error) == ConstructorFailure::NotProvisioned;
        }

        // What the plugin said; Android appends its whole log to some messages.
        std::string Reason(const jvm::JavaException& error) {
            const std::string_view text = error.what();
            return std::string(text.substr(0, text.find('\n')));
        }

        [[noreturn]] void KeyError(JNIEnv* env, const jvm::JavaException& error) {
            if (NeedsProvisioning(env, error)) throw DrmNotProvisioned();
            if (IsException(env, error, "android/media/DeniedByServerException"))
                throw DrmPlaybackError(Error::DrmLicenseAcquisitionFailed, "The Android DRM plugin rejected the license: " + Reason(error));
            throw DrmPlaybackError(Error::DrmSystemError, "The Android DRM plugin failed: " + Reason(error));
        }
    }

    std::string AndroidDrmSession::FetchResponse(net::HttpRequest request, net::HttpCall& call, bool provisioning) {
        return Post(std::move(request), call, provisioning ? Error::DrmProvisioningFailed : Error::DrmLicenseAcquisitionFailed);
    }

    net::HttpRequest AndroidDrmSession::MakeProvisionRequest() {
        auto* env = jvm::Env();
        try {
            const auto method = jvm::detail::Method(env, Bridge(), "provisionRequest", "()[Ljava/lang/Object;");
            const auto value = env->CallObjectMethod(m_Peer.get(), method);
            jvm::Check(env);
            auto request = ReadRequest(env, value);
            if (request.data.empty()) throw DrmPlaybackError(Error::DrmProvisioningFailed, "No DRM provisioning request.");
            std::string body = "{\"signedRequest\":\"";
            body.append(reinterpret_cast<const char*>(request.data.data()), request.data.size());
            body += "\"}";
            return { .url = std::move(request.url), .headers = {{"Content-Type", "application/json; charset=utf-8"}}, .body = std::move(body) };
        } catch (const jvm::JavaException& error) {
            throw DrmPlaybackError(Error::DrmProvisioningFailed, "Android DRM could not request provisioning: " + Reason(error));
        }
    }

    void AndroidDrmSession::AcceptProvisionResponse(std::string_view response) {
        auto* env = jvm::Env();
        try {
            const auto method = jvm::detail::Method(env, Bridge(), "provideProvisioning", "([B)V");
            const auto bytes = ToJavaBytes(env, response);
            env->CallVoidMethod(m_Peer.get(), method, bytes.get());
            jvm::Check(env);
        } catch (const jvm::JavaException& error) {
            if (IsException(env, error, "android/media/DeniedByServerException"))
                throw DrmPlaybackError(Error::DrmDeviceRevoked, "DRM provisioning was denied: " + Reason(error));
            throw DrmPlaybackError(Error::DrmProvisioningFailed, "Android DRM provisioning failed: " + Reason(error));
        }
    }

    void AndroidDrmSession::Provision(net::HttpCall& call) {
        auto response = FetchResponse(MakeProvisionRequest(), call, true);
        if (call.Cancelled()) throw DrmPlaybackError(Error::DrmProvisioningFailed, "DRM provisioning was cancelled.");
        AcceptProvisionResponse(response);
    }

    std::unique_ptr<AndroidDrmSession> AndroidDrmSession::CreatePeer(std::span<const std::uint8_t> scheme) {
        auto session = std::unique_ptr<AndroidDrmSession>(new AndroidDrmSession());
        auto* env = jvm::Env();
        try {
            const auto cls = Bridge();
            const auto create = jvm::detail::StaticMethod(env, cls, "create", "([B)Ldev/kiln/KilnMediaDrmSession;");
            const auto uuid = jvm::ToJava(env, scheme);
            const jvm::Local<jobject> peer(env->CallStaticObjectMethod(cls, create, uuid.get()), env);
            jvm::Check(env);
            if (!peer) throw DrmPlaybackError(Error::DrmSchemeUnsupported, "The Android DRM scheme is unavailable.");
            session->m_Peer = jvm::Global(peer.get(), env);
            return session;
        } catch (const jvm::JavaException& error) {
            if (IsException(env, error, "android/media/UnsupportedSchemeException"))
                throw DrmPlaybackError(Error::DrmSchemeUnsupported, "The Android DRM scheme is unavailable.");
            KeyError(env, error);
        }
    }

    std::vector<std::uint8_t> AndroidDrmSession::OpenSession(net::HttpCall& call) {
        auto* env = jvm::Env();
        for (bool provisioned = false;; provisioned = true) {
            CheckCancelled(call);
            try {
                const auto open = jvm::detail::Method(env, Bridge(), "open", "()[B");
                const jvm::Local<jbyteArray> value(static_cast<jbyteArray>(env->CallObjectMethod(m_Peer.get(), open)), env);
                jvm::Check(env);
                auto id = jvm::ToBytes(env, value.get());
                if (id.empty()) throw DrmPlaybackError(Error::DrmSystemError, "Android did not open a DRM session.");
                return id;
            } catch (const jvm::JavaException& error) {
                if (IsException(env, error, "android/media/ResourceBusyException") ||
                    FailedConstructor(error) == ConstructorFailure::ResourceBusy) throw DrmResourceBusy();
                if (!NeedsProvisioning(env, error)) KeyError(env, error);
                if (provisioned) throw DrmNotProvisioned();
                Provision(call);
            }
        }
    }

    void AndroidDrmSession::CloseOpenSession() noexcept {
        try {
            auto* env = jvm::Env();
            const auto close = jvm::detail::Method(env, Bridge(), "closeOpenSession", "()V");
            env->CallVoidMethod(m_Peer.get(), close);
            jvm::Check(env);
        } catch (const std::exception&) {}
    }

    void AndroidDrmSession::RestoreOfflineKeys(std::span<const std::uint8_t> id) {
        CheckKeySetId(id);
        auto* env = jvm::Env();
        try {
            const auto restore = jvm::detail::Method(env, Bridge(), "restoreOfflineKeys", "([B)I");
            const auto keySet = jvm::ToJava(env, id);
            jvm::Check(env);
            if (!keySet) throw DrmPlaybackError(Error::DrmSystemError, "Could not load the offline DRM key-set ID.");
            const auto result = env->CallIntMethod(m_Peer.get(), restore, keySet.get());
            jvm::Check(env);
            if (result == 1) throw DrmPlaybackError(Error::DrmLicenseExpired, "The offline DRM license expired.");
            if (result != 0) throw DrmPlaybackError(Error::DrmLicenseAcquisitionFailed, "Android could not restore the offline DRM license.");
        } catch (const jvm::JavaException& error) { KeyError(env, error); }
    }

    std::unique_ptr<AndroidDrmSession> AndroidDrmSession::Open(const media::MediaItem::DrmConfiguration& config,
        std::span<const std::uint8_t> initData, const char* containerMime, net::HttpCall& call, std::string_view manifestLicense) {
        if (config.offlineLicenseKeySetId) CheckKeySetId(*config.offlineLicenseKeySetId);
        auto session = CreatePeer(config.scheme);
        const auto id = session->OpenSession(call);
        if (config.offlineLicenseKeySetId) {
            session->RestoreOfflineKeys(*config.offlineLicenseKeySetId);
            CheckCancelled(call);
            if (session->OfflineRenewalDue(config))
                session->m_RenewedOfflineKeySetId = session->ExchangeOffline(config, {}, {}, {}, call, {});
        } else session->LoadKeys(config, initData, containerMime, call, manifestLicense);
        CheckCancelled(call);
        session->m_Crypto = AMediaCrypto_new(config.scheme.data(), id.data(), id.size());
        if (!session->m_Crypto) throw DrmPlaybackError(Error::DrmSystemError, "Could not bind Android MediaCrypto to the DRM session.");
        return session;
    }

    net::HttpRequest AndroidDrmSession::MakeKeyRequest(const media::MediaItem::DrmConfiguration& config,
        std::span<const std::uint8_t> initData, const char* containerMime, std::string_view manifestLicense) {
        auto* env = jvm::Env();
        try {
            const auto key = jvm::detail::Method(env, Bridge(), "keyRequest", "([BLjava/lang/String;)[Ljava/lang/Object;");
            const auto data = jvm::ToJava(env, initData);
            const auto mime = jvm::ToJava(env, containerMime);
            const auto value = env->CallObjectMethod(m_Peer.get(), key, data.get(), mime.get());
            jvm::Check(env);
            return LicenseRequest(config, ReadRequest(env, value), manifestLicense);
        } catch (const jvm::JavaException& error) { KeyError(env, error); }
    }

    void AndroidDrmSession::AcceptKeyResponse(std::string_view response) {
        auto* env = jvm::Env();
        try {
            const auto provide = jvm::detail::Method(env, Bridge(), "provideKeys", "([B)V");
            const auto bytes = ToJavaBytes(env, response);
            env->CallVoidMethod(m_Peer.get(), provide, bytes.get());
            jvm::Check(env);
        } catch (const jvm::JavaException& error) { KeyError(env, error); }
    }

    void AndroidDrmSession::LoadKeys(const media::MediaItem::DrmConfiguration& config,
        std::span<const std::uint8_t> initData, const char* containerMime, net::HttpCall& call, std::string_view manifestLicense) {
        for (bool provisioned = false;; provisioned = true) {
            try {
                if (call.Cancelled()) throw DrmPlaybackError(Error::DrmLicenseAcquisitionFailed, "DRM license request cancelled.");
                auto reply = FetchResponse(MakeKeyRequest(config, initData, containerMime, manifestLicense), call, false);
                if (call.Cancelled()) throw DrmPlaybackError(Error::DrmLicenseAcquisitionFailed, "DRM license request cancelled.");
                AcceptKeyResponse(reply);
                return;
            } catch (const DrmNotProvisioned&) {
                if (provisioned) throw;
                Provision(call);
            }
        }
    }

    void AndroidDrmSession::ListenForKeys(KeyListener callback) {
        auto* env = jvm::Env();
        static const auto listen = jvm::detail::Method(env, Bridge(), "listenForKeys", "(J)V");
        static const bool registered = [&] {
            const JNINativeMethod method{ "nativeKeyRequired", "(J)V", reinterpret_cast<void*>(&OnKeyRequired) };
            const auto result = env->RegisterNatives(Bridge(), &method, 1);
            jvm::Check(env);
            return result == JNI_OK;
        }();
        if (!registered) throw DrmPlaybackError(Error::DrmSystemError, "Android DRM could not register its event callback.");
        {
            std::lock_guard lock(g_KeyListenersMutex);
            if (m_Listener) g_KeyListeners.erase(m_Listener);
            m_Listener = g_NextKeyListener++;
            g_KeyListeners.emplace(m_Listener, std::make_shared<KeyListener>(std::move(callback)));
        }
        env->CallVoidMethod(m_Peer.get(), listen, jlong(m_Listener));
        jvm::Check(env);
    }

    media::PlaybackException::Code AndroidDrmSession::DecryptionError() noexcept {
        try {
            auto* env = jvm::Env();
            const auto query = jvm::detail::Method(env, Bridge(), "keyFailure", "()I");
            const auto failure = env->CallIntMethod(m_Peer.get(), query);
            jvm::Check(env);
            if (failure == 1) return Error::DrmLicenseExpired;
            if (failure == 2) return Error::DrmDisallowedOperation;
        } catch (const std::exception&) {}
        return Error::DrmSystemError;
    }

    AndroidDrmSession::~AndroidDrmSession() {
        if (m_Listener) {
            std::lock_guard lock(g_KeyListenersMutex);
            g_KeyListeners.erase(m_Listener);
        }
        if (m_Crypto) AMediaCrypto_delete(m_Crypto);
        if (m_Peer) try {
            auto* env = jvm::Env();
            const auto close = jvm::detail::Method(env, Bridge(), "close", "()V");
            env->CallVoidMethod(m_Peer.get(), close);
            jvm::Check(env);
        } catch (const std::exception&) {}
    }

    media::OfflineDrmStatus AndroidDrmSession::ReadOfflineStatus() {
        auto* env = jvm::Env();
        const auto query = jvm::detail::Method(env, Bridge(), "offlineDurations", "()[J");
        const jvm::Local<jlongArray> output(static_cast<jlongArray>(env->CallObjectMethod(m_Peer.get(), query)), env);
        jvm::Check(env);
        media::OfflineDrmStatus status;
        if (output && env->GetArrayLength(output.get()) == 2) {
            jlong seconds[2];
            env->GetLongArrayRegion(output.get(), 0, 2, seconds);
            jvm::Check(env);
            if (seconds[0] >= 0) status.licenseSeconds = seconds[0];
            if (seconds[1] >= 0) status.playbackSeconds = seconds[1];
            status.expired = status.licenseSeconds == 0 || status.playbackSeconds == 0;
        }
        return status;
    }

    bool AndroidDrmSession::OfflineRenewalDue(const media::MediaItem::DrmConfiguration& config) {
        return config.offlineLicenseKeySetId && config.scheme == media::stream::kWidevineUuid &&
            media::detail::WidevineOfflineRenewalDue(ReadOfflineStatus());
    }

    net::HttpRequest AndroidDrmSession::MakeOfflineKeyRequest(const media::MediaItem::DrmConfiguration& config,
        std::span<const std::uint8_t> initData, std::string_view mime, std::span<const std::uint8_t> releaseId,
        std::string_view manifestLicense) {
        auto* env = jvm::Env();
        try {
            const auto request = jvm::detail::Method(env, Bridge(), "offlineRequest", "([BLjava/lang/String;[B)[Ljava/lang/Object;");
            const auto data = initData.empty() ? jvm::Local<jbyteArray>{} : jvm::ToJava(env, initData);
            const auto type = mime.empty() ? jvm::Local<jstring>{} : jvm::ToJava(env, mime);
            const auto scope = releaseId.empty() ? jvm::Local<jbyteArray>{} : jvm::ToJava(env, releaseId);
            jvm::Check(env);
            if ((!initData.empty() && !data) || (!mime.empty() && !type) || (!releaseId.empty() && !scope))
                throw DrmPlaybackError(Error::DrmSystemError, "Could not prepare the offline DRM request.");
            const auto value = env->CallObjectMethod(m_Peer.get(), request, data.get(), type.get(), scope.get());
            jvm::Check(env);
            return LicenseRequest(config, ReadRequest(env, value), manifestLicense);
        } catch (const jvm::JavaException& error) { KeyError(env, error); }
    }

    std::vector<std::uint8_t> AndroidDrmSession::AcceptOfflineKeyResponse(std::string_view reply, std::span<const std::uint8_t> releaseId) {
        auto* env = jvm::Env();
        try {
            const auto provide = jvm::detail::Method(env, Bridge(), "provideOfflineResponse", "([B[B)[B");
            const auto response = ToJavaBytes(env, reply);
            const auto scope = releaseId.empty() ? jvm::Local<jbyteArray>{} : jvm::ToJava(env, releaseId);
            jvm::Check(env);
            if (!response || (!releaseId.empty() && !scope))
                throw DrmPlaybackError(Error::DrmSystemError, "Could not prepare the offline DRM response.");
            const jvm::Local<jbyteArray> result(static_cast<jbyteArray>(env->CallObjectMethod(m_Peer.get(), provide, response.get(), scope.get())), env);
            jvm::Check(env);
            return releaseId.empty() ? jvm::ToBytes(env, result.get()) : std::vector<std::uint8_t>{};
        } catch (const jvm::JavaException& error) { KeyError(env, error); }
    }

    std::vector<std::uint8_t> AndroidDrmSession::ExchangeOffline(const media::MediaItem::DrmConfiguration& config,
        std::span<const std::uint8_t> initData, std::string_view mime, std::span<const std::uint8_t> releaseId,
        net::HttpCall& call, std::string_view manifestLicense) {
        for (bool provisioned = false;; provisioned = true) {
            try {
                CheckCancelled(call);
                const auto reply = FetchResponse(MakeOfflineKeyRequest(config, initData, mime, releaseId, manifestLicense), call, false);
                CheckCancelled(call);
                return AcceptOfflineKeyResponse(reply, releaseId);
            } catch (const DrmNotProvisioned&) {
                if (provisioned) throw;
                Provision(call);
            }
        }
    }

    class AndroidOfflineDrmLicenses final : public media::OfflineDrmLicenses {
    public:
        static Result<std::unique_ptr<OfflineDrmLicenses>> Create(media::MediaItem::DrmConfiguration config) {
            try {
                auto peer = AndroidDrmSession::CreatePeer(config.scheme);
                return std::unique_ptr<OfflineDrmLicenses>(new AndroidOfflineDrmLicenses(std::move(config), std::move(peer)));
            } catch (const DrmPlaybackError& error) { return std::unexpected(Error{ error.code, error.what() }); }
            catch (const std::exception&) { return std::unexpected(Error{ Error::DrmSystemError, "Could not create Android offline DRM." }); }
        }

        Result<KeySetId> Acquire(std::span<const std::uint8_t> initData, std::string_view mime, net::HttpCall& call,
                                 std::string_view manifestLicense) override {
            if (initData.empty() || initData.size() > std::size_t(std::numeric_limits<jsize>::max()) || mime.empty())
                return std::unexpected(Error{ Error::DrmContentError, "Offline acquisition requires DRM initialization data and MIME type." });
            return Run<KeySetId>(call, [&] {
                auto result = m_Session->ExchangeOffline(m_Config, initData, mime, {}, call, manifestLicense);
                if (result.empty()) throw DrmPlaybackError(Error::DrmLicenseAcquisitionFailed, "Android did not return an offline key-set ID.");
                return result;
            });
        }

        Result<KeySetId> Renew(std::span<const std::uint8_t> id, net::HttpCall& call) override {
            if (auto invalid = ValidateId(id)) return std::unexpected(std::move(*invalid));
            return Run<KeySetId>(call, [&] {
                m_Session->RestoreOfflineKeys(id);
                auto result = m_Session->ExchangeOffline(m_Config, {}, {}, {}, call, {});
                if (result.empty()) result.assign(id.begin(), id.end());
                return result;
            });
        }

        Result<void> Release(std::span<const std::uint8_t> id, net::HttpCall& call) override {
            if (auto invalid = ValidateId(id)) return std::unexpected(std::move(*invalid));
            return Run<void>(call, [&] { m_Session->ExchangeOffline(m_Config, {}, {}, id, call, {}); });
        }

        Result<media::OfflineDrmStatus> Query(std::span<const std::uint8_t> id, net::HttpCall& call) override {
            if (auto invalid = ValidateId(id)) return std::unexpected(std::move(*invalid));
            return Run<media::OfflineDrmStatus>(call, [&] {
                try { m_Session->RestoreOfflineKeys(id); }
                catch (const DrmPlaybackError& error) {
                    if (error.code != Error::DrmLicenseExpired) throw;
                    return media::OfflineDrmStatus{ .expired = true };
                }
                auto status = m_Session->ReadOfflineStatus();
                CheckCancelled(call);
                return status;
            });
        }

    private:
        AndroidOfflineDrmLicenses(media::MediaItem::DrmConfiguration config, std::unique_ptr<AndroidDrmSession> session)
            : m_Config(std::move(config)), m_Session(std::move(session)) {}

        static std::optional<Error> ValidateId(std::span<const std::uint8_t> id) {
            try { CheckKeySetId(id); return {}; }
            catch (const DrmPlaybackError& error) { return Error{ error.code, error.what() }; }
        }

        template<class T, class Work> Result<T> Run(net::HttpCall& call, Work work) {
            struct Close { AndroidDrmSession& session; ~Close() { session.CloseOpenSession(); } } close{ *m_Session };
            try {
                m_Session->OpenSession(call);
                CheckCancelled(call);
                if constexpr (std::is_void_v<T>) { work(); return {}; }
                else return work();
            } catch (const DrmPlaybackError& error) { return std::unexpected(Error{ error.code, error.what() }); }
            catch (const std::exception&) { return std::unexpected(Error{ Error::DrmSystemError, "The Android offline DRM operation failed." }); }
        }

        media::MediaItem::DrmConfiguration m_Config;
        std::unique_ptr<AndroidDrmSession> m_Session;
    };

    void InstallOfflineDrmLicenses() { media::detail::SetOfflineDrmFactory(AndroidOfflineDrmLicenses::Create); }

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

extern "C" void kiln_part_offline_drm() { kiln::android::InstallOfflineDrmLicenses(); }
