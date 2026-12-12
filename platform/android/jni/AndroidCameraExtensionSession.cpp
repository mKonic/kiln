#include "AndroidCameraExtensionSession.h"

#include "kiln/jvm/Jvm.h"
#include "kiln/runtime/Task.h"

#include <android/native_window_jni.h>
#include <bit>
#include <map>
#include <mutex>

namespace kiln::android {
    namespace {
        // The NDK cameras use increasing low handles. The high bit selects the Java host.
        constexpr std::uint64_t kExtension = std::uint64_t{ 1 } << 63;
        using StillCallbacks = media::CameraHost::StillCallbacks;
        struct Device {
            rt::Dispatcher* main = nullptr;
            jvm::Global<jobject> java;
            media::CameraHost::Callbacks callbacks;
            std::uint64_t token = 0;
            StillCallbacks picture;
            bool closed = false;   // dispatcher thread only
        };
        std::mutex g_Mutex;
        std::map<std::uint64_t, std::shared_ptr<Device>> g_Devices;
        std::uint64_t g_NextHandle = 1; // dispatcher thread

        std::shared_ptr<Device> Find(std::uint64_t handle) {
            std::lock_guard guard(g_Mutex);
            const auto it = g_Devices.find(handle);
            return it != g_Devices.end() ? it->second : nullptr;
        }

        void JNICALL Opened(JNIEnv*, jclass, jlong handle) {
            if (auto d = Find(std::bit_cast<std::uint64_t>(handle)))
                d->main->PostFromAnyThread([d] { if (!d->closed && d->callbacks.onOpened) d->callbacks.onOpened(); });
        }
        void JNICALL Error(JNIEnv* env, jclass, jlong handle, jint reason, jstring message) {
            if (auto d = Find(std::bit_cast<std::uint64_t>(handle)))
                d->main->PostFromAnyThread([d, reason, text = jvm::ToString(env, message)]() mutable {
                    if (!d->closed && d->callbacks.onError) d->callbacks.onError(media::CameraState::Error(reason), std::move(text));
                });
        }
        void JNICALL Picture(JNIEnv* env, jclass, jlong handle, jlong token, jbyteArray image, jstring message) {
            if (auto d = Find(std::bit_cast<std::uint64_t>(handle))) {
                auto jpeg = image ? jvm::ToBytes(env, image) : std::vector<std::uint8_t>{};
                auto why = message ? jvm::ToString(env, message) : std::string{};
                d->main->PostFromAnyThread([d, token, jpeg = std::move(jpeg), why = std::move(why)]() mutable {
                    if (!d->closed && std::uint64_t(token) == d->token && d->picture.onJpeg)
                        std::exchange(d->picture, {}).onJpeg(std::move(jpeg), std::move(why));
                });
            }
        }

        void JNICALL CaptureEvent(JNIEnv*, jclass, jlong handle, jlong token, jint progress) {
            if (auto d = Find(std::bit_cast<std::uint64_t>(handle)))
                d->main->PostFromAnyThread([d, token, progress] {
                    if (d->closed || std::uint64_t(token) != d->token || !d->picture.onJpeg) return;
                    if (progress == -1) {
                        if (auto started = std::exchange(d->picture.onStarted, {})) started();
                    } else if (auto update = d->picture.onProgress) update(progress);
                });
        }

        void JNICALL ExtensionResult(JNIEnv*, jclass, jlong handle, jint strength, jint mode) {
            if (auto d = Find(std::bit_cast<std::uint64_t>(handle)))
                d->main->PostFromAnyThread([d, strength, mode] {
                    if (!d->closed && d->callbacks.onExtensionResult)
                        d->callbacks.onExtensionResult(strength >= 0 ? std::optional<int>(strength) : std::nullopt,
                            mode >= 0 ? std::optional<media::ExtensionMode>(media::ExtensionMode(mode)) : std::nullopt);
                });
        }

        jclass Bridge(JNIEnv* env) {
            static const auto type = [env] {
                auto cls = jvm::FindClass("dev/kiln/KilnCameraExtensionSession");
                const JNINativeMethod callbacks[] = {
                    { "nativeOpened", "(J)V", reinterpret_cast<void*>(&Opened) },
                    { "nativeError", "(JILjava/lang/String;)V", reinterpret_cast<void*>(&Error) },
                    { "nativePicture", "(JJ[BLjava/lang/String;)V", reinterpret_cast<void*>(&Picture) },
                    { "nativeCaptureEvent", "(JJI)V", reinterpret_cast<void*>(&CaptureEvent) },
                    { "nativeExtensionResult", "(JII)V", reinterpret_cast<void*>(&ExtensionResult) },
                };
                const auto result = env->RegisterNatives(cls.get(), callbacks, std::size(callbacks));
                jvm::Check(env);
                if (result != JNI_OK) throw std::runtime_error("Could not register camera extension callbacks");
                return cls;
            }();
            return type.get();
        }
    }

    bool IsExtensionCamera(std::uint64_t handle) { return (handle & kExtension) != 0; }

    std::uint64_t OpenExtensionCamera(const std::string& id, media::ExtensionMode mode, media::CameraHost::Callbacks callbacks) {
        try {
            auto* env = jvm::Env();
            auto cls = Bridge(env);
            const auto method = jvm::detail::StaticMethod(env, cls, "open", "(Ljava/lang/String;IJ)Ldev/kiln/KilnCameraExtensionSession;");
            auto name = jvm::ToJava(env, id);
            const auto handle = kExtension | g_NextHandle++;
            auto d = std::make_shared<Device>();
            d->main = &rt::Dispatcher::Main();
            d->callbacks = std::move(callbacks);
            // Register before the Java open is posted so an immediate open callback has an owner.
            {
                std::lock_guard guard(g_Mutex);
                g_Devices.emplace(handle, d);
            }
            try {
                jvm::Local<jobject> object(env->CallStaticObjectMethod(cls, method, name.get(), jint(mode), std::bit_cast<jlong>(handle)), env);
                jvm::Check(env);
                if (object) {
                    d->java = jvm::Global<jobject>(object.get(), env);
                    return handle;
                }
            } catch (const std::exception&) {}
            std::lock_guard guard(g_Mutex);
            g_Devices.erase(handle);
        } catch (const std::exception&) {}
        return 0;
    }

    bool ConfigureExtensionCamera(std::uint64_t handle, const media::CameraOutputs& outputs) {
        const auto d = Find(handle);
        if (!d || !d->java) return false;
        try {
            auto* env = jvm::Env();
            const auto configure = jvm::detail::Method(env, Bridge(env), "configure", "(Landroid/view/Surface;II)Z");
            auto* window = static_cast<ANativeWindow*>(outputs.preview.nativeWindow);
            jvm::Local<jobject> preview(window ? ANativeWindow_toSurface(env, window) : nullptr, env);
            jvm::Check(env);
            if (window && !preview) return false;
            const bool result = env->CallBooleanMethod(d->java.get(), configure, preview.get(), outputs.jpegSize.width, outputs.jpegSize.height);
            jvm::Check(env);
            return result;
        } catch (const std::exception&) { return false; }
    }

    void CaptureExtensionCamera(std::uint64_t handle, int quality, int orientation, StillCallbacks callbacks) {
        const auto d = Find(handle);
        if (!d || !d->java || d->picture.onJpeg) {
            if (callbacks.onJpeg) callbacks.onJpeg({}, "The extension has no ready JPEG output.");
            return;
        }
        const jint flags = (callbacks.onStarted ? 1 : 0) | (callbacks.onProgress ? 2 : 0);
        d->picture = std::move(callbacks);
        try {
            auto* env = jvm::Env();
            const auto capture = jvm::detail::Method(env, Bridge(env), "capture", "(JIII)Z");
            const bool result = env->CallBooleanMethod(d->java.get(), capture, jlong(++d->token), quality, orientation, flags);
            jvm::Check(env);
            if (result) return;
        } catch (const std::exception&) {}
        if (d->picture.onJpeg) std::exchange(d->picture, {}).onJpeg({}, "Cannot submit the extension capture request.");
    }

    bool SetExtensionStrength(std::uint64_t handle, int strength) {
        const auto d = Find(handle);
        if (!d || !d->java) return false;
        try {
            auto* env = jvm::Env();
            const auto method = jvm::detail::Method(env, Bridge(env), "setStrength", "(I)Z");
            const bool queued = env->CallBooleanMethod(d->java.get(), method, strength);
            jvm::Check(env);
            return queued;
        } catch (const std::exception&) { return false; }
    }

    media::ImageCaptureLatencyEstimate RealtimeExtensionCaptureLatency(std::uint64_t handle) {
        const auto d = Find(handle);
        if (!d || !d->java) return {};
        try {
            auto* env = jvm::Env();
            const auto method = jvm::detail::Method(env, Bridge(env), "realtimeCaptureLatency", "()[J");
            jvm::Local<jlongArray> data(static_cast<jlongArray>(env->CallObjectMethod(d->java.get(), method)), env);
            jvm::Check(env);
            if (!data || env->GetArrayLength(data.get()) != 2) return {};
            jlong values[2];
            env->GetLongArrayRegion(data.get(), 0, 2, values);
            jvm::Check(env);
            return { values[0], values[1] };
        } catch (const std::exception&) { return {}; }
    }

    void CloseExtensionCamera(std::uint64_t handle) {
        auto d = Find(handle);
        if (!d) return;
        {
            std::lock_guard guard(g_Mutex);
            g_Devices.erase(handle);
        }
        d->closed = true;
        d->picture = {};  // the Camera impl fails its pending request on source loss
        if (!d->java) return;
        try {
            auto* env = jvm::Env();
            const auto close = jvm::detail::Method(env, Bridge(env), "close", "()V");
            env->CallVoidMethod(d->java.get(), close);
            jvm::Check(env);
        } catch (const std::exception&) {}
    }
}
