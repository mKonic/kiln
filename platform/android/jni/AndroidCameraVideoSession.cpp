#include "AndroidCameraVideoSession.h"
#include "AndroidMedia.h"

#include "AndroidCameraRequest.h"
#include "kiln/media/internal/CameraFlashState.h"
#include "AndroidCameraAnalysis.h"
#include "kiln/jvm/Jvm.h"

#include <android/native_window_jni.h>
#include <bit>
#include <limits>
#include <map>
#include <mutex>

namespace kiln::android {
    namespace {
        constexpr std::uint64_t kDirectVideo = std::uint64_t{1} << 62;
        constexpr std::uint64_t kHandleMask = std::uint64_t{3} << 62;
        struct Device {
            jvm::Global<jobject> java;
            media::CameraHost::Callbacks callbacks;
            rt::Dispatcher* main = nullptr;
            bool open = false, closed = false, regularPreview = false, sensorClock = false, realtimeSensor = false;
            std::mutex analysisMutex;
            std::shared_ptr<AndroidCameraAnalysis> analysis;
            ui::IntSize analysisSize;
            int analysisDepth = 0;
            ui::IntSize jpegSize, encoderSize;
            std::shared_ptr<ANativeWindow> displayWindow;
            std::uint64_t displayGeneration = 0;
            std::uint64_t nextEncoder = 1, encoderToken = 0;
            kiln::Function<void()> encoderFailed;
            kiln::Function<bool(std::int64_t, bool)> encoderStarted;
            std::uint64_t nextJpeg = 1, jpegToken = 0;
            media::CameraHost::StillCallbacks still;
        };
        std::map<std::uint64_t, std::shared_ptr<Device>> g_Devices;
        std::mutex g_Mutex;
        std::uint64_t g_Next = 1;
        // Each Java Surface wrapping an analysis reader keeps that reader alive until all
        // Camera2 sessions using the surface have closed. Its image callback only sees the
        // current reader on the live Device.
        std::map<std::uint64_t, std::shared_ptr<AndroidCameraAnalysis>> g_AnalysisLeases;
        std::uint64_t g_NextAnalysisLease = 1;
        // Main looper only: a processor's Stop must run after its last Camera2 owner releases it.
        std::map<std::uint64_t, std::shared_ptr<void>> g_InputLeases;
        std::uint64_t g_NextInputLease = 1;

        void JNICALL ReleasePreview(JNIEnv*, jclass, jlong lease) {
            if (auto node = g_InputLeases.extract(std::uint64_t(lease)); node) {
                auto owner = std::move(node.mapped());
                // Do not reenter the Camera2 session from Surface retirement via app callbacks.
                rt::Dispatcher::Main().Post([owner = std::move(owner)] {});
            }
        }

        std::shared_ptr<Device> Find(std::uint64_t handle) {
            std::lock_guard lock(g_Mutex);
            const auto i = g_Devices.find(handle);
            return i == g_Devices.end() ? nullptr : i->second;
        }
        void AnalysisAvailable(void* context, AImageReader* reader) {
            if (auto d = Find(std::uint64_t(reinterpret_cast<std::uintptr_t>(context)))) {
                std::lock_guard lock(d->analysisMutex);
                if (d->analysis) d->analysis->OnAvailable(reader);
            }
        }
        void JNICALL ReleaseAnalysis(JNIEnv*, jclass, jlong token) {
            std::shared_ptr<AndroidCameraAnalysis> retired;
            {
                std::lock_guard lock(g_Mutex);
                if (auto it = g_AnalysisLeases.find(std::uint64_t(token)); it != g_AnalysisLeases.end()) {
                    retired = std::move(it->second);
                    g_AnalysisLeases.erase(it);
                }
            }
            // The analyzer worker can finish outside both camera locks.
        }
        void JNICALL AnalysisResult(JNIEnv*, jclass, jlong lease, jlong timestamp, jint flashState) {
            std::shared_ptr<AndroidCameraAnalysis> analysis;
            {
                std::lock_guard lock(g_Mutex);
                if (auto it = g_AnalysisLeases.find(std::uint64_t(lease)); it != g_AnalysisLeases.end()) analysis = it->second;
            }
            if (analysis) analysis->OnCaptureResult(timestamp, media::detail::Camera2FlashState(flashState));
        }
        void JNICALL Opened(JNIEnv*, jclass, jlong handle, jboolean sensorClock, jboolean realtimeSensor) {
            if (auto d = Find(std::bit_cast<std::uint64_t>(handle))) d->main->PostFromAnyThread([d, sensorClock, realtimeSensor] {
                if (d->closed || d->open) return;
                d->open = true;
                d->sensorClock = sensorClock;
                d->realtimeSensor = realtimeSensor;
                if (d->callbacks.onOpened) d->callbacks.onOpened();
            });
        }
        void JNICALL Error(JNIEnv* env, jclass, jlong handle, jint reason, jstring why, jboolean deviceFailure) {
            if (auto d = Find(std::bit_cast<std::uint64_t>(handle))) {
                try {
                    d->main->PostFromAnyThread([d, reason, deviceFailure, message = jvm::ToString(env, why)]() mutable {
                        if (d->closed) return;
                        d->open = false;
                        if (deviceFailure && d->callbacks.onDeviceFailure) d->callbacks.onDeviceFailure(std::move(message));
                        else if (d->callbacks.onError) d->callbacks.onError(media::CameraState::Error(reason), std::move(message));
                    });
                } catch (const std::exception&) {}
            }
        }
        void JNICALL Frame(JNIEnv* env, jclass, jlong handle, jlong revision, jint af, jint ae, jint awb, jint strength, jint requestAe, jint resultAe, jint boost, jint stabilization, jint exposure, jint nightIndicator, jstring physicalCameraId) {
            if (auto d = Find(std::bit_cast<std::uint64_t>(handle))) try { d->main->PostFromAnyThread([d, revision, af, ae, awb, strength, requestAe, resultAe, boost, stabilization, exposure, nightIndicator, physicalId = jvm::ToString(env, physicalCameraId)] {
                if (d->open && !d->closed && d->callbacks.onResult)
                    d->callbacks.onResult({ af, ae, awb, std::uint64_t(revision),
                        exposure == std::numeric_limits<jint>::min() ? std::nullopt : std::optional<int>(exposure),
                        strength, requestAe, resultAe, boost,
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
            if (auto d = Find(std::bit_cast<std::uint64_t>(handle))) try { ReportRequestError(d, revision, jvm::ToString(env, message)); }
            catch (const std::exception&) {}
        }
        void JNICALL JpegStarted(JNIEnv*, jclass, jlong handle, jlong token) {
            if (auto d = Find(std::bit_cast<std::uint64_t>(handle))) d->main->PostFromAnyThread([d, token] {
                if (!d->closed && d->jpegToken == std::uint64_t(token) && d->still.onStarted) d->still.onStarted();
            });
        }
        void JNICALL JpegFinished(JNIEnv* env, jclass, jlong handle, jlong token, jbyteArray data, jstring message, jint flashState) {
            if (auto d = Find(std::bit_cast<std::uint64_t>(handle))) {
                try {
                    auto jpeg = jvm::ToBytes(env, data);
                    auto why = jvm::ToString(env, message);
                    d->main->PostFromAnyThread([d, token, flashState, jpeg = std::move(jpeg), why = std::move(why)]() mutable {
                        if (d->closed || d->jpegToken != std::uint64_t(token)) return;
                        d->jpegToken = 0;
                        auto callbacks = std::exchange(d->still, {});
                        if (!jpeg.empty() && callbacks.onFlashState) callbacks.onFlashState(media::detail::Camera2FlashState(flashState));
                        if (callbacks.onJpeg) callbacks.onJpeg(std::move(jpeg), std::move(why));
                    });
                } catch (const std::exception&) {}
            }
        }
        jboolean JNICALL EncoderStarted(JNIEnv*, jclass, jlong handle, jlong token, jlong timestamp, jboolean realtime) {
            // Capture callbacks and encoder changes share the Android main looper. Don't
            // enqueue the stamp behind unrelated work while the codec drains on its thread.
            auto d = Find(std::bit_cast<std::uint64_t>(handle));
            return d && !d->closed && d->encoderToken == std::uint64_t(token) && d->encoderStarted &&
                d->encoderStarted(timestamp, realtime);
        }
        void JNICALL EncoderFailed(JNIEnv*, jclass, jlong handle, jlong token) {
            if (auto d = Find(std::bit_cast<std::uint64_t>(handle))) d->main->PostFromAnyThread([d, token] {
                if (d->closed || d->encoderToken != std::uint64_t(token)) return;
                d->encoderToken = 0;
                d->encoderStarted = {};
                if (auto failed = std::exchange(d->encoderFailed, {})) failed();
            });
        }
        // SurfaceHolder callbacks run on the UI looper. A retired view must not remove a
        // replacement surface, even if both views were bound to the same camera handle.
        jlong JNICALL HlgSurface(JNIEnv* env, jclass, jlong handle, jlong generation, jobject surface, jint width, jint height,
                                  jint rotation, jboolean processed) {
            auto d = Find(std::bit_cast<std::uint64_t>(handle));
            if (!d || d->closed || (processed ? !d->callbacks.onProcessedDisplayPreview : !d->callbacks.onDisplayPreview)) return 0;
            if (!surface && width < 0) {
                // Generation zero reports a view that never attached. It cannot fail a camera
                // another view is presenting, and neither can a retired view's generation.
                if (std::uint64_t(generation) != (d->displayWindow ? d->displayGeneration : 0)) return 0;
                if (d->callbacks.onError) d->callbacks.onError(media::CameraState::Error::StreamConfig, "The display cannot present HLG10.");
                return 0;
            }
            if (!surface && d->displayGeneration != std::uint64_t(generation)) return 0;
            auto window = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
            if (surface && !window) {
                if (d->callbacks.onError) d->callbacks.onError(media::CameraState::Error::StreamConfig, "The HLG10 preview surface is not usable.");
                return 0;
            }
            const auto token = ++d->displayGeneration;
            auto old = std::move(d->displayWindow);
            if (window) d->displayWindow.reset(window, ANativeWindow_release);
            if (processed) d->callbacks.onProcessedDisplayPreview({ .nativeWindow = window }, {width, height}, rotation, d->displayWindow);
            else d->callbacks.onDisplayPreview({ .nativeWindow = window }, {width, height});
            return window && !d->closed ? jlong(token) : 0;
        }
        jclass Bridge(JNIEnv* env) {
            static const auto type = [env] {
                auto cls = jvm::FindClass("dev/kiln/KilnCameraSurfaceSession");
                const JNINativeMethod methods[] = {
                    { "nativeHlgSurface", "(JJLandroid/view/Surface;IIIZ)J", reinterpret_cast<void*>(&HlgSurface) },
                    { "nativeReleasePreview", "(J)V", reinterpret_cast<void*>(&ReleasePreview) },
                    { "nativeOpened", "(JZZ)V", reinterpret_cast<void*>(&Opened) },
                    { "nativeReleaseAnalysis", "(J)V", reinterpret_cast<void*>(&ReleaseAnalysis) },
                    { "nativeAnalysisResult", "(JJI)V", reinterpret_cast<void*>(&AnalysisResult) },
                    { "nativeJpegStarted", "(JJ)V", reinterpret_cast<void*>(&JpegStarted) },
                    { "nativeEncoderStarted", "(JJJZ)Z", reinterpret_cast<void*>(&EncoderStarted) },
                    { "nativeEncoderFailed", "(JJ)V", reinterpret_cast<void*>(&EncoderFailed) },
                    { "nativeJpegFinished", "(JJ[BLjava/lang/String;I)V", reinterpret_cast<void*>(&JpegFinished) },
                    { "nativeError", "(JILjava/lang/String;Z)V", reinterpret_cast<void*>(&Error) },
                    { "nativeFrame", "(JJIIIIIIIIIILjava/lang/String;)V", reinterpret_cast<void*>(&Frame) },
                    { "nativeRequestError", "(JJLjava/lang/String;)V", reinterpret_cast<void*>(&RequestError) },
                };
                const auto result = env->RegisterNatives(cls.get(), methods, std::size(methods));
                jvm::Check(env);
                if (result != JNI_OK) throw std::runtime_error("Cannot register direct video camera callbacks");
                return cls;
            }();
            return type.get();
        }
    }

    bool IsDirectVideoCamera(std::uint64_t handle) { return (handle & kHandleMask) == kDirectVideo; }
    bool IsDirectVideoCameraOpen(std::uint64_t handle) {
        const auto d = Find(handle);
        return d && d->open && !d->closed;
    }
    bool UsesSensorRecordingClock(std::uint64_t handle) {
        const auto d = Find(handle);
        return d && d->sensorClock;
    }
    bool DirectVideoSensorRealtime(std::uint64_t handle) {
        const auto d = Find(handle);
        return d && d->realtimeSensor;
    }
    static std::uint64_t Open(const std::string& id, ui::IntSize size, media::HighSpeedFrameRate fps, bool withPreview,
                              std::uint64_t hdrProfile, media::CameraHost::Callbacks callbacks, bool regularPreview = false, ui::IntSize analysis = {}, ui::IntSize jpeg = {}, ui::IntSize encoder = {}, bool hlgPreview = false, bool sharedHlg = false, bool zsl = false) {
        auto d = std::make_shared<Device>();
        d->main = &rt::Dispatcher::Main();
        d->callbacks = std::move(callbacks);
        d->regularPreview = regularPreview;
        d->jpegSize = jpeg;
        d->encoderSize = encoder;
        const auto handle = kDirectVideo | g_Next++;
        try {
            auto* env = jvm::Env();
            auto cls = Bridge(env);
            auto name = jvm::ToJava(env, id);
            const auto method = jvm::detail::StaticMethod(env, cls, "open", "(JLjava/lang/String;IIIIZJZIIIIIIZZZ)Ldev/kiln/KilnCameraSurfaceSession;");
            {
                std::lock_guard lock(g_Mutex);
                g_Devices.emplace(handle, d);
            }
            const jvm::Local<jobject> peer(env->CallStaticObjectMethod(cls, method, std::bit_cast<jlong>(handle), name.get(),
                size.width, size.height, fps.minimum, fps.maximum, jboolean(withPreview), std::bit_cast<jlong>(hdrProfile), jboolean(regularPreview), jint(analysis.width), jint(analysis.height), jint(jpeg.width), jint(jpeg.height), jint(encoder.width), jint(encoder.height), jboolean(hlgPreview), jboolean(sharedHlg), jboolean(zsl)), env);
            jvm::Check(env);
            if (peer) {
                d->java = jvm::Global(peer.get(), env);
                jvm::Check(env);
                return handle;
            }
        } catch (const std::exception&) {}
        std::lock_guard lock(g_Mutex);
        g_Devices.erase(handle);
        return 0;
    }
    bool SupportsHlgDisplay() {
        try {
            auto view = CurrentCameraView();
            if (!view) return false;
            auto* env = jvm::Env();
            static const auto type = jvm::FindClass("dev/kiln/KilnCameraHlgView");
            auto method = jvm::detail::StaticMethod(env, type.get(), "supported", "(Landroid/view/View;)Z");
            const bool supported = env->CallStaticBooleanMethod(type.get(), method, view);
            jvm::Check(env);
            return supported;
        } catch (const std::exception&) { return false; }
    }
    std::uint64_t OpenHlgPreview(const std::string& id, ui::IntSize size, const media::HdrVideoSelection* video, bool sharedInput,
                                 media::CameraHost::Callbacks callbacks) {
        if (!SupportsHlgDisplay() || (video && video->camera.id != 2)) return 0;
        const int fps = video ? video->encoder.frameRate : 30;
        return Open(id, video ? video->encoder.size : size, {fps, fps}, true, 2, std::move(callbacks), false, {}, {}, {}, true, sharedInput);
    }
    std::uint64_t OpenHighSpeedCamera(const std::string& id, const media::HighSpeedVideoProfile& profile, bool withPreview,
                                      media::CameraHost::Callbacks callbacks) {
        return Open(id, profile.size, profile.framesPerSecond, withPreview, 0, std::move(callbacks));
    }
    std::uint64_t OpenHdrVideoCamera(const std::string& id, const media::HdrVideoSelection& selection, bool withSdrPreview,
                                     media::CameraHost::Callbacks callbacks) {
        if (selection.camera.id <= 1) return 0;
        const auto& video = selection.encoder;
        return Open(id, video.size, { video.frameRate, video.frameRate }, withSdrPreview, selection.camera.id, std::move(callbacks));
    }
    std::uint64_t OpenRegularPreviewCamera(const std::string& id, ui::IntSize size, const media::CameraOutputs& outputs,
                                          ui::IntSize encoder, media::CameraHost::Callbacks callbacks) {
        return Open(id, size, {30, 30}, true, 0, std::move(callbacks), true, outputs.analysisSize, outputs.jpegSize, encoder, false, false, outputs.zeroShutterLag);
    }
    bool ConfigureDirectVideoCamera(std::uint64_t handle, const media::CameraOutputs& outputs, const media::CameraRequest& request) {
        auto d = Find(handle);
        if (!d || !d->java || d->closed || !d->open) return false;
        if (d->regularPreview && (outputs.secondaryPreview.nativeWindow || outputs.jpegSize != d->jpegSize ||
            outputs.privateAnalysis || outputs.rawSize.width > 0 || !outputs.physicalCameras.Empty())) return false;
        try {
            if (d->regularPreview && (d->analysisSize != outputs.analysisSize || d->analysisDepth != outputs.analysisFifoDepth)) {
                std::shared_ptr<AndroidCameraAnalysis> next;
                if (outputs.analysisSize.width > 0) {
                    next = AndroidCameraAnalysis::Open(outputs.analysisSize, outputs.analysisFifoDepth, false, d->callbacks.onAnalysisFrame,
                        { reinterpret_cast<void*>(std::uintptr_t(handle)), &AnalysisAvailable });
                    if (!next) return false;
                }
                {
                    std::lock_guard lock(d->analysisMutex);
                    d->analysis.swap(next);
                }
                d->analysisSize = outputs.analysisSize;
                d->analysisDepth = outputs.analysisFifoDepth;
            }
            auto* env = jvm::Env();
            const auto method = jvm::detail::Method(env, Bridge(env), "setOutputs", "(Landroid/view/Surface;IIZZJJLandroid/view/Surface;JIIJF[I)Z");
            auto packed = PackAndroidCameraRequest(env, request);
            auto* window = static_cast<ANativeWindow*>(outputs.preview.nativeWindow);
            const jvm::Local<jobject> surface(window ? ANativeWindow_toSurface(env, window) : nullptr, env);
            jvm::Check(env);
            if (window && !surface) return false;
            const jvm::Local<jobject> analysis(d->analysis ? ANativeWindow_toSurface(env, d->analysis->Window()) : nullptr, env);
            jvm::Check(env);
            if (d->analysis && !analysis) return false;
            std::uint64_t lease = 0;
            if (analysis) {
                std::lock_guard lock(g_Mutex);
                lease = g_NextAnalysisLease++;
                g_AnalysisLeases.emplace(lease, d->analysis);
            }
            std::uint64_t previewLease = 0;
            if (surface && outputs.previewLease) {
                previewLease = g_NextInputLease++;
                g_InputLeases.emplace(previewLease, outputs.previewLease);
            }
            // setOutputs consumes both Surface wrappers and leases on every path.
            const bool success = env->CallBooleanMethod(d->java.get(), method, surface.get(),
                jint(outputs.previewSize.width), jint(outputs.previewSize.height), jboolean(outputs.embeddedPreview),
                jboolean(outputs.hlgDisplayMirrored.value_or(false)), jlong(previewLease),
                outputs.meteringSize.width > 0 ? jlong(outputs.meteringProfile) : jlong(0), analysis.get(), jlong(lease), jint(outputs.analysisSize.width), jint(outputs.analysisSize.height),
                jlong(request.revision), jfloat(request.zoomRatio), packed.get());
            jvm::Check(env);
            return success;
        } catch (const std::exception&) { return false; }
    }
    void CaptureRegularCameraJpeg(std::uint64_t handle, const media::CameraRequest& request, int quality, int orientation,
                                  media::CameraHost::StillCallbacks callbacks) {
        auto d = Find(handle);
        if (!d || !d->java || !d->open || d->closed || d->jpegToken || d->jpegSize.width <= 0) {
            if (callbacks.onJpeg) callbacks.onJpeg({}, "The regular camera has no available JPEG stream.");
            return;
        }
        const auto token = d->nextJpeg++;
        d->jpegToken = token;
        d->still = std::move(callbacks);
        try {
            auto* env = jvm::Env();
            auto packed = PackAndroidCameraRequest(env, request);
            const auto method = jvm::detail::Method(env, Bridge(env), "captureJpeg", "(JIIJF[I)Z");
            const bool accepted = env->CallBooleanMethod(d->java.get(), method, jlong(token), jint(quality), jint(orientation),
                jlong(request.revision), jfloat(request.zoomRatio), packed.get());
            jvm::Check(env);
            if (accepted) return;
        } catch (const std::exception&) {}
        d->jpegToken = 0;
        auto done = std::exchange(d->still, {}).onJpeg;
        if (done) done({}, "The regular camera could not queue a JPEG capture.");
    }
    bool SetDirectVideoEncoder(std::uint64_t handle, ui::PlatformSurface output, ui::IntSize size,
                               kiln::Function<void()> failed, SensorVideoSource* source, bool processedTarget,
                               const std::shared_ptr<void>& inputLease, int outputTransform, ui::IntRect sensorCrop) {
        auto d = Find(handle);
        if (!d || !d->java || d->closed || !d->open) return !output.nativeWindow;
        const bool usesProcessor = processedTarget || outputTransform != 0 || !sensorCrop.Empty();
        if (source && ((!d->regularPreview && !usesProcessor) ||
            (source->persistent && (!d->regularPreview || size != d->encoderSize)))) return false;
        if (output.nativeWindow && (d->encoderToken || (d->regularPreview && d->encoderSize.width <= 0))) return false;
        const auto token = output.nativeWindow ? d->nextEncoder++ : 0;
        d->encoderToken = token;
        d->encoderFailed = std::move(failed);
        d->encoderStarted = {};
        if (source) d->encoderStarted = std::move(source->started);
        try {
            auto* env = jvm::Env();
            auto* window = static_cast<ANativeWindow*>(output.nativeWindow);
            const auto method = jvm::detail::Method(env, Bridge(env), "setEncoder", "(Landroid/view/Surface;JJIIZJIIIII)Z");
            const jvm::Local<jobject> surface(window ? ANativeWindow_toSurface(env, window) : nullptr, env);
            jvm::Check(env);
            if (!window || surface) {
                std::uint64_t lease = 0;
                if (surface && inputLease) {
                    lease = g_NextInputLease++;
                    g_InputLeases.emplace(lease, inputLease);
                }
                // Java releases the input on immediate refusal or on the last onClosed.
                const bool success = env->CallBooleanMethod(d->java.get(), method, surface.get(), jlong(token),
                    jlong(source ? source->recording : 0), jint(size.width), jint(size.height), jboolean(processedTarget), jlong(lease),
                    jint(outputTransform), jint(sensorCrop.left), jint(sensorCrop.top), jint(sensorCrop.right), jint(sensorCrop.bottom));
                jvm::Check(env);
                if (success && source && (source->persistent || processedTarget)) {
                    source->released = [peer = d->java, handle, recording = source->recording](std::uint64_t next) {
                        // Camera2 can replace a session on the same device synchronously.
                        if (next == handle) return true;
                        try {
                            auto* e = jvm::Env();
                            auto check = jvm::detail::Method(e, Bridge(e), "encoderReleased", "(J)Z");
                            const bool done = e->CallBooleanMethod(peer.get(), check, jlong(recording));
                            jvm::Check(e);
                            return done;
                        } catch (const std::exception&) { return false; }
                    };
                }
                if (success) return true;
            }
        } catch (const std::exception&) {}
        d->encoderToken = 0;
        d->encoderFailed = {};
        d->encoderStarted = {};
        return false;
    }
    int SetDirectVideoEncoderTransform(std::uint64_t handle, int outputTransform, SensorVideoSource& source) {
        auto d = Find(handle);
        if (!d || !d->java || d->closed || !d->open || !d->encoderToken) return 0;
        try {
            auto* env = jvm::Env();
            const auto method = jvm::detail::Method(env, Bridge(env), "setEncoderTransform", "(JJI)I");
            const auto accepted = env->CallIntMethod(d->java.get(), method, jlong(d->encoderToken), jlong(source.recording), jint(outputTransform));
            jvm::Check(env);
            if (accepted == 2) d->encoderStarted = std::move(source.started);
            return accepted;
        } catch (const std::exception&) { return 0; }
    }

    void UpdateDirectVideoRequest(std::uint64_t handle, const media::CameraRequest& request, std::optional<media::CameraTrigger> trigger) {
        auto d = Find(handle);
        if (!d || !d->java || d->closed || !d->open) return;
        try {
            auto* env = jvm::Env();
            auto packed = PackAndroidCameraRequest(env, request);
            const auto method = jvm::detail::Method(env, Bridge(env), "update", "(JF[II)V");
            env->CallVoidMethod(d->java.get(), method, jlong(request.revision), jfloat(request.zoomRatio), packed.get(), trigger ? jint(*trigger) : -1);
            jvm::Check(env);
        } catch (const std::exception&) {
            if (!trigger && request.revision) ReportRequestError(d, request.revision, "Cannot submit the video repeating request.");
        }
    }
    void CloseDirectVideoCamera(std::uint64_t handle) {
        std::shared_ptr<Device> d;
        {
            std::lock_guard lock(g_Mutex);
            auto i = g_Devices.find(handle);
            if (i == g_Devices.end()) return;
            d = std::move(i->second);
            g_Devices.erase(i);
        }
        d->closed = true;
        std::shared_ptr<AndroidCameraAnalysis> retired;
        {
            std::lock_guard lock(d->analysisMutex);
            retired = std::move(d->analysis);
        }
        if (!d->java) return;
        try {
            auto* env = jvm::Env();
            const auto method = jvm::detail::Method(env, Bridge(env), "close", "()V");
            env->CallVoidMethod(d->java.get(), method);
            jvm::Check(env);
        } catch (const std::exception&) {}
    }
}
