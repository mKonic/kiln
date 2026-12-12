#include "AndroidCameraExtensionSession.h"

#include "kiln/graphics/Exif.h"
#include "kiln/graphics/Image.h"
#include "kiln/jvm/Jvm.h"
#include "kiln/runtime/TaskDispatchers.h"

#include <android/native_window_jni.h>
#include <bit>
#include <limits>
#include <map>
#include <mutex>

namespace kiln::android {
    namespace {
        // The NDK cameras use increasing low handles. The high bit selects the Java host.
        constexpr std::uint64_t kExtension = std::uint64_t{ 1 } << 63;
        using StillCallbacks = media::CameraHost::StillCallbacks;
        struct JpegResult { std::vector<std::uint8_t> bytes; std::string error; };
        struct Device {
            rt::Dispatcher* main = nullptr;
            jvm::Global<jobject> java;
            media::CameraHost::Callbacks callbacks;
            std::uint64_t token = 0;
            StillCallbacks picture;
            std::optional<JpegResult> waitingJpeg;
            bool decodingPostview = false;
            bool closed = false, producerReleased = false;   // dispatcher thread only
            bool realtimeTimestamps = false;
            std::shared_ptr<media::detail::CameraCompositor> compositor;
        };
        std::mutex g_Mutex;
        std::map<std::uint64_t, std::shared_ptr<Device>> g_Devices;
        std::uint64_t g_NextHandle = 1; // dispatcher thread

        std::shared_ptr<Device> Find(std::uint64_t handle) {
            std::lock_guard guard(g_Mutex);
            const auto it = g_Devices.find(handle);
            return it != g_Devices.end() ? it->second : nullptr;
        }

        void JNICALL Opened(JNIEnv*, jclass, jlong handle, jboolean realtimeTimestamps) {
            if (auto d = Find(std::bit_cast<std::uint64_t>(handle)))
                d->main->PostFromAnyThread([d, realtimeTimestamps] {
                    if (d->closed || d->producerReleased) return;
                    d->realtimeTimestamps = realtimeTimestamps;
                    if (d->callbacks.onOpened) d->callbacks.onOpened();
                });
        }
        void JNICALL Released(JNIEnv*, jclass, jlong handle) {
            const auto id = std::bit_cast<std::uint64_t>(handle);
            if (auto d = Find(id)) d->main->PostFromAnyThread([d, id] {
                d->producerReleased = true;
                if (auto processor = std::exchange(d->compositor, {})) processor->Close();
                if (d->closed) {
                    std::lock_guard guard(g_Mutex);
                    g_Devices.erase(id);
                }
            });
        }
        void JNICALL Error(JNIEnv* env, jclass, jlong handle, jint reason, jstring message) {
            if (auto d = Find(std::bit_cast<std::uint64_t>(handle)))
                d->main->PostFromAnyThread([d, reason, text = jvm::ToString(env, message)]() mutable {
                    if (!d->closed && d->callbacks.onError) d->callbacks.onError(media::CameraState::Error(reason), std::move(text));
                });
        }
        void FinishPicture(Device& d, JpegResult jpeg) {
            d.decodingPostview = false;
            d.waitingJpeg.reset();
            std::exchange(d.picture, {}).onJpeg(std::move(jpeg.bytes), std::move(jpeg.error));
        }

        void JNICALL Picture(JNIEnv* env, jclass, jlong handle, jlong token, jbyteArray image, jstring message) {
            if (auto d = Find(std::bit_cast<std::uint64_t>(handle))) {
                JpegResult result{ image ? jvm::ToBytes(env, image) : std::vector<std::uint8_t>{},
                                   message ? jvm::ToString(env, message) : std::string{} };
                d->main->PostFromAnyThread([d, token, result = std::move(result)]() mutable {
                    if (d->closed || std::uint64_t(token) != d->token || !d->picture.onJpeg) return;
                    // Defer only for a provisional frame we've already received, never for
                    // a missing postview. Failure still completes immediately.
                    if (d->decodingPostview && !result.bytes.empty()) d->waitingJpeg = std::move(result);
                    else FinishPicture(*d, std::move(result));
                });
            }
        }

        struct PostviewFrame {
            int width, height, rotation;
            bool yuv;
            std::array<std::vector<std::uint8_t>, 3> planes;
            std::array<jint, 6> strides{};

            gfx::ImageBitmap Decode() const {
                // AImageDecoder applies JPEG EXIF already, including HAL-rotated images.
                if (!yuv) return gfx::ImageBitmap::Decode(planes[0]);
                if (width <= 0 || height <= 0) return {};
                media::ImageFrame frame{ .width = width, .height = height, .planeCount = 3 };
                for (int i = 0; i < 3; ++i) {
                    const auto cols = i == 0 ? width : width / 2 + width % 2;
                    const auto rows = i == 0 ? height : height / 2 + height % 2;
                    const int row = strides[i * 2], pixel = strides[i * 2 + 1];
                    if (row <= 0 || pixel <= 0 || std::uint64_t(rows - 1) * row + std::uint64_t(cols - 1) * pixel >= planes[i].size()) return {};
                    frame.planes[i] = { planes[i].data(), planes[i].size(), row, pixel };
                }
                auto rgba = media::YuvToRgba(frame);
                int w = width, h = height;
                if (rotation) rgba = gfx::ApplyExifOrientation(rgba, w, h, { false, rotation });
                return gfx::ImageBitmap::FromPixels(w, h, rgba, true);
            }
        };

        void JNICALL Postview(JNIEnv* env, jclass, jlong handle, jlong token, jint width, jint height, jint rotation,
                             jobjectArray planes, jintArray strides) {
            auto d = Find(std::bit_cast<std::uint64_t>(handle));
            if (!d || !planes) return;
            try {
                PostviewFrame frame{ width, height, rotation, strides != nullptr };
                const auto count = env->GetArrayLength(planes);
                if (count != (frame.yuv ? 3 : 1)) return;
                if (frame.yuv) {
                    if (env->GetArrayLength(strides) != 6) return;
                    env->GetIntArrayRegion(strides, 0, 6, frame.strides.data());
                    jvm::Check(env);
                }
                for (jsize i = 0; i < count; ++i) {
                    jvm::Local<jbyteArray> bytes(static_cast<jbyteArray>(env->GetObjectArrayElement(planes, i)), env);
                    jvm::Check(env);
                    if (!bytes) return;
                    frame.planes[i] = jvm::ToBytes(env, bytes.get());
                }
                d->main->PostFromAnyThread([d, token, frame = std::move(frame)]() mutable {
                    if (d->closed || std::uint64_t(token) != d->token || !d->picture.onPostview || d->decodingPostview) return;
                    d->decodingPostview = true;
                    rt::TaskDispatchers::Platform().Default().Execute([d, token, frame = std::move(frame)] {
                        gfx::ImageBitmap bitmap;
                        try { bitmap = frame.Decode(); } catch (const std::exception&) {}
                        d->main->PostFromAnyThread([d, token, bitmap = std::move(bitmap)] {
                            if (d->closed || std::uint64_t(token) != d->token || !d->picture.onJpeg) return;
                            d->decodingPostview = false;
                            if (auto view = std::exchange(d->picture.onPostview, {}); view && bitmap) view(bitmap);
                            if (!d->closed && std::uint64_t(token) == d->token && d->waitingJpeg)
                                FinishPicture(*d, std::move(*d->waitingJpeg));
                        });
                    });
                });
            } catch (const std::exception&) {} // Malformed or unavailable postview is optional.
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

        void PostRequestError(std::shared_ptr<Device> d, std::uint64_t revision, std::string message) {
            auto* main = d->main;
            main->PostFromAnyThread([d = std::move(d), revision, message = std::move(message)]() mutable {
                if (!d->closed && d->callbacks.onExtensionRequestError) d->callbacks.onExtensionRequestError(revision, std::move(message));
            });
        }

        void JNICALL Frame(JNIEnv*, jclass, jlong handle, jlong revision, jint af, jint ae, jint awb, jint ev) {
            if (auto d = Find(std::bit_cast<std::uint64_t>(handle))) {
                const media::CameraFrameResult frame{
                    .afState = af, .aeState = ae, .awbState = awb, .requestRevision = std::bit_cast<std::uint64_t>(revision),
                    .exposureCompensation = ev != std::numeric_limits<jint>::min() ? std::optional<int>(ev) : std::nullopt,
                };
                d->main->PostFromAnyThread([d, frame] { if (!d->closed && d->callbacks.onResult) d->callbacks.onResult(frame); });
            }
        }

        void JNICALL RequestError(JNIEnv* env, jclass, jlong handle, jlong revision, jstring message) {
            if (auto d = Find(std::bit_cast<std::uint64_t>(handle)))
                PostRequestError(std::move(d), std::bit_cast<std::uint64_t>(revision), jvm::ToString(env, message));
        }

        void JNICALL RequestAccepted(JNIEnv*, jclass, jlong handle, jlong revision) {
            if (auto d = Find(std::bit_cast<std::uint64_t>(handle)))
                d->main->PostFromAnyThread([d, revision] {
                    if (!d->closed && d->callbacks.onExtensionRequestAccepted)
                        d->callbacks.onExtensionRequestAccepted(std::bit_cast<std::uint64_t>(revision));
                });
        }

        jvm::Local<jintArray> PackRequest(JNIEnv* env, const media::CameraRequest& request) {
            const int flags = (request.torch ? 1 : 0) | (request.aeLock ? 2 : 0) | (request.awbLock ? 4 : 0) | (request.cropRegion ? 8 : 0);
            const auto crop = request.cropRegion.value_or(ui::IntRect{});
            std::vector<jint> values{ flags, request.afMode, request.aeMode, request.aeCompensation,
                crop.left, crop.top, crop.right, crop.bottom };
            for (const auto* regions : { &request.afRegions, &request.aeRegions, &request.awbRegions }) {
                values.push_back(*regions ? jint((*regions)->size()) : -1);
                if (*regions) for (const auto& region : **regions)
                    values.insert(values.end(), { region.rect.left, region.rect.top, region.rect.right, region.rect.bottom, region.weight });
            }
            const auto count = jsize(values.size());
            jvm::Local<jintArray> data(env->NewIntArray(count), env);
            jvm::Check(env);
            if (data) env->SetIntArrayRegion(data.get(), 0, count, values.data());
            jvm::Check(env);
            return data;
        }

        jclass Bridge(JNIEnv* env) {
            static const auto type = [env] {
                auto cls = jvm::FindClass("dev/kiln/KilnCameraExtensionSession");
                const JNINativeMethod callbacks[] = {
                    { "nativeOpened", "(JZ)V", reinterpret_cast<void*>(&Opened) },
                    { "nativeReleased", "(J)V", reinterpret_cast<void*>(&Released) },
                    { "nativeError", "(JILjava/lang/String;)V", reinterpret_cast<void*>(&Error) },
                    { "nativePicture", "(JJ[BLjava/lang/String;)V", reinterpret_cast<void*>(&Picture) },
                    { "nativeCaptureEvent", "(JJI)V", reinterpret_cast<void*>(&CaptureEvent) },
                    { "nativePostview", "(JJIII[[B[I)V", reinterpret_cast<void*>(&Postview) },
                    { "nativeExtensionResult", "(JII)V", reinterpret_cast<void*>(&ExtensionResult) },
                    { "nativeFrame", "(JJIIII)V", reinterpret_cast<void*>(&Frame) },
                    { "nativeRequestError", "(JJLjava/lang/String;)V", reinterpret_cast<void*>(&RequestError) },
                    { "nativeRequestAccepted", "(JJ)V", reinterpret_cast<void*>(&RequestAccepted) },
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

    bool ConfigureExtensionCamera(std::uint64_t handle, const media::CameraOutputs& outputs, const media::CameraRequest& request) {
        const auto d = Find(handle);
        if (!d || !d->java || d->closed || d->producerReleased) return false;
        if (outputs.streamSharing) d->compositor = outputs.streamSharing;
        try {
            auto* env = jvm::Env();
            const auto configure = jvm::detail::Method(env, Bridge(env), "configure", "(Landroid/view/Surface;IIIZJF[I)Z");
            auto data = PackRequest(env, request);
            if (!data) return false;
            auto* window = static_cast<ANativeWindow*>(outputs.preview.nativeWindow);
            jvm::Local<jobject> preview(window ? ANativeWindow_toSurface(env, window) : nullptr, env);
            jvm::Check(env);
            if (window && !preview) return false;
            const bool result = env->CallBooleanMethod(d->java.get(), configure, preview.get(), outputs.jpegSize.width,
                outputs.jpegSize.height, jint(outputs.stillBufferFormat), jboolean(outputs.postviewEnabled),
                std::bit_cast<jlong>(request.revision), jfloat(request.zoomRatio), data.get());
            jvm::Check(env);
            return result;
        } catch (const std::exception&) { return false; }
    }

    namespace {
        void SubmitRequest(std::uint64_t handle, const media::CameraRequest& request, std::optional<media::CameraTrigger> trigger) {
            auto d = Find(handle);
            if (!d || !d->java) return;
            try {
                auto* env = jvm::Env();
                auto* cls = Bridge(env);
                auto data = PackRequest(env, request);
                if (data) {
                    const auto revision = std::bit_cast<jlong>(request.revision);
                    const auto zoom = jfloat(request.zoomRatio);
                    const bool queued = trigger
                        ? env->CallBooleanMethod(d->java.get(), jvm::detail::Method(env, cls, "trigger", "(JF[II)Z"), revision, zoom, data.get(), jint(*trigger))
                        : env->CallBooleanMethod(d->java.get(), jvm::detail::Method(env, cls, "updateRequest", "(JF[I)Z"), revision, zoom, data.get());
                    jvm::Check(env);
                    if (queued) return;
                }
            } catch (const std::exception&) {}
            PostRequestError(std::move(d), request.revision, "Cannot queue the extension control request.");
        }
    }

    void UpdateExtensionRequest(std::uint64_t handle, const media::CameraRequest& request) { SubmitRequest(handle, request, std::nullopt); }
    void TriggerExtensionRequest(std::uint64_t handle, const media::CameraRequest& request, media::CameraTrigger trigger) { SubmitRequest(handle, request, trigger); }

    void CaptureExtensionCamera(std::uint64_t handle, const media::CameraRequest& request, int quality, int orientation, StillCallbacks callbacks) {
        const auto d = Find(handle);
        if (!d || !d->java || d->picture.onJpeg) {
            if (callbacks.onJpeg) callbacks.onJpeg({}, "The extension has no ready JPEG output.");
            return;
        }
        const jint flags = (callbacks.onStarted ? 1 : 0) | (callbacks.onProgress ? 2 : 0) | (callbacks.onPostview ? 4 : 0);
        d->picture = std::move(callbacks);
        try {
            auto* env = jvm::Env();
            const auto capture = jvm::detail::Method(env, Bridge(env), "capture", "(JIIIJF[I)Z");
            auto data = PackRequest(env, request);
            if (data) {
                const bool result = env->CallBooleanMethod(d->java.get(), capture, std::bit_cast<jlong>(++d->token), quality, orientation,
                    flags, std::bit_cast<jlong>(request.revision), jfloat(request.zoomRatio), data.get());
                jvm::Check(env);
                if (result) return;
            }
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

    std::optional<bool> ExtensionRecordingRealtime(std::uint64_t handle, const media::detail::CameraCompositor* processor) {
        const auto d = Find(handle);
        if (!processor || !d || d->closed || d->producerReleased || d->compositor.get() != processor) return {};
        return d->realtimeTimestamps;
    }

    void CloseExtensionCamera(std::uint64_t handle) {
        auto d = Find(handle);
        if (!d || std::exchange(d->closed, true)) return;
        // With StreamSharing, keep the input alive until Java confirms the device and
        // session no longer own it. All other callbacks see the tombstone immediately.
        if (!d->compositor || d->producerReleased) {
            std::lock_guard guard(g_Mutex);
            g_Devices.erase(handle);
        }
        d->waitingJpeg.reset();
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
