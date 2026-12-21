#include "AndroidCameraRawSession.h"

#include "AndroidCameraRequest.h"
#include "kiln/media/internal/CameraFlashState.h"
#include "kiln/jvm/Jvm.h"
#include "kiln/runtime/Task.h"

#include <android/native_window_jni.h>
#include <atomic>
#include <limits>
#include <map>
#include <mutex>

namespace kiln::android {
    namespace {
        constexpr std::uint64_t kRaw = std::uint64_t{1} << 61;
        constexpr std::uint64_t kMask = std::uint64_t{7} << 61;
        struct Device {
            rt::Dispatcher* main = &rt::Dispatcher::Main();
            jvm::Global<jobject> peer;
            media::CameraHost::Callbacks callbacks;
            media::CameraHost::RawCallbacks still;
            std::atomic<std::uint64_t> token{ 0 };
            std::uint64_t nextShot = 1;
            bool open = false, closed = false;
        };
        std::mutex g_Mutex;
        std::map<std::uint64_t, std::shared_ptr<Device>> g_Devices;
        std::uint64_t g_Next = 1;

        std::shared_ptr<Device> Find(std::uint64_t handle) {
            std::lock_guard lock(g_Mutex);
            auto it = g_Devices.find(handle);
            return it == g_Devices.end() ? nullptr : it->second;
        }
        void JNICALL Opened(JNIEnv*, jclass, jlong handle) {
            if (auto d = Find(handle)) d->main->PostFromAnyThread([d] {
                if (d->closed || d->open) return;
                d->open = true;
                if (d->callbacks.onOpened) d->callbacks.onOpened();
            });
        }
        void JNICALL Error(JNIEnv* env, jclass, jlong handle, jint reason, jstring message) {
            if (auto d = Find(handle)) try {
                d->main->PostFromAnyThread([d, reason, why = jvm::ToString(env, message)]() mutable {
                    if (d->closed) return;
                    d->open = false;
                    if (d->callbacks.onError) d->callbacks.onError(media::CameraState::Error(reason), std::move(why));
                });
            } catch (const std::exception&) {}
        }
        void JNICALL Frame(JNIEnv* env, jclass, jlong handle, jlong revision, jint af, jint ae, jint awb, jint ev, jint strength, jint requestAe, jint resultAe, jint boost, jint stabilization, jint nightIndicator, jstring physicalCameraId) {
            if (auto d = Find(handle)) try { d->main->PostFromAnyThread([d, revision, af, ae, awb, ev, strength, requestAe, resultAe, boost, stabilization, nightIndicator, physicalId = jvm::ToString(env, physicalCameraId)] {
                if (d->open && !d->closed && d->callbacks.onResult)
                    d->callbacks.onResult({ af, ae, awb, std::uint64_t(revision),
                        ev == std::numeric_limits<jint>::min() ? std::nullopt : std::optional<int>(ev), strength, requestAe, resultAe, boost,
                        stabilization >= 0 && stabilization <= 2 ? std::optional(media::StabilizationMode(stabilization)) : std::nullopt,
                        nightIndicator >= 0 ? std::optional<int>(nightIndicator) : std::nullopt, physicalId });
            }); } catch (const std::exception&) {}
        }
        void ReportRequestError(const std::shared_ptr<Device>& d, std::uint64_t revision, std::string message) {
            d->main->PostFromAnyThread([d, revision, message = std::move(message)] {
                if (d->open && !d->closed && d->callbacks.onRepeatingRequestError)
                    d->callbacks.onRepeatingRequestError(revision, message);
            });
        }
        void JNICALL RequestError(JNIEnv* env, jclass, jlong handle, jlong revision, jstring message) {
            if (auto d = Find(handle)) try { ReportRequestError(d, revision, jvm::ToString(env, message)); }
            catch (const std::exception&) {}
        }
        void JNICALL Started(JNIEnv*, jclass, jlong handle, jlong token) {
            if (auto d = Find(handle)) d->main->PostFromAnyThread([d, token = std::uint64_t(token)] {
                if (d->token == token && !d->closed) if (auto callback = std::exchange(d->still.onStarted, {})) callback();
            });
        }
        void Finish(Device& d, std::uint64_t token, std::vector<std::uint8_t> dng, std::vector<std::uint8_t> jpeg, std::string error, int flashState = -1) {
            if (d.closed || d.token != token) return;
            d.token = 0;
            auto still = std::exchange(d.still, {});
            if (!dng.empty() && still.onFlashState) still.onFlashState(media::detail::Camera2FlashState(flashState));
            if (still.onFinished) still.onFinished(std::move(dng), std::move(jpeg), std::move(error));
        }
        void JNICALL Done(JNIEnv* env, jclass, jlong handle, jlong token, jbyteArray dng, jbyteArray jpeg, jstring error, jint flashState) {
            if (auto d = Find(handle); d && d->token == std::uint64_t(token)) try {
                d->main->PostFromAnyThread([d, token, flashState, raw = jvm::ToBytes(env, dng), compressed = jvm::ToBytes(env, jpeg),
                                           why = jvm::ToString(env, error)]() mutable {
                    Finish(*d, std::uint64_t(token), std::move(raw), std::move(compressed), std::move(why), flashState);
                });
            } catch (const std::exception&) {
                d->main->PostFromAnyThread([d, token] { Finish(*d, std::uint64_t(token), {}, {}, "Cannot read the RAW result."); });
            }
        }
        jclass Bridge(JNIEnv* env) {
            static const auto cls = [env] {
                auto type = jvm::FindClass("dev/kiln/KilnCameraRawSession");
                const JNINativeMethod callbacks[]{
                    { "nativeOpened", "(J)V", reinterpret_cast<void*>(&Opened) },
                    { "nativeError", "(JILjava/lang/String;)V", reinterpret_cast<void*>(&Error) },
                    { "nativeFrame", "(JJIIIIIIIIIILjava/lang/String;)V", reinterpret_cast<void*>(&Frame) },
                    { "nativeRequestError", "(JJLjava/lang/String;)V", reinterpret_cast<void*>(&RequestError) },
                    { "nativeStarted", "(JJ)V", reinterpret_cast<void*>(&Started) },
                    { "nativeDone", "(JJ[B[BLjava/lang/String;I)V", reinterpret_cast<void*>(&Done) },
                };
                const auto status = env->RegisterNatives(type.get(), callbacks, std::size(callbacks));
                jvm::Check(env);
                if (status != JNI_OK) throw std::runtime_error("Cannot register RAW camera callbacks");
                return type;
            }();
            return cls.get();
        }
    }

    void ReadAndroidRawFormats(media::CameraInfo& info) {
        try {
            auto* env = jvm::Env();
            static const auto cls = jvm::FindClass("dev/kiln/KilnCameraRawFormats");
            static const auto query = jvm::detail::StaticMethod(env, cls.get(), "query", "(Ljava/lang/String;)[I");
            const auto id = jvm::ToJava(env, info.id);
            const jvm::Local<jintArray> array(static_cast<jintArray>(env->CallStaticObjectMethod(cls.get(), query, id.get())), env);
            jvm::Check(env);
            if (!array) return;
            const auto count = env->GetArrayLength(array.get());
            if (count < 3 || count % 2 == 0) return;
            std::vector<jint> values(std::size_t(count), 0);
            env->GetIntArrayRegion(array.get(), 0, count, values.data());
            jvm::Check(env);
            for (std::size_t i = 1; i + 1 < values.size(); i += 2)
                if (values[i] > 0 && values[i + 1] > 0) info.rawSizes.push_back({ values[i], values[i + 1] });
            info.rawJpegAvailable = values[0] && !info.rawSizes.empty();
        } catch (const std::exception&) {}
    }

    bool IsRawCamera(std::uint64_t handle) { return (handle & kMask) == kRaw; }

    std::uint64_t OpenRawCamera(const std::string& id, media::CameraHost::Callbacks callbacks) {
        auto d = std::make_shared<Device>();
        d->callbacks = std::move(callbacks);
        const auto handle = kRaw | g_Next++;
        try {
            auto* env = jvm::Env();
            const auto cls = Bridge(env);
            static const auto open = jvm::detail::StaticMethod(env, cls, "open", "(JLjava/lang/String;)Ldev/kiln/KilnCameraRawSession;");
            const auto name = jvm::ToJava(env, id);
            {
                std::lock_guard lock(g_Mutex);
                g_Devices.emplace(handle, d);
            }
            const jvm::Local<jobject> peer(env->CallStaticObjectMethod(cls, open, jlong(handle), name.get()), env);
            jvm::Check(env);
            if (peer) {
                d->peer = jvm::Global(peer.get(), env);
                jvm::Check(env);
                return handle;
            }
        } catch (const std::exception&) {}
        CloseRawCamera(handle);
        return 0;
    }

    bool ConfigureRawCamera(std::uint64_t handle, const media::CameraOutputs& outputs, const media::CameraRequest& request) {
        auto d = Find(handle);
        if (!d || !d->open) return false;
        try {
            auto* env = jvm::Env();
            static const auto configure = jvm::detail::Method(env, Bridge(env), "configure", "(Landroid/view/Surface;IIIIIIJF[I)Z");
            auto* window = static_cast<ANativeWindow*>(outputs.preview.nativeWindow);
            const jvm::Local<jobject> preview(window ? ANativeWindow_toSurface(env, window) : nullptr, env);
            if (window && !preview) return false;
            auto packed = PackAndroidCameraRequest(env, request);
            const bool ok = env->CallBooleanMethod(d->peer.get(), configure, preview.get(), outputs.rawSize.width, outputs.rawSize.height,
                outputs.jpegSize.width, outputs.jpegSize.height, outputs.meteringSize.width, outputs.meteringSize.height,
                jlong(request.revision), jfloat(request.zoomRatio), packed.get());
            jvm::Check(env);
            return ok;
        } catch (const std::exception&) { return false; }
    }

    void UpdateRawCamera(std::uint64_t handle, const media::CameraRequest& request, std::optional<media::CameraTrigger> trigger) {
        auto d = Find(handle);
        if (!d || !d->open) return;
        try {
            auto* env = jvm::Env();
            static const auto update = jvm::detail::Method(env, Bridge(env), "update", "(JF[II)Z");
            auto packed = PackAndroidCameraRequest(env, request);
            const auto accepted = env->CallBooleanMethod(d->peer.get(), update, jlong(request.revision), jfloat(request.zoomRatio), packed.get(), trigger ? jint(*trigger) : -1);
            jvm::Check(env);
            if (accepted) return;
        } catch (const std::exception&) {}
        if (!trigger && request.revision) ReportRequestError(d, request.revision, "Cannot queue the RAW repeating request.");
    }

    void CaptureRawCamera(std::uint64_t handle, const media::CameraRequest& request, int quality, int orientation,
                          media::CameraHost::RawCallbacks callbacks) {
        auto d = Find(handle);
        if (!d || !d->open || d->token) {
            if (callbacks.onFinished) callbacks.onFinished({}, {}, "No RAW capture session is available.");
            return;
        }
        const auto token = d->nextShot++;
        d->still = std::move(callbacks);
        d->token = token;
        try {
            auto* env = jvm::Env();
            static const auto capture = jvm::detail::Method(env, Bridge(env), "capture", "(JIIJF[I)Z");
            auto packed = PackAndroidCameraRequest(env, request);
            const auto accepted = env->CallBooleanMethod(d->peer.get(), capture, jlong(token), jint(quality), jint(orientation),
                                                         jlong(request.revision), jfloat(request.zoomRatio), packed.get());
            jvm::Check(env);
            if (accepted) return;
        } catch (const std::exception&) {}
        Finish(*d, token, {}, {}, "Cannot start RAW capture.");
    }

    void CloseRawCamera(std::uint64_t handle) {
        std::shared_ptr<Device> d;
        {
            std::lock_guard lock(g_Mutex);
            auto it = g_Devices.find(handle);
            if (it == g_Devices.end()) return;
            d = std::move(it->second);
            g_Devices.erase(it);
        }
        d->closed = true;
        d->token = 0;
        d->still = {};
        if (d->peer) try {
            auto* env = jvm::Env();
            static const auto close = jvm::detail::Method(env, Bridge(env), "close", "()V");
            env->CallVoidMethod(d->peer.get(), close);
            jvm::Check(env);
        } catch (const std::exception&) {}
    }
}
