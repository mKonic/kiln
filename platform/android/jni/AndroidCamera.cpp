// media::CameraHost on Android: the NDK's camera2 (ACameraManager). A camera's capture session has
// the preview's window and a JPEG image reader; the repeating request carries the zoom, torch, 3A
// modes, regions and locks; triggers and still captures are single requests with the same
// settings. Callbacks come on camera2's threads and find their camera by handle, so a closed
// camera's late callbacks find nothing.
#include "AndroidMedia.h"
#include "kiln/PlatformPart.h"
#include "AndroidCameraAnalysis.h"
#include "AndroidCameraCompositor.h"
#include "AndroidCameraExtensionSession.h"
#include "AndroidCameraRawSession.h"
#include "AndroidCameraVideoSession.h"
#include "AndroidRecordingOutput.h"

#include "kiln/jvm/Jvm.h"
#include "kiln/media/Camera.h"
#include "kiln/media/CameraSessionQuery.h"
#include "kiln/media/internal/AudioEncoderDelay.h"
#include "kiln/media/internal/AudioProcessingPipeline.h"
#include "kiln/media/internal/RecordingAudioClock.h"
#include "kiln/media/internal/RecordingAudioQueue.h"
#include "kiln/media/internal/RecordingCodecInput.h"
#include "kiln/media/internal/RecordingFrameMatch.h"
#include "kiln/media/internal/RecordingLimits.h"
#include "kiln/media/internal/CameraAnalysisTransform.h"
#include "kiln/media/internal/RecordingPresentationTime.h"
#include "kiln/media/internal/RecordingTimebase.h"
#include "kiln/media/internal/StillImageMatch.h"
#include "kiln/media/internal/CameraFlashState.h"
#include "kiln/media/stream/StreamUtil.h"
#include "kiln/lifecycle/ProcessLifecycleOwner.h"
#include "kiln/runtime/Task.h"

#include <aaudio/AAudio.h>
#include <android/api-level.h>
#include <android/bitmap.h>
#include <android/data_space.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <camera/NdkCameraDevice.h>
#include <camera/NdkCameraManager.h>
#include <camera/NdkCameraMetadata.h>
#include <media/NdkImage.h>
#include <media/NdkImageReader.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaMuxer.h>

#include <atomic>
#include <cerrno>
#include <cmath>
#include <ctime>
#include <fcntl.h>
#include <strings.h>
#include <sys/statvfs.h>
#include <sys/system_properties.h>
#include <thread>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstring>
#include <deque>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>

namespace kiln::android {

    namespace {
        ACameraManager* Manager() {
            static ACameraManager* m = ACameraManager_create();
            return m;
        }

        struct CameraCensus;
        std::mutex g_CensusMutex;
        std::map<std::uintptr_t, std::weak_ptr<CameraCensus>> g_Censuses;
        std::uintptr_t g_NextCensus = 1;

        struct CameraCensus : std::enable_shared_from_this<CameraCensus> {
            rt::Dispatcher* main;
            kiln::Function<void(std::vector<std::string>)> report;
            ACameraManager_AvailabilityCallbacks callbacks{};
            std::atomic<bool> queued = false;
            bool registered = false;

            CameraCensus(rt::Dispatcher& dispatcher, decltype(report) callback)
                : main(&dispatcher), report(std::move(callback)) { }
            void Stop() {
                {
                    std::lock_guard lock(g_CensusMutex);
                    g_Censuses.erase(reinterpret_cast<std::uintptr_t>(callbacks.context));
                }
                if (registered) ACameraManager_unregisterAvailabilityCallback(Manager(), &callbacks);
            }

            void Refresh() {
                if (queued.exchange(true)) return;
                main->PostFromAnyThread([weak = weak_from_this()] {
                    const auto self = weak.lock();
                    if (!self) return;
                    self->queued = false;
                    ACameraIdList* ids = nullptr;
                    if (ACameraManager_getCameraIdList(Manager(), &ids) != ACAMERA_OK || !ids) return;
                    std::unique_ptr<ACameraIdList, decltype(&ACameraManager_deleteCameraIdList)> owner(ids, ACameraManager_deleteCameraIdList);
                    std::vector<std::string> present;
                    for (int i = 0; i < ids->numCameras; ++i) if (ids->cameraIds[i]) present.emplace_back(ids->cameraIds[i]);
                    self->report(std::move(present));
                });
            }

            static void Invalidate(void* context, const char*) {
                std::shared_ptr<CameraCensus> self;
                {
                    std::lock_guard lock(g_CensusMutex);
                    const auto it = g_Censuses.find(reinterpret_cast<std::uintptr_t>(context));
                    if (it != g_Censuses.end()) self = it->second.lock();
                }
                if (self) self->Refresh(); // Busy devices invalidate the census, but are not removed from it.
            }
        };

        std::shared_ptr<void> ObserveCameraIds(kiln::Function<void(std::vector<std::string>)> report) {
            struct Lease {
                explicit Lease(std::shared_ptr<CameraCensus> cameraCensus) : state(std::move(cameraCensus)) { }
                ~Lease() { state->Stop(); } // Unregister on the subscriber's dispatcher, never inside the NDK callback.
                std::shared_ptr<CameraCensus> state;
            };
            auto state = std::make_shared<CameraCensus>(rt::Dispatcher::Main(), std::move(report));
            const auto lease = std::make_shared<Lease>(state);
            {
                std::lock_guard lock(g_CensusMutex);
                const auto id = g_NextCensus++;
                state->callbacks = {reinterpret_cast<void*>(id), CameraCensus::Invalidate, CameraCensus::Invalidate};
                g_Censuses.emplace(id, state);
            }
            state->registered = ACameraManager_registerAvailabilityCallback(Manager(), &state->callbacks) == ACAMERA_OK;
            if (!state->registered) return {};
            state->Refresh(); // An empty initial census need not trigger an availability callback.
            return lease;
        }

        using Done = kiln::Function<void(std::vector<std::uint8_t>, std::string)>;

        std::int64_t ClockNs(clockid_t clock) {
            timespec t{};
            clock_gettime(clock, &t);
            return std::int64_t(t.tv_sec) * 1'000'000'000 + t.tv_nsec;
        }
        std::int64_t ClockUs(clockid_t clock) { return ClockNs(clock) / 1000; }
        // Uptime and elapsed realtime together: the closest of three tries.
        media::detail::RecordingTimebase::Clock SystemClocks() {
            media::detail::RecordingTimebase::Clock best;
            std::int64_t bestGap = std::numeric_limits<std::int64_t>::max();
            for (int i = 0; i < 3; ++i) {
                const auto before = ClockUs(CLOCK_MONOTONIC), realtime = ClockUs(CLOCK_BOOTTIME), after = ClockUs(CLOCK_MONOTONIC);
                if (after - before < bestGap) {
                    bestGap = after - before;
                    best = { before + (after - before) / 2, realtime };
                }
            }
            return best;
        }
        // CameraUseInconsistentTimebaseQuirk: cameras whose frames use another clock than they say.
        bool InconsistentCameraTimebase() {
            static const bool inconsistent = [] {
                char brand[PROP_VALUE_MAX]{}, model[PROP_VALUE_MAX]{}, hardware[PROP_VALUE_MAX]{}, soc[PROP_VALUE_MAX]{};
                __system_property_get("ro.product.brand", brand);
                __system_property_get("ro.product.model", model);
                __system_property_get("ro.hardware", hardware);
                __system_property_get("ro.soc.model", soc);
                const auto any = [](const char* value, std::initializer_list<const char*> names) {
                    return std::ranges::any_of(names, [&](const char* name) { return !strcasecmp(value, name); });
                };
                return (android_get_device_api_level() >= 31 && any(soc, { "sm4350", "sm6375", "sm7325" })) ||
                       (!strcasecmp(brand, "samsung") && any(hardware, { "samsungexynos7570", "samsungexynos7870", "qcom" })) ||
                       any(model, { "m2007j20cg", "m2007j20ct" });
            }();
            return inconsistent;
        }

        // CameraHalNotSetDataSpaceQuirk: these cameras leave a UHD recording's data space unset, and
        // the encoder then calls SDR video BT.2020.
        bool UhdNeedsItsDataSpace(ui::IntSize size) {
            static const bool device = [] {
                char manufacturer[PROP_VALUE_MAX]{}, brand[PROP_VALUE_MAX]{}, model[PROP_VALUE_MAX]{};
                __system_property_get("ro.product.manufacturer", manufacturer);
                __system_property_get("ro.product.brand", brand);
                __system_property_get("ro.product.model", model);
                const auto is = [](const char* value, const char* name) { return !strcasecmp(value, name); };
                return (is(brand, "motorola") && is(model, "motorola edge 30")) ||
                       ((is(manufacturer, "xiaomi") || is(brand, "xiaomi") || is(brand, "redmi") || is(brand, "poco")) &&
                        (is(model, "redmi note 8") || is(model, "m2101k7ag") || is(model, "m2102j20sg")));
            }();
            return device && (size.width >= 3840 || size.height >= 3840 || std::int64_t(size.width) * size.height >= 3840LL * 1634);
        }

        struct RecordingSourceStamp {
            // The first capture result from the new session identifies its timestamp domain.
            // Session identity is guarded by g_Mutex, and sensorUs publishes the other values.
            ACameraCaptureSession* session = nullptr;
            bool realtime = false;
            std::int64_t recordingUs = 0;
            std::atomic<std::int64_t> sensorUs{ -1 };
        };

        const jvm::Global<jclass>& JpegRClass() {
            static const auto cls = jvm::FindClass("dev/kiln/KilnCameraJpegR");
            return cls;
        }

        std::vector<ui::IntSize> JpegRSizes(const std::string& id) {
            // CameraX's pinned BackportedFixManager uses this AOSP bit set; alias 5 is KI_398591036.
            static const bool backportedFix = [] {
                bool fixed = false;
                if (const auto* property = __system_property_find("ro.build.backported_fixes.alias_bitset.long_list")) {
                    __system_property_read_callback(property, [](void* cookie, const char*, const char* value, std::uint32_t) {
                        const auto word = std::string_view(value).substr(0, std::string_view(value).find(','));
                        std::int64_t bits = 0;
                        const auto end = word.data() + word.size();
                        const auto result = std::from_chars(word.data(), end, bits);
                        *static_cast<bool*>(cookie) = result.ec == std::errc{} && result.ptr == end && (bits & (1 << 5));
                    }, &fixed);
                }
                return fixed;
            }();
            try {
                auto* env = jvm::Env();
                const auto cls = JpegRClass().get();
                static const auto query = jvm::detail::StaticMethod(env, cls, "sizes", "(Ljava/lang/String;Z)[I");
                const auto camera = jvm::ToJava(env, id);
                jvm::Local<jintArray> result(static_cast<jintArray>(env->CallStaticObjectMethod(cls, query, camera.get(), jboolean(backportedFix))), env);
                jvm::Check(env);
                if (!result) return {};
                const auto length = env->GetArrayLength(result.get());
                std::vector<jint> sizes(static_cast<std::size_t>(length));
                if (length > 0) env->GetIntArrayRegion(result.get(), 0, length, sizes.data());
                jvm::Check(env);
                std::vector<ui::IntSize> out;
                for (std::size_t i = 0; i + 1 < sizes.size(); i += 2)
                    if (sizes[i] > 0 && sizes[i + 1] > 0) out.push_back({ sizes[i], sizes[i + 1] });
                return out;
            } catch (const std::exception&) { return {}; }
        }

        struct JpegRReader {
            jvm::Global<jobject> peer;
            ANativeWindow* window = nullptr;

            ~JpegRReader() {
                if (window) ANativeWindow_release(window);
                if (!peer) return;
                try {
                    auto* env = jvm::Env();
                    static const auto close = jvm::detail::Method(env, JpegRClass().get(), "close", "()V");
                    env->CallVoidMethod(peer.get(), close);
                    jvm::Check(env);
                } catch (const std::exception&) {}
            }
        };

        struct Device {
            std::uint64_t handle = 0;
            ACameraDevice* device = nullptr;
            ACameraCaptureSession* session = nullptr;
            ACaptureSessionOutputContainer* outputs = nullptr;
            struct PreviewOutput {
                ACaptureSessionOutput* output = nullptr;
                ACameraOutputTarget* target = nullptr;
                ANativeWindow* window = nullptr;
            };
            std::array<PreviewOutput, 2> previews;
            ACaptureSessionOutput* jpegOutput = nullptr;
            ACameraOutputTarget* jpegTarget = nullptr;
            ACaptureRequest* repeating = nullptr;
            AImageReader* reader = nullptr;
            std::unique_ptr<JpegRReader> jpegRReader;
            ANativeWindow* readerWindow = nullptr;   // owned by reader or jpegRReader
            std::unique_ptr<AndroidCameraAnalysis> analysis;
            ACaptureSessionOutput* analysisOutput = nullptr;
            ACameraOutputTarget* analysisTarget = nullptr;
            // A recording's encoder surface, while it records.
            ANativeWindow* recordWindow = nullptr;
            std::shared_ptr<void> recordingLease; // owns the processor and codec sink together
            ACaptureSessionOutput* recordOutput = nullptr;
            ACameraOutputTarget* recordTarget = nullptr;
            std::shared_ptr<RecordingSourceStamp> recordingStamp;   // g_Mutex, only for rebinding video
            media::CameraOutputs lastOutputs;
            bool realtimeTimestamps = false;         // SENSOR_INFO_TIMESTAMP_SOURCE: CLOCK_BOOTTIME
            std::atomic<bool> lost{ false };          // disconnected or failed: no more sessions
            media::CameraRequest settings;
            media::CameraHost::Callbacks callbacks;
            struct Still {
                media::CameraHost::StillCallbacks callbacks;
                media::detail::StillImageMatch match;
                media::FlashState flashState = media::FlashState::Unknown;
                int sequence = -1;
                std::int64_t startTimestamp = 0;
            };
            // One in-flight request per core Camera. State is main-thread confined;
            // the reader snapshots the token before acquiring an image across a rebind.
            std::optional<Still> still;
            std::atomic<std::uintptr_t> stillToken{ 0 };
            std::uintptr_t nextStillToken = 1;
            rt::Dispatcher* main = nullptr;
            ACameraDevice_StateCallbacks deviceCallbacks{};
            ACameraCaptureSession_stateCallbacks sessionCallbacks{};
            ACameraCaptureSession_captureCallbacks resultCallbacks{};
            ACameraCaptureSession_captureCallbacks stillCallbacks{};
            // Held by the image readers' callbacks while they read an image; Close takes it to
            // mark the device closed before the readers go.
            std::mutex readerMutex;
            struct AnalysisSource {
                ACameraCaptureSession* session = nullptr;
                std::string physicalId;
            } analysisSource; // readerMutex
            bool closed = false;

            Done RetireStill() {
                if (!still) return {};
                stillToken = 0;
                auto done = std::move(still->callbacks.onJpeg);
                still.reset();
                return done;
            }

            void CloseSession() {
                {
                    std::lock_guard lock(readerMutex);
                    analysisSource = {};
                }
                if (auto done = RetireStill()) main->Post([done = std::move(done)]() mutable {
                    done({}, "the capture session was replaced");
                });
                if (session) {
                    ACameraCaptureSession_stopRepeating(session);
                    ACameraCaptureSession_close(session);
                    session = nullptr;
                }
                if (repeating) ACaptureRequest_free(std::exchange(repeating, nullptr));
                for (auto& preview : previews) if (preview.target) ACameraOutputTarget_free(std::exchange(preview.target, nullptr));
                if (analysisTarget) ACameraOutputTarget_free(std::exchange(analysisTarget, nullptr));
                if (recordTarget) ACameraOutputTarget_free(std::exchange(recordTarget, nullptr));
                if (jpegTarget) ACameraOutputTarget_free(std::exchange(jpegTarget, nullptr));
                if (outputs) {
                    for (auto& preview : previews) if (preview.output) ACaptureSessionOutputContainer_remove(outputs, preview.output);
                    if (jpegOutput) ACaptureSessionOutputContainer_remove(outputs, jpegOutput);
                    if (analysisOutput) ACaptureSessionOutputContainer_remove(outputs, analysisOutput);
                    if (recordOutput) ACaptureSessionOutputContainer_remove(outputs, recordOutput);
                    ACaptureSessionOutputContainer_free(std::exchange(outputs, nullptr));
                }
                for (auto& preview : previews) {
                    if (preview.output) ACaptureSessionOutput_free(std::exchange(preview.output, nullptr));
                    if (preview.window) ANativeWindow_release(std::exchange(preview.window, nullptr));
                }
                if (jpegOutput) ACaptureSessionOutput_free(std::exchange(jpegOutput, nullptr));
                if (analysisOutput) ACaptureSessionOutput_free(std::exchange(analysisOutput, nullptr));
                if (recordOutput) ACaptureSessionOutput_free(std::exchange(recordOutput, nullptr));
            }
            // On the main thread (Close): the session, the device, then the readers. A callback
            // may still hold the Device (plain data then), never its camera2 objects.
            void Shutdown() {
                {
                    std::lock_guard lock(readerMutex);
                    closed = true;
                }
                CloseSession();
                if (device) ACameraDevice_close(std::exchange(device, nullptr));
                if (reader) AImageReader_delete(std::exchange(reader, nullptr));
                jpegRReader.reset();
                readerWindow = nullptr;
                analysis.reset();
            }
        };

        std::mutex g_Mutex;
        std::map<std::uint64_t, std::shared_ptr<Device>> g_Devices;
        std::uint64_t g_Next = 1;

        std::shared_ptr<Device> Find(void* context) {
            std::lock_guard lock(g_Mutex);
            auto it = g_Devices.find(reinterpret_cast<std::uintptr_t>(context));
            return it == g_Devices.end() ? nullptr : it->second;
        }
        std::shared_ptr<Device> Find(std::uint64_t handle) { return Find(reinterpret_cast<void*>(std::uintptr_t(handle))); }
        void* Context(std::uint64_t handle) { return reinterpret_cast<void*>(std::uintptr_t(handle)); }

        struct SessionLease {
            rt::Dispatcher* main;
            std::shared_ptr<void> preview;
            std::shared_ptr<void> encoder;
            std::shared_ptr<void> concurrent;
        };
        std::map<std::uintptr_t, SessionLease> g_SessionLeases;
        std::uintptr_t g_NextSessionLease = 1;

        void* RetainSessionInputs(rt::Dispatcher* main, const std::shared_ptr<void>& preview,
                                  const std::shared_ptr<void>& encoder, const std::shared_ptr<void>& concurrent) {
            if (!preview && !encoder && !concurrent) return nullptr;
            std::lock_guard lock(g_Mutex);
            const auto token = g_NextSessionLease++;
            g_SessionLeases.emplace(token, SessionLease{main, preview, encoder, concurrent});
            return reinterpret_cast<void*>(token);
        }
        void ReleaseSessionInputs(void* context, ACameraCaptureSession*) {
            if (!context) return;
            decltype(g_SessionLeases)::node_type lease;
            {
                std::lock_guard lock(g_Mutex);
                lease = g_SessionLeases.extract(reinterpret_cast<std::uintptr_t>(context));
            }
            // The session's onClosed may run after the Device was removed from g_Devices.
            // Do not run app Stop() in an NDK callback, under the registry lock, or until
            // the last Camera2 session using this input releases it.
            if (lease) {
                auto inputs = std::move(lease.mapped());
                inputs.main->PostFromAnyThread([preview = std::move(inputs.preview), encoder = std::move(inputs.encoder),
                                                concurrent = std::move(inputs.concurrent)] {});
            }
        }

        media::CameraState::Error StateError(camera_status_t s) {
            switch (s) {
                case ACAMERA_ERROR_CAMERA_DISCONNECTED:
                case ACAMERA_ERROR_CAMERA_IN_USE: return media::CameraState::Error::CameraInUse;
                case ACAMERA_ERROR_MAX_CAMERA_IN_USE: return media::CameraState::Error::MaxCamerasInUse;
                case ACAMERA_ERROR_CAMERA_DISABLED: return media::CameraState::Error::CameraDisabled;
                default: return media::CameraState::Error::CameraFatal;
            }
        }
        const char* StatusText(camera_status_t s) {
            switch (s) {
                case ACAMERA_ERROR_PERMISSION_DENIED: return "android.permission.CAMERA is not granted";
                case ACAMERA_ERROR_CAMERA_IN_USE: return "the camera is in use";
                case ACAMERA_ERROR_MAX_CAMERA_IN_USE: return "too many cameras are open";
                case ACAMERA_ERROR_CAMERA_DISABLED: return "the camera is disabled";
                case ACAMERA_ERROR_CAMERA_DISCONNECTED: return "the camera was disconnected";
                default: return "the camera failed";
            }
        }
        void ReportError(const std::shared_ptr<Device>& d, media::CameraState::Error e, std::string message, bool deviceFailure = false) {
            if (e != media::CameraState::Error::OtherRecoverable && e != media::CameraState::Error::StreamConfig) d->lost = true;
            __android_log_print(ANDROID_LOG_ERROR, "kiln", "camera: %s", message.c_str());
            if (!d->main) return;
            if (deviceFailure && d->callbacks.onDeviceFailure) {
                d->main->PostFromAnyThread([f = d->callbacks.onDeviceFailure, message = std::move(message)]() mutable { f(std::move(message)); });
            } else if (d->callbacks.onError) d->main->PostFromAnyThread([f = d->callbacks.onError, e, message = std::move(message)]() mutable {
                f(e, std::move(message));
            });
        }

        template <typename Info>
        void ReadStreamInfo(const ACameraMetadata* meta, Info& info) {
            ACameraMetadata_const_entry e{};
            auto get = [&](std::uint32_t tag) { return ACameraMetadata_getConstEntry(meta, tag, &e) == ACAMERA_OK && e.count > 0; };
            if (get(ACAMERA_LENS_FACING))
                info.facing = e.data.u8[0] == ACAMERA_LENS_FACING_FRONT ? media::LensFacing::Front
                            : e.data.u8[0] == ACAMERA_LENS_FACING_BACK ? media::LensFacing::Back : media::LensFacing::External;
            if (get(ACAMERA_SENSOR_ORIENTATION)) info.sensorOrientation = e.data.i32[0];
            if (get(ACAMERA_SENSOR_INFO_ACTIVE_ARRAY_SIZE) && e.count >= 4 && e.data.i32[2] > 0 && e.data.i32[3] > 0) {
                const auto right = std::int64_t(e.data.i32[0]) + e.data.i32[2];
                const auto bottom = std::int64_t(e.data.i32[1]) + e.data.i32[3];
                if (right <= std::numeric_limits<int>::max() && bottom <= std::numeric_limits<int>::max())
                    info.activeArray = { e.data.i32[0], e.data.i32[1], int(right), int(bottom) };
            }
            if (get(ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS)) {
                // (format, width, height, input), with the dimensions of the target sensor.
                for (std::uint32_t k = 0; k + 3 < e.count; k += 4) {
                    if (e.data.i32[k + 3] != ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT) continue;
                    const ui::IntSize size{ e.data.i32[k + 1], e.data.i32[k + 2] };
                    if (size.width <= 0 || size.height <= 0) continue;
                    if (e.data.i32[k] == AIMAGE_FORMAT_PRIVATE) info.previewSizes.push_back(size);
                    else if (e.data.i32[k] == AIMAGE_FORMAT_JPEG) info.jpegSizes.push_back(size);
                    else if (e.data.i32[k] == AIMAGE_FORMAT_YUV_420_888) info.yuvSizes.push_back(size);
                }
            }
        }

        // SCALER_STREAM_CONFIGURATION_MAP_MAXIMUM_RESOLUTION of an ultra high resolution sensor.
        void ReadMaximumResolution(media::CameraInfo& info, const ACameraMetadata* meta) {
            ACameraMetadata_const_entry e{};
            auto get = [&](std::uint32_t tag) { return ACameraMetadata_getConstEntry(meta, tag, &e) == ACAMERA_OK && e.count > 0; };
            if (!get(ACAMERA_REQUEST_AVAILABLE_CAPABILITIES)) return;
            const std::span capabilities(e.data.u8, e.count);
            if (std::ranges::find(capabilities, ACAMERA_REQUEST_AVAILABLE_CAPABILITIES_ULTRA_HIGH_RESOLUTION_SENSOR) == capabilities.end()) return;
            if (get(ACAMERA_SENSOR_INFO_ACTIVE_ARRAY_SIZE_MAXIMUM_RESOLUTION) && e.count >= 4 && e.data.i32[2] > 0 && e.data.i32[3] > 0)
                info.maximumResolutionActiveArray = { e.data.i32[0], e.data.i32[1], e.data.i32[0] + e.data.i32[2], e.data.i32[1] + e.data.i32[3] };
            if (get(ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_MAXIMUM_RESOLUTION))
                for (std::uint32_t k = 0; k + 3 < e.count; k += 4)
                    if (e.data.i32[k] == AIMAGE_FORMAT_JPEG && e.data.i32[k + 3] == ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT &&
                        e.data.i32[k + 1] > 0 && e.data.i32[k + 2] > 0)
                        info.maximumResolutionJpegSizes.push_back({ e.data.i32[k + 1], e.data.i32[k + 2] });
        }

        std::vector<media::PhysicalCameraInfo> PhysicalCameraInfos(const std::string& logicalId) {
            std::vector<media::PhysicalCameraInfo> out;
            try {
                auto* env = jvm::Env();
                static const auto cls = jvm::FindClass("dev/kiln/KilnPhysicalCameraIds");
                const auto query = jvm::detail::StaticMethod(env, cls.get(), "query", "(Ljava/lang/String;)[[Ljava/lang/Object;");
                auto id = jvm::ToJava(env, logicalId);
                jvm::Local<jobjectArray> result(static_cast<jobjectArray>(env->CallStaticObjectMethod(cls.get(), query, id.get())), env);
                jvm::Check(env);
                if (!result) return out;
                const auto count = env->GetArrayLength(result.get());
                for (jsize i = 0; i < count; ++i) {
                    jvm::Local<jobjectArray> row(static_cast<jobjectArray>(env->GetObjectArrayElement(result.get(), i)), env);
                    jvm::Check(env);
                    if (!row || env->GetArrayLength(row.get()) != 2) continue;
                    jvm::Local<jstring> physicalId(static_cast<jstring>(env->GetObjectArrayElement(row.get(), 0)), env);
                    jvm::Local<jobject> chars(env->GetObjectArrayElement(row.get(), 1), env);
                    jvm::Check(env);
                    if (!physicalId || !chars) continue;
                    std::unique_ptr<ACameraMetadata, decltype(&ACameraMetadata_free)> meta(ACameraMetadata_fromCameraMetadata(env, chars.get()), &ACameraMetadata_free);
                    jvm::Check(env);
                    if (!meta) continue;
                    media::PhysicalCameraInfo sensor{ .id = jvm::ToString(env, physicalId.get()) };
                    ReadStreamInfo(meta.get(), sensor);
                    sensor.jpegRSizes = JpegRSizes(sensor.id);
                    out.push_back(std::move(sensor));
                }
            } catch (const std::exception&) { return {}; }
            return out;
        }

        bool TorchForScreenFlash3a() {
            static const bool affected = [] {
                char model[PROP_VALUE_MAX]{};
                __system_property_get("ro.product.model", model);
                // CameraX TorchFlashRequiredFor3aUpdateQuirk. Core excludes external AE support.
                for (const char* name : { "Pixel 6a", "Pixel 6 Pro", "Pixel 7", "Pixel 7a", "Pixel 7 Pro", "Pixel 8", "Pixel 8 Pro" })
                    if (::strcasecmp(model, name) == 0) return true;
                return false;
            }();
            return affected;
        }

        bool IsSamsung() {
            static const bool samsung = [] {
                char manufacturer[PROP_VALUE_MAX]{}, brand[PROP_VALUE_MAX]{};
                __system_property_get("ro.product.manufacturer", manufacturer);
                __system_property_get("ro.product.brand", brand);
                return !strcasecmp(manufacturer, "samsung") || !strcasecmp(brand, "samsung");
            }();
            return samsung;
        }

        bool NeedsAnalysisPixelShift() {
            static const bool affected = [] {
                char manufacturer[PROP_VALUE_MAX]{}, brand[PROP_VALUE_MAX]{}, model[PROP_VALUE_MAX]{};
                __system_property_get("ro.product.manufacturer", manufacturer);
                __system_property_get("ro.product.brand", brand);
                __system_property_get("ro.product.model", model);
                return media::detail::NeedsAnalysisPixelShift(manufacturer, brand, model);
            }();
            return affected;
        }

        // Android 16 camera metadata added this INT32 result after EXTENSION_CURRENT_TYPE.
        // Older NDK headers do not publish its name, but can read the standard tag by ID.
        constexpr std::uint32_t kNightModeIndicator = ACAMERA_EXTENSION_START + 2;

        bool MustPlayAndroidShutterSound() {
            try {
                auto* env = jvm::Env();
                static const auto type = jvm::FindClass("dev/kiln/KilnCameraMetadata");
                const auto method = jvm::detail::StaticMethod(env, type.get(), "mustPlayShutterSound", "()Z");
                const bool required = env->CallStaticBooleanMethod(type.get(), method);
                jvm::Check(env);
                return required;
            } catch (const std::exception&) { return false; }
        }

        bool SupportsAndroidZeroShutterLag(const std::string& id) {
            try {
                auto* env = jvm::Env();
                static const auto type = jvm::FindClass("dev/kiln/KilnCameraZsl");
                static const auto supported = jvm::detail::StaticMethod(env, type.get(), "supported", "(Ljava/lang/String;)Z");
                const auto camera = jvm::ToJava(env, id);
                const bool result = env->CallStaticBooleanMethod(type.get(), supported, camera.get());
                jvm::Check(env);
                return result;
            } catch (const std::exception&) { return false; }
        }

        std::optional<media::CameraHost::ResolutionSizes> AndroidResolutionSizes(const std::string& id, media::CameraHost::ResolutionOutput format) {
            try {
                auto* env = jvm::Env();
                static const auto type = jvm::FindClass("dev/kiln/KilnCameraMetadata");
                static const auto query = jvm::detail::StaticMethod(env, type.get(), "resolutionSizes", "(Ljava/lang/String;I)[I");
                const auto camera = jvm::ToJava(env, id);
                const jvm::Local<jintArray> array(static_cast<jintArray>(env->CallStaticObjectMethod(type.get(), query, camera.get(), jint(format))), env);
                jvm::Check(env);
                if (!array) return {};
                std::vector<jint> pairs(std::size_t(env->GetArrayLength(array.get())));
                if (!pairs.empty()) env->GetIntArrayRegion(array.get(), 0, jsize(pairs.size()), pairs.data());
                jvm::Check(env);
                if (pairs.empty() || pairs.front() < 0 || pairs.size() % 2 == 0 || std::size_t(pairs.front()) > pairs.size() / 2)
                    return std::nullopt;
                media::CameraHost::ResolutionSizes sizes;
                const auto split = std::size_t(pairs.front());
                for (std::size_t i = 1; i + 1 < pairs.size(); i += 2) {
                    if (pairs[i] <= 0 || pairs[i + 1] <= 0) continue;
                    (i / 2 < split ? sizes.normal : sizes.high).push_back({pairs[i], pairs[i + 1]});
                }
                return sizes;
            } catch (const std::exception&) { return {}; }
        }

        float AndroidIntrinsicZoomRatio(const std::string& id) {
            try {
                auto* env = jvm::Env();
                static const auto type = jvm::FindClass("dev/kiln/KilnCameraOptics");
                const auto method = jvm::detail::StaticMethod(env, type.get(), "intrinsicZoomRatio", "(Ljava/lang/String;)F");
                auto name = jvm::ToJava(env, id);
                const auto ratio = env->CallStaticFloatMethod(type.get(), method, name.get());
                jvm::Check(env);
                return ratio;
            } catch (const std::exception&) { return 1; }
        }

        std::vector<media::CameraInfo> ListCameras() {
            std::vector<media::CameraInfo> out;
            ACameraIdList* ids = nullptr;
            if (ACameraManager_getCameraIdList(Manager(), &ids) != ACAMERA_OK || !ids) return out;
            for (int i = 0; i < ids->numCameras; ++i) {
                ACameraMetadata* meta = nullptr;
                if (ACameraManager_getCameraCharacteristics(Manager(), ids->cameraIds[i], &meta) != ACAMERA_OK) continue;
                media::CameraInfo info;
                info.id = ids->cameraIds[i];
                ReadStreamInfo(meta, info);
                info.privateAnalysisAvailable = android_get_device_api_level() >= 29 && !info.previewSizes.empty();
                info.analysisNeedsPixelShift = NeedsAnalysisPixelShift();
                ACameraMetadata_const_entry e{};
                auto get = [&](std::uint32_t tag) { return ACameraMetadata_getConstEntry(meta, tag, &e) == ACAMERA_OK && e.count > 0; };
                if (get(ACAMERA_FLASH_INFO_AVAILABLE)) info.hasFlashUnit = e.data.u8[0] == ACAMERA_FLASH_INFO_AVAILABLE_TRUE;
                if (info.hasFlashUnit && android_get_device_api_level() >= 35 && get(ACAMERA_FLASH_TORCH_STRENGTH_MAX_LEVEL)) {
                    info.maxTorchStrengthLevel = std::max(1, e.data.i32[0]);
                    if (info.maxTorchStrengthLevel > 1 && get(ACAMERA_FLASH_TORCH_STRENGTH_DEFAULT_LEVEL))
                        info.defaultTorchStrengthLevel = std::clamp(e.data.i32[0], 1, info.maxTorchStrengthLevel);
                }
                if (get(ACAMERA_CONTROL_ZOOM_RATIO_RANGE) && e.count >= 2) {
                    info.minZoomRatio = e.data.f[0];
                    info.maxZoomRatio = e.data.f[1];
                    info.zoomRatioControl = true;
                } else if (get(ACAMERA_SCALER_AVAILABLE_MAX_DIGITAL_ZOOM)) {
                    info.maxZoomRatio = std::max(1.0f, e.data.f[0]);
                }
                if (get(ACAMERA_CONTROL_AE_COMPENSATION_RANGE) && e.count >= 2) {
                    info.exposureCompensationMin = e.data.i32[0];
                    info.exposureCompensationMax = e.data.i32[1];
                }
                if (get(ACAMERA_CONTROL_AE_COMPENSATION_STEP)) {
                    info.exposureCompensationStepNumerator = e.data.r[0].numerator;
                    info.exposureCompensationStepDenominator = e.data.r[0].denominator;
                }
                if (get(ACAMERA_CONTROL_MAX_REGIONS) && e.count >= 3) {
                    info.maxAeRegions = e.data.i32[0];
                    info.maxAwbRegions = e.data.i32[1];
                    info.maxAfRegions = e.data.i32[2];
                }
                // PRIVATE reprocessing is only exposed through the Java Camera2 API.
                if (!info.previewSizes.empty() && !info.jpegSizes.empty())
                    info.zeroShutterLagAvailable = SupportsAndroidZeroShutterLag(info.id);
                if (get(ACAMERA_CONTROL_AF_AVAILABLE_MODES))
                    for (std::uint32_t k = 0; k < e.count; ++k) info.afModes.push_back(e.data.u8[k]);
                if (get(ACAMERA_CONTROL_AE_AVAILABLE_MODES))
                    for (std::uint32_t k = 0; k < e.count; ++k) info.aeModes.push_back(e.data.u8[k]);
                if (get(ACAMERA_CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES)) {
                    for (std::uint32_t k = 0; k + 1 < e.count; k += 2) {
                        const auto minimum = e.data.i32[k], maximum = e.data.i32[k + 1];
                        if (minimum > 0 && maximum >= minimum) info.targetFrameRateRanges.emplace_back(minimum, maximum);
                    }
                }
                if (get(ACAMERA_CONTROL_AVAILABLE_VIDEO_STABILIZATION_MODES)) {
                    const std::span modes(e.data.u8, e.count);
                    info.videoStabilizationAvailable = std::ranges::find(modes, ACAMERA_CONTROL_VIDEO_STABILIZATION_MODE_ON) != modes.end();
                    info.previewStabilizationAvailable = android_get_device_api_level() >= 33 &&
                        std::ranges::find(modes, ACAMERA_CONTROL_VIDEO_STABILIZATION_MODE_PREVIEW_STABILIZATION) != modes.end();
                }
                info.lowLightBoostAvailable = android_get_device_api_level() >= 35 &&
                    std::ranges::find(info.aeModes, ACAMERA_CONTROL_AE_MODE_ON_LOW_LIGHT_BOOST_BRIGHTNESS_PRIORITY) != info.aeModes.end();
                if (get(ACAMERA_CONTROL_AE_LOCK_AVAILABLE)) info.aeLockAvailable = e.data.u8[0] == ACAMERA_CONTROL_AE_LOCK_AVAILABLE_TRUE;
                if (get(ACAMERA_CONTROL_AWB_LOCK_AVAILABLE)) info.awbLockAvailable = e.data.u8[0] == ACAMERA_CONTROL_AWB_LOCK_AVAILABLE_TRUE;
                if (android_get_device_api_level() >= 36 && get(ACAMERA_REQUEST_AVAILABLE_RESULT_KEYS) && e.type == ACAMERA_TYPE_INT32) {
                    const std::span keys(e.data.i32, e.count);
                    info.nightModeIndicatorAvailable = std::ranges::find(keys, std::int32_t(kNightModeIndicator)) != keys.end();
                }
                ReadMaximumResolution(info, meta);
                ACameraMetadata_free(meta);
                info.jpegRSizes = JpegRSizes(info.id);
                ReadAndroidRawFormats(info);
                info.hdrVideoNeedsMatchingPreview = IsSamsung();
                info.torchForScreenFlash3a = info.facing == media::LensFacing::Front && TorchForScreenFlash3a();
                out.push_back(std::move(info));
            }
            ACameraManager_deleteCameraIdList(ids);
            return out;
        }

        void SetRegions(ACaptureRequest* r, std::uint32_t tag, const std::optional<std::vector<media::MeteringRectangle>>& regions) {
            if (!regions) return;
            std::vector<std::int32_t> v;
            for (const auto& m : *regions) v.insert(v.end(), { m.rect.left, m.rect.top, m.rect.right, m.rect.bottom, m.weight });
            ACaptureRequest_setEntry_i32(r, tag, std::uint32_t(v.size()), v.data());
        }
        camera_status_t SetStabilization(ACaptureRequest* r, const media::CameraRequest& s) {
            if (!s.stabilization) return ACAMERA_OK;
            const auto mode = std::uint8_t(*s.stabilization);
            return ACaptureRequest_setEntry_u8(r, ACAMERA_CONTROL_VIDEO_STABILIZATION_MODE, 1, &mode);
        }
        camera_status_t SetTargetFrameRate(ACaptureRequest* r, const media::CameraRequest& s) {
            if (!s.targetFrameRate) return ACAMERA_OK;
            const std::int32_t fps[]{s.targetFrameRate->first, s.targetFrameRate->second};
            return ACaptureRequest_setEntry_i32(r, ACAMERA_CONTROL_AE_TARGET_FPS_RANGE, 2, fps);
        }
        // The request's settings (CameraRequest), with the triggers idle unless given.
        bool Apply(ACaptureRequest* r, const media::CameraRequest& s, std::optional<media::CameraTrigger> trigger = std::nullopt) {
            std::uint8_t u = ACAMERA_CONTROL_MODE_AUTO;
            ACaptureRequest_setEntry_u8(r, ACAMERA_CONTROL_MODE, 1, &u);
            if (s.cropRegion) {
                const std::int32_t crop[4] = { s.cropRegion->left, s.cropRegion->top, s.cropRegion->Width(), s.cropRegion->Height() };
                ACaptureRequest_setEntry_i32(r, ACAMERA_SCALER_CROP_REGION, 4, crop);
            } else {
                // CONTROL_ZOOM_RATIO (Android 11+); refused, harmlessly, by older cameras.
                ACaptureRequest_setEntry_float(r, ACAMERA_CONTROL_ZOOM_RATIO, 1, &s.zoomRatio);
            }
            u = std::uint8_t(s.afMode);
            ACaptureRequest_setEntry_u8(r, ACAMERA_CONTROL_AF_MODE, 1, &u);
            u = std::uint8_t(s.aeMode);
            const auto aeModeStatus = ACaptureRequest_setEntry_u8(r, ACAMERA_CONTROL_AE_MODE, 1, &u);
            ACaptureRequest_setEntry_i32(r, ACAMERA_CONTROL_AE_EXPOSURE_COMPENSATION, 1, &s.aeCompensation);
            u = s.aeLock ? ACAMERA_CONTROL_AE_LOCK_ON : ACAMERA_CONTROL_AE_LOCK_OFF;
            ACaptureRequest_setEntry_u8(r, ACAMERA_CONTROL_AE_LOCK, 1, &u);
            u = s.awbLock ? ACAMERA_CONTROL_AWB_LOCK_ON : ACAMERA_CONTROL_AWB_LOCK_OFF;
            ACaptureRequest_setEntry_u8(r, ACAMERA_CONTROL_AWB_LOCK, 1, &u);
            u = s.torch ? ACAMERA_FLASH_MODE_TORCH : ACAMERA_FLASH_MODE_OFF;
            const auto flashModeStatus = ACaptureRequest_setEntry_u8(r, ACAMERA_FLASH_MODE, 1, &u);
            SetRegions(r, ACAMERA_CONTROL_AF_REGIONS, s.afRegions);
            SetRegions(r, ACAMERA_CONTROL_AE_REGIONS, s.aeRegions);
            SetRegions(r, ACAMERA_CONTROL_AWB_REGIONS, s.awbRegions);
            std::uint8_t af = ACAMERA_CONTROL_AF_TRIGGER_IDLE, ae = ACAMERA_CONTROL_AE_PRECAPTURE_TRIGGER_IDLE;
            if (trigger == media::CameraTrigger::AfStart) af = ACAMERA_CONTROL_AF_TRIGGER_START;
            if (trigger == media::CameraTrigger::AfCancel) af = ACAMERA_CONTROL_AF_TRIGGER_CANCEL;
            if (trigger == media::CameraTrigger::AePrecaptureStart) ae = ACAMERA_CONTROL_AE_PRECAPTURE_TRIGGER_START;
            if (trigger == media::CameraTrigger::AePrecaptureCancel) ae = ACAMERA_CONTROL_AE_PRECAPTURE_TRIGGER_CANCEL;
            ACaptureRequest_setEntry_u8(r, ACAMERA_CONTROL_AF_TRIGGER, 1, &af);
            ACaptureRequest_setEntry_u8(r, ACAMERA_CONTROL_AE_PRECAPTURE_TRIGGER, 1, &ae);
            if (SetStabilization(r, s) != ACAMERA_OK) return false;
            if (s.torchStrengthLevel > 0) {
                return aeModeStatus == ACAMERA_OK && flashModeStatus == ACAMERA_OK &&
                    ACaptureRequest_setEntry_i32(r, ACAMERA_FLASH_STRENGTH_LEVEL, 1, &s.torchStrengthLevel) == ACAMERA_OK;
            }
            ACameraMetadata_const_entry strength{};
            if (ACaptureRequest_getConstEntry(r, ACAMERA_FLASH_STRENGTH_LEVEL, &strength) == ACAMERA_OK && strength.count)
                ACaptureRequest_setEntry_i32(r, ACAMERA_FLASH_STRENGTH_LEVEL, 0, nullptr);
            return SetTargetFrameRate(r, s) == ACAMERA_OK &&
                (s.aeMode != ACAMERA_CONTROL_AE_MODE_ON_LOW_LIGHT_BOOST_BRIGHTNESS_PRIORITY || aeModeStatus == ACAMERA_OK);
        }

        media::CameraFrameResult FrameResult(const ACameraMetadata* result) {
            media::CameraFrameResult r;
            ACameraMetadata_const_entry e{};
            if (ACameraMetadata_getConstEntry(result, ACAMERA_CONTROL_AF_STATE, &e) == ACAMERA_OK && e.count) r.afState = e.data.u8[0];
            if (ACameraMetadata_getConstEntry(result, ACAMERA_CONTROL_AE_STATE, &e) == ACAMERA_OK && e.count) r.aeState = e.data.u8[0];
            if (ACameraMetadata_getConstEntry(result, ACAMERA_CONTROL_AWB_STATE, &e) == ACAMERA_OK && e.count) r.awbState = e.data.u8[0];
            if (ACameraMetadata_getConstEntry(result, ACAMERA_CONTROL_AE_MODE, &e) == ACAMERA_OK && e.count) r.resultAeMode = e.data.u8[0];
            return r;
        }

        void ReportRepeatingRequestError(const std::shared_ptr<Device>& d, std::uint64_t revision, const char* message) {
            if (revision && d->callbacks.onRepeatingRequestError)
                d->main->PostFromAnyThread([f = d->callbacks.onRepeatingRequestError, revision, message] { f(revision, message); });
        }

        std::uintptr_t RequestRevision(const ACaptureRequest* request) {
            void* tag = nullptr;
            return request && ACaptureRequest_getUserContext(request, &tag) == ACAMERA_OK ? reinterpret_cast<std::uintptr_t>(tag) : 0;
        }

        struct ExposureMetadata {
            std::int64_t timestamp = 0;
            media::FlashState flash = media::FlashState::Unknown;
        };

        ExposureMetadata ReadExposureMetadata(const ACameraMetadata* result) {
            if (!result) return {};
            ExposureMetadata out;
            ACameraMetadata_const_entry entry{};
            if (ACameraMetadata_getConstEntry(result, ACAMERA_SENSOR_TIMESTAMP, &entry) == ACAMERA_OK &&
                entry.type == ACAMERA_TYPE_INT64 && entry.count) out.timestamp = entry.data.i64[0];
            if (ACameraMetadata_getConstEntry(result, ACAMERA_FLASH_STATE, &entry) == ACAMERA_OK &&
                entry.type == ACAMERA_TYPE_BYTE && entry.count) out.flash = media::detail::Camera2FlashState(entry.data.u8[0]);
            return out;
        }

        struct PhysicalCaptureResults {
            std::size_t count = 0;
            const char** ids = nullptr;
            const ACameraMetadata** results = nullptr;
            const ACameraMetadata* Find(const std::string& id) const {
                for (std::size_t i = 0; ids && results && i < count; ++i)
                    if (ids[i] && ids[i] == id) return results[i];
                return nullptr;
            }
        };

        // Completed repeating/trigger frames supply 3A; only a repeating frame confirms torch strength.
        template<bool Repeating>
        void ReportCompleted(void* context, ACameraCaptureSession* session, ACaptureRequest* request,
                             const ACameraMetadata* result, PhysicalCaptureResults physical) {
            auto d = Find(context);
            if (!d || !d->main) return;
            ACameraMetadata_const_entry e{};
            {
                std::lock_guard lock(g_Mutex);
                if (const auto& stamp = d->recordingStamp; stamp && stamp->session == session && stamp->sensorUs < 0 &&
                    ACameraMetadata_getConstEntry(result, ACAMERA_SENSOR_TIMESTAMP, &e) == ACAMERA_OK && e.count) {
                    const auto sensorUs = e.data.i64[0] / 1000;
                    const auto now = SystemClocks();
                    stamp->recordingUs = stamp->realtime ? sensorUs - (now.realtimeUs - now.uptimeUs) : now.uptimeUs;
                    stamp->sensorUs = sensorUs;
                }
            }
            {
                std::lock_guard lock(d->readerMutex);
                if (!d->closed && d->analysis && d->analysisSource.session == session) {
                    const auto& id = d->analysisSource.physicalId;
                    auto exposure = ReadExposureMetadata(id.empty() ? result : physical.Find(id));
                    if (exposure.timestamp <= 0 && !id.empty()) {
                        // Never attribute the other lens's flash to this output, even when
                        // the device stamps its physical buffer with the logical timestamp.
                        exposure.timestamp = ReadExposureMetadata(result).timestamp;
                        exposure.flash = media::FlashState::Unknown;
                    }
                    if (exposure.timestamp > 0) d->analysis->OnCaptureResult(exposure.timestamp, exposure.flash);
                }
            }
            if (!d->callbacks.onResult) return;
            auto frame = FrameResult(result);
            if (Repeating && ACameraMetadata_getConstEntry(result, ACAMERA_CONTROL_VIDEO_STABILIZATION_MODE, &e) == ACAMERA_OK &&
                e.count && e.data.u8[0] <= 2) frame.stabilization = media::StabilizationMode(e.data.u8[0]);
            if (Repeating && android_get_device_api_level() >= 36 &&
                ACameraMetadata_getConstEntry(result, kNightModeIndicator, &e) == ACAMERA_OK && e.type == ACAMERA_TYPE_INT32 && e.count)
                frame.nightModeIndicator = e.data.i32[0];
            if (Repeating && ACameraMetadata_getConstEntry(result, ACAMERA_LOGICAL_MULTI_CAMERA_ACTIVE_PHYSICAL_ID, &e) == ACAMERA_OK &&
                e.type == ACAMERA_TYPE_BYTE && e.count) {
                const auto end = std::find(e.data.u8, e.data.u8 + e.count, std::uint8_t{});
                frame.activePhysicalCameraId.assign(reinterpret_cast<const char*>(e.data.u8), std::size_t(end - e.data.u8));
            }
            frame.requestRevision = RequestRevision(request);
            if (Repeating && frame.requestRevision) {
                if (ACaptureRequest_getConstEntry(request, ACAMERA_FLASH_STRENGTH_LEVEL, &e) == ACAMERA_OK && e.count)
                    frame.requestTorchStrength = e.data.i32[0];
                if (ACaptureRequest_getConstEntry(request, ACAMERA_CONTROL_AE_MODE, &e) == ACAMERA_OK && e.count)
                    frame.requestAeMode = e.data.u8[0];
                if (frame.requestAeMode == ACAMERA_CONTROL_AE_MODE_ON_LOW_LIGHT_BOOST_BRIGHTNESS_PRIORITY &&
                    ACameraMetadata_getConstEntry(result, ACAMERA_CONTROL_LOW_LIGHT_BOOST_STATE, &e) == ACAMERA_OK && e.count)
                    frame.lowLightBoost = e.data.u8[0];
            }
            d->main->PostFromAnyThread([d, session, frame] {
                if (d->session == session) d->callbacks.onResult(frame);
            });
        }

        template<bool Repeating>
        void OnCompleted(void* context, ACameraCaptureSession* session, ACaptureRequest* request, const ACameraMetadata* result) {
            ReportCompleted<Repeating>(context, session, request, result, {});
        }

        template<bool Repeating>
        void OnCompletedLogical(void* context, ACameraCaptureSession* session, ACaptureRequest* request, const ACameraMetadata* result,
                                std::size_t count, const char** ids, const ACameraMetadata** results) {
            ReportCompleted<Repeating>(context, session, request, result, { count, ids, results });
        }

        void OnRepeatFailed(void* context, ACameraCaptureSession* session, ACaptureRequest* request, ACameraCaptureFailure*) {
            const auto revision = RequestRevision(request);
            if (!revision) return;
            if (auto d = Find(context); d && d->callbacks.onRepeatingRequestError)
                d->main->PostFromAnyThread([d, session, revision] {
                    if (d->session == session) d->callbacks.onRepeatingRequestError(revision, "The camera repeating request failed.");
                });
        }

        void FinishStill(Device& d, std::vector<std::uint8_t> jpeg, std::string error = {}) {
            if (auto done = d.RetireStill()) done(std::move(jpeg), std::move(error));
        }

        void TryFinishStill(Device& d) {
            if (auto jpeg = d.still->match.Take()) {
                if (!jpeg->empty() && d.still->callbacks.onFlashState) d.still->callbacks.onFlashState(d.still->flashState);
                FinishStill(d, std::move(*jpeg));
            }
        }

        void PostStill(void* context, ACameraCaptureSession* session, const ACaptureRequest* request, auto event) {
            void* tag = nullptr;
            if (ACaptureRequest_getUserContext(request, &tag) != ACAMERA_OK || !tag) return;
            if (auto d = Find(context)) {
                const auto token = reinterpret_cast<std::uintptr_t>(tag);
                d->main->PostFromAnyThread([d, session, token, event = std::move(event)]() mutable {
                    if (d->stillToken == token && d->session == session) event(*d, token);
                });
            }
        }

        void OnStillStarted(void* context, ACameraCaptureSession* session, const ACaptureRequest* request, std::int64_t timestamp) {
            PostStill(context, session, request, [timestamp](Device& d, std::uintptr_t) {
                d.still->startTimestamp = timestamp;
                if (auto start = std::exchange(d.still->callbacks.onStarted, {})) start();
            });
        }

        void ReportStillCompleted(void* context, ACameraCaptureSession* session, ACaptureRequest* request,
                                  const ACameraMetadata* result, PhysicalCaptureResults physical) {
            std::vector<std::pair<std::string, ExposureMetadata>> exposures;
            for (std::size_t i = 0; physical.ids && physical.results && i < physical.count; ++i)
                if (physical.ids[i]) exposures.emplace_back(physical.ids[i], ReadExposureMetadata(physical.results[i]));
            PostStill(context, session, request, [logical = ReadExposureMetadata(result), frame = FrameResult(result),
                exposures = std::move(exposures)](Device& d, std::uintptr_t token) {
                auto exposure = logical;
                if (const auto& id = d.lastOutputs.physicalCameras.imageCapture; !id.empty()) {
                    auto match = std::ranges::find_if(exposures, [&](const auto& item) { return item.first == id; });
                    exposure.flash = media::FlashState::Unknown;
                    if (match != exposures.end() && match->second.timestamp > 0) exposure = match->second;
                }
                const auto timestamp = exposure.timestamp > 0 ? exposure.timestamp : d.still->startTimestamp;
                if (timestamp <= 0) {
                    FinishStill(d, {}, "the capture result has no exposure timestamp");
                    return;
                }
                d.still->match.SetResult(timestamp, logical.timestamp > 0 ? logical.timestamp : d.still->startTimestamp);
                d.still->flashState = exposure.flash;
                if (d.callbacks.onResult) d.callbacks.onResult(frame);
                if (d.stillToken == token) TryFinishStill(d);
            });
        }

        void OnStillCompleted(void* context, ACameraCaptureSession* session, ACaptureRequest* request, const ACameraMetadata* result) {
            ReportStillCompleted(context, session, request, result, {});
        }

        void OnStillCompletedLogical(void* context, ACameraCaptureSession* session, ACaptureRequest* request,
                                     const ACameraMetadata* result, std::size_t count, const char** ids, const ACameraMetadata** results) {
            ReportStillCompleted(context, session, request, result, { count, ids, results });
        }

        void OnStillFailed(void* context, ACameraCaptureSession* session, ACaptureRequest* request, ACameraCaptureFailure* failure) {
            PostStill(context, session, request, [reason = failure ? failure->reason : -1](Device& d, std::uintptr_t) {
                FinishStill(d, {}, "the capture failed (" + std::to_string(reason) + ")");
            });
        }

        void OnStillAborted(void* context, ACameraCaptureSession* session, int sequence) {
            if (auto d = Find(context)) d->main->PostFromAnyThread([d, session, sequence] {
                if (d->still && d->session == session && d->still->sequence == sequence)
                    FinishStill(*d, {}, "the capture was aborted");
            });
        }

        void OnStillBufferLost(void* context, ACameraCaptureSession* session, ACaptureRequest* request, ANativeWindow* window,
                               std::int64_t) {
            PostStill(context, session, request, [window](Device& d, std::uintptr_t) {
                if (window == d.readerWindow) FinishStill(d, {}, "the camera lost the JPEG buffer");
            });
        }

        void PostStillImage(const std::shared_ptr<Device>& d, std::uintptr_t token, std::int64_t timestamp,
                            std::vector<std::uint8_t> jpeg) {
            if (!token || timestamp <= 0) return;
            d->main->PostFromAnyThread([d, token, timestamp, jpeg = std::move(jpeg)]() mutable {
                if (d->stillToken != token) return;
                d->still->match.AddImage(timestamp, std::move(jpeg));
                TryFinishStill(*d);
            });
        }

        jlong JNICALL JpegRStillToken(JNIEnv*, jclass, jlong handle) {
            auto d = Find(std::uint64_t(handle));
            return d ? jlong(d->stillToken.load()) : 0;
        }

        void JNICALL OnJpegR(JNIEnv* env, jclass, jlong handle, jlong token, jlong timestamp,
                            jobject data, jint offset, jint length) {
            auto d = Find(std::uint64_t(handle));
            if (!d || token <= 0 || timestamp <= 0 || d->stillToken != std::uintptr_t(token)) return;
            std::vector<std::uint8_t> jpeg;
            if (data && offset >= 0 && length > 0 && jlong(offset) + length <= env->GetDirectBufferCapacity(data)) {
                if (auto* begin = static_cast<const std::uint8_t*>(env->GetDirectBufferAddress(data)))
                    jpeg.assign(begin + offset, begin + offset + length);
            }
            PostStillImage(d, std::uintptr_t(token), timestamp, std::move(jpeg));
        }

        std::unique_ptr<JpegRReader> OpenJpegR(std::uint64_t handle, ui::IntSize size) {
            try {
                auto* env = jvm::Env();
                const auto cls = JpegRClass().get();
                static const bool registered = [&] {
                    const JNINativeMethod callbacks[]{
                        { "nativeStillToken", "(J)J", reinterpret_cast<void*>(&JpegRStillToken) },
                        { "nativeImage", "(JJJLjava/nio/ByteBuffer;II)V", reinterpret_cast<void*>(&OnJpegR) },
                    };
                    const auto status = env->RegisterNatives(cls, callbacks, std::size(callbacks));
                    jvm::Check(env);
                    return status == JNI_OK;
                }();
                if (!registered) return {};
                static const auto open = jvm::detail::StaticMethod(env, cls, "open", "(JII)Ldev/kiln/KilnCameraJpegR;");
                static const auto surface = jvm::detail::Method(env, cls, "surface", "()Landroid/view/Surface;");
                auto reader = std::make_unique<JpegRReader>();
                jvm::Local<jobject> peer(env->CallStaticObjectMethod(cls, open, jlong(handle), jint(size.width), jint(size.height)), env);
                jvm::Check(env);
                if (!peer) return {};
                reader->peer = jvm::Global(peer.get(), env);
                jvm::Local<jobject> window(env->CallObjectMethod(peer.get(), surface), env);
                jvm::Check(env);
                if (!window) return {};
                reader->window = ANativeWindow_fromSurface(env, window.get());
                return reader->window ? std::move(reader) : nullptr;
            } catch (const std::exception&) { return {}; }
        }

        void OnJpeg(void* context, AImageReader* reader) {
            auto d = Find(context);
            if (!d) return;
            std::unique_lock guard(d->readerMutex);
            if (d->closed) return;
            const auto token = d->stillToken.load();
            AImage* image = nullptr;
            if (AImageReader_acquireNextImage(reader, &image) != AMEDIA_OK || !image) return;
            std::int64_t timestamp = 0;
            std::vector<std::uint8_t> jpeg;
            if (token && AImage_getTimestamp(image, &timestamp) == AMEDIA_OK && timestamp > 0) {
                std::uint8_t* data = nullptr;
                int length = 0;
                if (AImage_getPlaneData(image, 0, &data, &length) == AMEDIA_OK && data && length > 0) jpeg.assign(data, data + length);
            }
            AImage_delete(image);
            guard.unlock();
            PostStillImage(d, token, timestamp, std::move(jpeg));
        }

        void OnAnalysis(void* context, AImageReader* reader) {
            auto d = Find(context);
            if (!d) return;
            std::lock_guard guard(d->readerMutex);
            if (!d->closed && d->analysis) d->analysis->OnAvailable(reader);
        }

        std::uint64_t Open(const std::string& id, media::CameraHost::Callbacks callbacks) {
            auto d = std::make_shared<Device>();
            d->callbacks = std::move(callbacks);
            d->main = &rt::Dispatcher::Main();
            {
                std::lock_guard lock(g_Mutex);
                d->handle = g_Next++;
                g_Devices[d->handle] = d;
            }
            void* ctx = Context(d->handle);
            d->deviceCallbacks.context = ctx;
            d->deviceCallbacks.onDisconnected = [](void* c, ACameraDevice*) {
                if (auto d = Find(c)) ReportError(d, media::CameraState::Error::CameraInUse, "the camera was disconnected");
            };
            d->deviceCallbacks.onError = [](void* c, ACameraDevice*, int error) {
                // StateCallback.ERROR_*: 1 in use, 2 max in use, 3 disabled, 4 device, 5 service.
                const auto e = error == 1 ? media::CameraState::Error::CameraInUse
                             : error == 2 ? media::CameraState::Error::MaxCamerasInUse
                             : error == 3 ? media::CameraState::Error::CameraDisabled
                             : media::CameraState::Error::CameraFatal;
                if (auto d = Find(c)) ReportError(d, e, "the camera failed (" + std::to_string(error) + ")", error == 4 || error == 5);
            };
            ACameraMetadata* meta = nullptr;
            if (ACameraManager_getCameraCharacteristics(Manager(), id.c_str(), &meta) == ACAMERA_OK) {
                ACameraMetadata_const_entry e{};
                if (ACameraMetadata_getConstEntry(meta, ACAMERA_SENSOR_INFO_TIMESTAMP_SOURCE, &e) == ACAMERA_OK && e.count)
                    d->realtimeTimestamps = e.data.u8[0] == ACAMERA_SENSOR_INFO_TIMESTAMP_SOURCE_REALTIME;
                ACameraMetadata_free(meta);
            }
            const camera_status_t s = ACameraManager_openCamera(Manager(), id.c_str(), &d->deviceCallbacks, &d->device);
            if (s != ACAMERA_OK) {
                ReportError(d, StateError(s), StatusText(s), s == ACAMERA_ERROR_CAMERA_DEVICE || s == ACAMERA_ERROR_CAMERA_SERVICE);
                return d->handle;   // the error arrives; Close forgets it
            }
            // Opened (the NDK opens synchronously); reported after the caller has the handle.
            d->main->Post([f = d->callbacks.onOpened]() mutable { if (f) f(); });
            return d->handle;
        }

        bool SubmitRepeating(const std::shared_ptr<Device>& d, const media::CameraRequest& request, bool reportFailure = true) {
            const bool applied = Apply(d->repeating, request);
            const auto tag = reinterpret_cast<void*>(std::uintptr_t(request.revision));
            if (applied && ACaptureRequest_setUserContext(d->repeating, tag) == ACAMERA_OK) {
                if (d->analysisTarget && !d->lastOutputs.physicalCameras.imageAnalysis.empty()) {
                    ACameraCaptureSession_logicalCamera_captureCallbacks c{};
                    c.context = d->resultCallbacks.context;
                    c.onLogicalCameraCaptureCompleted = &OnCompletedLogical<true>;
                    c.onLogicalCameraCaptureFailed = [](void* context, auto* session, auto* request, ALogicalCameraCaptureFailure* failure) {
                        OnRepeatFailed(context, session, request, failure ? &failure->captureFailure : nullptr);
                    };
                    const auto status = ACameraCaptureSession_logicalCamera_setRepeatingRequest(d->session, &c, 1, &d->repeating, nullptr);
                    if (status == ACAMERA_OK) return true;
                    if (status != ACAMERA_ERROR_INVALID_PARAMETER && status != ACAMERA_ERROR_INVALID_OPERATION) {
                        if (reportFailure) ReportRepeatingRequestError(d, request.revision, "The camera rejected the repeating request.");
                        return false;
                    }
                }
                if (ACameraCaptureSession_setRepeatingRequest(d->session, &d->resultCallbacks, 1, &d->repeating, nullptr) == ACAMERA_OK) return true;
            }
            if (reportFailure) ReportRepeatingRequestError(d, request.revision, "The camera rejected the repeating request.");
            return false;
        }

        camera_status_t CreateSessionOutput(ANativeWindow* window, const std::string& physicalId, ACaptureSessionOutput** output) {
            return physicalId.empty() ? ACaptureSessionOutput_create(window, output)
                : ACaptureSessionPhysicalOutput_create(window, physicalId.c_str(), output);
        }

        bool Configure(std::uint64_t handle, const media::CameraOutputs& outputs, const media::CameraRequest& request,
                       bool reportFailure = true) {
            auto d = Find(handle);
            if (!d || !d->device || d->lost) return false;
            d->CloseSession();
            if (outputs.analysisSize != d->lastOutputs.analysisSize || outputs.privateAnalysis != d->lastOutputs.privateAnalysis ||
                outputs.analysisFifoDepth != d->lastOutputs.analysisFifoDepth) {
                std::unique_ptr<AndroidCameraAnalysis> retired;
                {
                    std::lock_guard lock(d->readerMutex);
                    retired = std::move(d->analysis);
                }
                // Retire borrowed images before deleting their reader. The worker can finish
                // without holding the camera's reader mutex, even across a late notification.
            }
            d->settings = request;
            d->lastOutputs = outputs;
            void* ctx = Context(handle);
            if (outputs.jpegSize.width > 0 && !d->readerWindow) {
                if (outputs.stillBufferFormat == media::StillBufferFormat::JpegR) {
                    d->jpegRReader = OpenJpegR(handle, outputs.jpegSize);
                    if (!d->jpegRReader) return false;
                    d->readerWindow = d->jpegRReader->window;
                } else {
                    if (outputs.stillBufferFormat != media::StillBufferFormat::Jpeg ||
                        AImageReader_new(outputs.jpegSize.width, outputs.jpegSize.height, AIMAGE_FORMAT_JPEG, 2, &d->reader) != AMEDIA_OK)
                        return false;
                    AImageReader_ImageListener listener{ ctx, &OnJpeg };
                    AImageReader_setImageListener(d->reader, &listener);
                    AImageReader_getWindow(d->reader, &d->readerWindow);
                }
            }
            if (outputs.analysisSize.width > 0 && !d->analysis) {
                auto analysis = AndroidCameraAnalysis::Open(outputs.analysisSize, outputs.analysisFifoDepth,
                    outputs.privateAnalysis, d->callbacks.onAnalysisFrame, { ctx, &OnAnalysis });
                if (!analysis) return false;
                std::lock_guard lock(d->readerMutex);
                d->analysis = std::move(analysis);
            }
            auto* analysisWindow = d->analysis ? d->analysis->Window() : nullptr;
            if (!outputs.preview.nativeWindow && !outputs.secondaryPreview.nativeWindow && !d->readerWindow && !analysisWindow && !d->recordWindow) {
                // Recording can remove the last repeating target within the host, without Camera::Configure.
                ReportRepeatingRequestError(d, request.revision, "The camera has no repeating output.");
                return true;
            }
            if (ACaptureSessionOutputContainer_create(&d->outputs) != ACAMERA_OK) return false;
            auto add = [&](ANativeWindow* window, const std::string& physicalId, ACaptureSessionOutput*& output, ACameraOutputTarget*& target) {
                return CreateSessionOutput(window, physicalId, &output) == ACAMERA_OK &&
                       ACaptureSessionOutputContainer_add(d->outputs, output) == ACAMERA_OK &&
                       ACameraOutputTarget_create(window, &target) == ACAMERA_OK;
            };
            const auto& routes = outputs.physicalCameras;
            const auto addPreview = [&](std::size_t slot, ui::PlatformSurface surface, const std::string& physicalId) {
                if (!surface.nativeWindow) return true;
                auto& preview = d->previews[slot];
                preview.window = static_cast<ANativeWindow*>(surface.nativeWindow);
                ANativeWindow_acquire(preview.window);
                return add(preview.window, physicalId, preview.output, preview.target);
            };
            if (!addPreview(0, outputs.preview, routes.preview) || !addPreview(1, outputs.secondaryPreview, routes.secondaryPreview)) return false;
            if (d->readerWindow && !add(d->readerWindow, routes.imageCapture, d->jpegOutput, d->jpegTarget)) return false;
            if (analysisWindow && !add(analysisWindow, routes.imageAnalysis, d->analysisOutput, d->analysisTarget)) return false;
            if (d->recordWindow && !add(d->recordWindow, routes.videoCapture, d->recordOutput, d->recordTarget)) return false;
            d->sessionCallbacks.onClosed = &ReleaseSessionInputs;
            d->sessionCallbacks.onReady = [](void*, ACameraCaptureSession*) {};
            d->sessionCallbacks.onActive = [](void*, ACameraCaptureSession*) {};
            std::unique_ptr<ACaptureRequest, decltype(&ACaptureRequest_free)> parameters(nullptr, ACaptureRequest_free);
            if (request.stabilization || request.targetFrameRate) {
                ACaptureRequest* r = nullptr;
                if (ACameraDevice_createCaptureRequest(d->device, d->recordWindow ? TEMPLATE_RECORD : TEMPLATE_PREVIEW, &r) != ACAMERA_OK)
                    return false;
                parameters.reset(r);
                if (SetStabilization(r, request) != ACAMERA_OK || SetTargetFrameRate(r, request) != ACAMERA_OK) return false;
            }
            d->sessionCallbacks.context = RetainSessionInputs(d->main, outputs.previewLease, d->recordingLease, outputs.concurrentLease);
            const auto s = parameters ? ACameraDevice_createCaptureSessionWithSessionParameters(
                d->device, d->outputs, parameters.get(), &d->sessionCallbacks, &d->session) :
                ACameraDevice_createCaptureSession(d->device, d->outputs, &d->sessionCallbacks, &d->session);
            if (s != ACAMERA_OK) {
                ReleaseSessionInputs(std::exchange(d->sessionCallbacks.context, nullptr), nullptr);
                if (reportFailure) ReportError(d, media::CameraState::Error::StreamConfig, StatusText(s));
                return false;
            }
            {
                std::lock_guard lock(g_Mutex);
                if (d->recordingStamp) d->recordingStamp->session = d->session;
            }
            if (analysisWindow) {
                std::lock_guard lock(d->readerMutex);
                d->analysisSource = { d->session, outputs.physicalCameras.imageAnalysis };
            }
            d->resultCallbacks = {};
            d->resultCallbacks.context = ctx;
            d->resultCallbacks.onCaptureCompleted = &OnCompleted<true>;
            d->resultCallbacks.onCaptureFailed = &OnRepeatFailed;
            d->stillCallbacks = {};
            d->stillCallbacks.context = ctx;
            d->stillCallbacks.onCaptureStarted = &OnStillStarted;
            d->stillCallbacks.onCaptureCompleted = &OnStillCompleted;
            d->stillCallbacks.onCaptureFailed = &OnStillFailed;
            d->stillCallbacks.onCaptureSequenceAborted = &OnStillAborted;
            d->stillCallbacks.onCaptureBufferLost = &OnStillBufferLost;
            if (d->previews[0].target || d->previews[1].target || d->analysisTarget || d->recordTarget) {
                if (ACameraDevice_createCaptureRequest(d->device, TEMPLATE_PREVIEW, &d->repeating) != ACAMERA_OK) return false;
                for (const auto& preview : d->previews) if (preview.target) ACaptureRequest_addTarget(d->repeating, preview.target);
                if (d->analysisTarget) ACaptureRequest_addTarget(d->repeating, d->analysisTarget);
                if (d->recordTarget) ACaptureRequest_addTarget(d->repeating, d->recordTarget);
                if (!SubmitRepeating(d, request, reportFailure)) {
                    if (reportFailure) ReportError(d, media::CameraState::Error::OtherRecoverable, "The camera rejected its repeating request.");
                    return false;
                }
            } else ReportRepeatingRequestError(d, request.revision, "The camera has no repeating output.");
            return true;
        }

        void SetRequest(std::uint64_t handle, const media::CameraRequest& request) {
            auto d = Find(handle);
            if (!d) return;
            d->settings = request;
            if (!d->session || !d->repeating) {
                ReportRepeatingRequestError(d, request.revision, "The camera has no repeating output.");
                return;
            }
            SubmitRepeating(d, request);
        }

        void Trigger(std::uint64_t handle, const media::CameraRequest& request, media::CameraTrigger trigger) {
            auto d = Find(handle);
            if (!d || !d->session) return;
            auto* target = d->previews[0].target ? d->previews[0].target : d->previews[1].target;
            if (!target) target = d->analysisTarget;
            if (!target) return;
            ACaptureRequest* r = nullptr;
            if (ACameraDevice_createCaptureRequest(d->device, TEMPLATE_PREVIEW, &r) != ACAMERA_OK) return;
            ACaptureRequest_addTarget(r, target);
            const bool applied = Apply(r, request, trigger);
            ACaptureRequest_setUserContext(r, reinterpret_cast<void*>(std::uintptr_t(request.revision)));
            auto callbacks = d->resultCallbacks;
            callbacks.onCaptureCompleted = &OnCompleted<false>;
            callbacks.onCaptureFailed = nullptr;
            if (applied) ACameraCaptureSession_capture(d->session, &callbacks, 1, &r, nullptr);
            ACaptureRequest_free(r);
        }

        void Capture(std::uint64_t handle, const media::CameraRequest& request, int quality, int orientation,
                     media::CameraHost::StillCallbacks callbacks) {
            const auto fail = [&](std::string why) { if (callbacks.onJpeg) callbacks.onJpeg({}, std::move(why)); };
            auto d = Find(handle);
            if (!d || !d->session || !d->jpegTarget) {
                fail("the camera has no capture stream");
                return;
            }
            if (d->still) {
                fail("the camera already has an in-flight capture");
                return;
            }
            ACaptureRequest* r = nullptr;
            if (ACameraDevice_createCaptureRequest(d->device, TEMPLATE_STILL_CAPTURE, &r) != ACAMERA_OK) {
                fail("cannot make a capture request");
                return;
            }
            const auto token = d->nextStillToken++;
            if (ACaptureRequest_setUserContext(r, reinterpret_cast<void*>(token)) != ACAMERA_OK ||
                ACaptureRequest_addTarget(r, d->jpegTarget) != ACAMERA_OK) {
                ACaptureRequest_free(r);
                fail("cannot prepare a capture request");
                return;
            }
            // The still does not need to target both preview sensors. Keep the primary
            // preview if present, as on an ordinary Camera2 session.
            // One request can't mix the sensor's maximum resolution mode with ordinary outputs.
            if (request.maximumResolution) {
                const std::uint8_t mode = ACAMERA_SENSOR_PIXEL_MODE_MAXIMUM_RESOLUTION;
                if (ACaptureRequest_setEntry_u8(r, ACAMERA_SENSOR_PIXEL_MODE, 1, &mode) != ACAMERA_OK) {
                    ACaptureRequest_free(r);
                    fail("The camera rejected the maximum resolution mode.");
                    return;
                }
            } else if (d->previews[0].target) ACaptureRequest_addTarget(r, d->previews[0].target);
            if (!Apply(r, request)) {
                ACaptureRequest_free(r);
                fail("The camera rejected the still capture controls.");
                return;
            }
            const std::uint8_t q = std::uint8_t(std::clamp(quality, 1, 100));
            ACaptureRequest_setEntry_u8(r, ACAMERA_JPEG_QUALITY, 1, &q);
            const std::int32_t o = orientation;
            ACaptureRequest_setEntry_i32(r, ACAMERA_JPEG_ORIENTATION, 1, &o);
            d->still.emplace(Device::Still{ .callbacks = std::move(callbacks) });
            d->stillToken = token;
            const auto ordinary = [&] { return ACameraCaptureSession_capture(d->session, &d->stillCallbacks, 1, &r, &d->still->sequence); };
            const auto submit = [&] {
                if (d->lastOutputs.physicalCameras.imageCapture.empty()) return ordinary();
                ACameraCaptureSession_logicalCamera_captureCallbacks c{};
                c.context = d->stillCallbacks.context;
                c.onCaptureStarted = d->stillCallbacks.onCaptureStarted;
                c.onLogicalCameraCaptureCompleted = &OnStillCompletedLogical;
                c.onLogicalCameraCaptureFailed = [](void* context, auto* session, auto* request, ALogicalCameraCaptureFailure* failure) {
                    OnStillFailed(context, session, request, failure ? &failure->captureFailure : nullptr);
                };
                c.onCaptureSequenceAborted = d->stillCallbacks.onCaptureSequenceAborted;
                c.onCaptureBufferLost = d->stillCallbacks.onCaptureBufferLost;
                const auto status = ACameraCaptureSession_logicalCamera_capture(d->session, &c, 1, &r, &d->still->sequence);
                if (status == ACAMERA_ERROR_INVALID_PARAMETER || status == ACAMERA_ERROR_INVALID_OPERATION) return ordinary();
                return status;
            };
            const auto status = submit();
            ACaptureRequest_free(r);
            if (status != ACAMERA_OK) FinishStill(*d, {}, StatusText(status));
        }

        // --- recording (Recorder: an H.264 encoder fed by the camera, AAC from the microphone,
        // an MP4 muxer) --------------------------------------------------------------------------

        void StopRecording(std::uint64_t id, media::VideoRecordEvent::Error reason = media::VideoRecordEvent::Error::None);

        int HdrColorStandard(media::DynamicRange range) {
            return range.bitDepth == 8 ? 1 : media::stream::kColorSpaceBt2020; // BT.709 for Dolby Vision 9.2's base layer
        }
        int HdrColorTransfer(media::DynamicRange range) {
            using E = media::DynamicRangeEncoding;
            if (range.bitDepth == 8) return 3; // COLOR_TRANSFER_SDR_VIDEO for the Dolby Vision base layer
            return range.encoding == E::Hdr10 || range.encoding == E::Hdr10Plus
                ? media::stream::kColorTransferSt2084 : media::stream::kColorTransferHlg;
        }

        struct Recorder {
            std::uint64_t id = 0, camera = 0;
            media::RecordingConfig config;
            media::RecordingCallbacks callbacks;
            rt::Dispatcher* main = nullptr;
            static constexpr clockid_t clock = CLOCK_MONOTONIC;   // sound and picture are timed by uptime
            std::optional<media::detail::RecordingTimebase> timebase;   // unless the camera session gives frames their times
            AMediaCodec* video = nullptr;
            AMediaCodec* audio = nullptr;
            ANativeWindow* input = nullptr;
            std::shared_ptr<media::detail::CameraCompositor> processor;   // draws the frames between the camera and the encoder
            ANativeWindow* CameraTarget() const { return processor ? static_cast<ANativeWindow*>(processor->Input(0).nativeWindow) : input; }
            media::detail::AudioProcessingPipeline processing{ {} };
            media::PcmFormat encoded;   // the sound the encoder takes
            AAudioStream* mic = nullptr;
            std::optional<media::detail::AudioEncoderDelay> audioDelay;   // the audio thread's
            AMediaMuxer* muxer = nullptr;
            int fd = -1;
            bool openedFile = false;
            std::string pendingVideoUri;
            std::thread videoThread, audioThread, microphoneThread;
            media::detail::RecordingAudioQueue audioQueue;
            std::atomic<bool> stopping{ false }, muted{ false }, codecFailed{ false };
            // Measured on the same monotonic clock as the recording, not the paused media timeline.
            static constexpr std::int64_t kCodecDrainLimitUs = 5'000'000;
            std::atomic<std::int64_t> codecDrainDeadlineUs{ 0 };
            // Pause: samples between pausing and resuming are dropped and the time skipped.
            std::mutex timeMutex;
            bool paused = false;
            std::int64_t pauseStartUs = 0;
            std::vector<std::pair<std::int64_t, std::int64_t>> pauses;   // [start, end) in presentation time
            // Start on a video keyframe, with the first audio format and packet if enabled.
            std::mutex muxMutex;
            using CodecFormat = std::unique_ptr<AMediaFormat, decltype(&AMediaFormat_delete)>;
            CodecFormat videoFormat{ nullptr, AMediaFormat_delete }, audioFormat{ nullptr, AMediaFormat_delete };
            int videoTrack = -1, audioTrack = -1;
            bool started = false;
            std::atomic<bool> audioEnabled{ false };
            struct Pending { std::vector<std::uint8_t> data; AMediaCodecBufferInfo info; };
            std::optional<Pending> pendingVideo;
            std::deque<Pending> pendingAudio;
            static constexpr std::size_t kAudioCacheSize = 60;   // Recorder.AUDIO_CACHE_SIZE
            media::detail::RecordingLimits limits{ 0, 0 };
            media::detail::RecordingStorage storage;
            std::int64_t firstUs = -1, lastUs = 0, bytes = 0;
            std::optional<std::int64_t> previousVideoUs, previousAudioUs;
            bool videoAttached = true, videoWritten = false, reportedStart = false, outputStopped = false;
            std::shared_ptr<RecordingSourceStamp> videoStamp;
            std::optional<media::detail::RecordingFrameMatch> directStarts;
            kiln::Function<bool(std::uint64_t)> sourceReleased; // main looper, including after camera close
            bool switchingMirror = false; // camera dispatcher only, codec kept while old producer retires
            rt::Job mirrorJob, finishJob;
            std::int64_t videoOffsetUs = 0;
            std::atomic<int> amplitude{ 0 };          // 0..32767
            std::atomic<media::RecordingStats::AudioState> audioState{ media::RecordingStats::AudioState::Disabled };
            media::VideoRecordEvent::Error error = media::VideoRecordEvent::Error::None;
            std::string errorMessage;

            std::int64_t NowUs() const { return ClockUs(clock); }
            std::int64_t PresentationTime(std::int64_t clockUs) const {
                return media::detail::RecordingPresentationTime(clockUs, config.captureFrameRate, config.frameRate);
            }
            void SetVideoSource(bool attached, std::shared_ptr<RecordingSourceStamp> stamp = {}) {
                std::lock_guard lock(muxMutex);
                videoAttached = attached;
                if (!attached) pendingVideo.reset();
                if (stamp) timebase.emplace(processor && stamp->realtime, InconsistentCameraTimebase());
                videoStamp = std::move(stamp);
                directStarts.reset();
            }
            // A sample's time in the file: before any pause it ends at, less the paused time; in
            // a pause: dropped.
            std::optional<std::int64_t> MapTime(std::int64_t us) {
                std::lock_guard lock(timeMutex);
                std::int64_t skipped = 0;
                for (auto [a, b] : pauses) {
                    if (us >= a && us < b) return std::nullopt;
                    if (us >= b) skipped += b - a;
                }
                if (paused && us >= pauseStartUs) return std::nullopt;
                return us - skipped;
            }

            void RequestKeyFrame() const {
                AMediaFormat* p = AMediaFormat_new();
                AMediaFormat_setInt32(p, AMEDIACODEC_KEY_REQUEST_SYNC_FRAME, 0);
                AMediaCodec_setParameters(video, p);
                AMediaFormat_delete(p);
            }

            using Error = media::VideoRecordEvent::Error;
            std::optional<std::int64_t> AvailableBytes() const {
                if (config.mediaStore) return RecordingVideoAvailableBytes(config.mediaStore->collectionUri);
                // A borrowed FD opts out of proactive space monitoring, as in CameraX.
                if (config.file.empty()) return std::nullopt;
                const auto parent = std::filesystem::path(config.file).parent_path();
                struct statvfs s{};
                if (statvfs(parent.empty() ? "." : parent.c_str(), &s) != 0 || !s.f_frsize) return std::nullopt;
                constexpr auto max = std::numeric_limits<std::int64_t>::max();
                if (s.f_bavail > std::uint64_t(max) / s.f_frsize) return max;
                return std::int64_t(s.f_bavail * std::uint64_t(s.f_frsize));
            }
            Error OutputError(Error fallback, bool explicitlyFull = false) const {
                return explicitlyFull || media::detail::RecordingStorage::Insufficient(AvailableBytes())
                    ? Error::InsufficientStorage : fallback;
            }
            // Under muxMutex. Drop later samples; the main thread owns the capture session.
            void StopWriting(Error reason, const char* message) {
                if (outputStopped) return;
                outputStopped = true;
                if (error == Error::None) {
                    error = reason;
                    errorMessage = reason == Error::InsufficientStorage ? "Not enough storage to record." : message;
                }
                main->PostFromAnyThread([id = id] { StopRecording(id); });
            }
            void FailCodec(const char* message) {
                if (codecFailed.exchange(true)) return;
                audioQueue.Close(); // Wake the audio worker even if no microphone packets arrive.
                std::lock_guard lock(muxMutex);
                StopWriting(Error::EncodingFailed, message);
            }
            bool CodecCanRun() {
                if (codecFailed) return false;
                const auto deadline = codecDrainDeadlineUs.load();
                if (!deadline || NowUs() < deadline) return true;
                FailCodec("The encoders did not finish after stop.");
                return false;
            }
            void Write(bool isVideo, const std::uint8_t* data, AMediaCodecBufferInfo info) {
                std::lock_guard lock(muxMutex);
                if (outputStopped) return;
                if (isVideo) {
                    if (!videoAttached) return;
                    if (timebase) info.presentationTimeUs = timebase->ToUptime(info.presentationTimeUs, SystemClocks());
                    if (directStarts) {
                        const auto offset = directStarts->OffsetFor(info.presentationTimeUs);
                        if (!offset || !(info.flags & 1 /* KEY_FRAME */)) { RequestKeyFrame(); return; }
                        videoOffsetUs = *offset;
                    } else if (videoStamp) {
                        auto firstSensorUs = videoStamp->sensorUs.load();
                        if (firstSensorUs < 0) return;
                        if (timebase) firstSensorUs = timebase->SensorToUptime(firstSensorUs, videoStamp->realtime);
                        if (info.presentationTimeUs < firstSensorUs - 1'000) return;   // the clocks are read apart
                        if (!(info.flags & 1 /* KEY_FRAME */)) { RequestKeyFrame(); return; }
                        videoOffsetUs = videoStamp->recordingUs - firstSensorUs;
                    }
                    info.presentationTimeUs += videoOffsetUs;
                }
                auto time = MapTime(info.presentationTimeUs);
                if (!time || (isVideo && previousVideoUs && *time - firstUs <= *previousVideoUs)) return;
                if (isVideo) { videoStamp.reset(); directStarts.reset(); }
                info.presentationTimeUs = *time;
                if (started) {
                    WriteLocked(isVideo, data, info);
                    return;
                }
                if (stopping) return;
                if (isVideo && !(info.flags & 1 /* KEY_FRAME */)) {
                    pendingVideo.reset();
                    RequestKeyFrame();
                    return;
                }
                Pending sample{ std::vector<std::uint8_t>(data + info.offset, data + info.offset + info.size), info };
                sample.info.offset = 0;
                if (isVideo) pendingVideo = std::move(sample);
                else {
                    if (pendingAudio.size() == kAudioCacheSize) pendingAudio.pop_front();
                    pendingAudio.push_back(std::move(sample));
                }
                StartMuxerIfReady();
            }
            media::RecordingStats Stats() const {
                return { .recordedDurationNanos = lastUs * 1000, .numBytesRecorded = bytes,
                         .audioState = audioState, .audioAmplitude = double(amplitude.load()) / 32767.0 };
            }
            void WriteLocked(bool isVideo, const std::uint8_t* data, const AMediaCodecBufferInfo& info) {
                if (outputStopped || info.presentationTimeUs < firstUs) return;
                auto& previousUs = isVideo ? previousVideoUs : previousAudioUs;
                AMediaCodecBufferInfo i = info;
                i.presentationTimeUs -= firstUs;
                if (!limits.FitsPayload(bytes, info.size)) {
                    StopWriting(Error::FileSizeLimitReached, "The file size limit was reached.");
                    return;
                }
                if (!limits.FitsTime(i.presentationTimeUs, previousUs)) {
                    StopWriting(Error::DurationLimitReached, "The duration limit was reached.");
                    return;
                }
                const int track = isVideo ? videoTrack : audioTrack;
                if (AMediaMuxer_writeSampleData(muxer, std::size_t(track), data, &i) != AMEDIA_OK) {
                    StopWriting(OutputError(Error::RecorderError), "The muxer cannot write the sample.");
                    return;
                }
                previousUs = i.presentationTimeUs;
                if (isVideo) videoWritten = true;
                bytes += info.size;
                lastUs = std::max(lastUs, i.presentationTimeUs);
                if (!isVideo) return;
                const auto st = Stats();
                const bool first = !reportedStart;
                reportedStart = true;
                main->PostFromAnyThread([cb = callbacks.onStarted, status = callbacks.onStatus, st, first]() mutable {
                    if (first && cb) cb();
                    if (status) status(st);
                });
                // Recorder samples free space again only after it spends the known headroom.
                if (storage.NeedsRefresh(bytes) && !storage.Update(AvailableBytes()))
                    StopWriting(Error::InsufficientStorage, "Not enough storage to record.");
            }
            bool PrepareMuxer() {
                // The first sample batch already fits. An empty recording must not touch a
                // caller's existing file or create a pending row. A borrowed FD was dup'd at start.
                bool storageFull = false;
                if (config.mediaStore) {
                    pendingVideoUri = InsertRecordingVideo(*config.mediaStore, storageFull);
                    if (!pendingVideoUri.empty()) fd = OpenRecordingVideo(pendingVideoUri, storageFull);
                } else if (fd < 0) {
                    const auto parent = std::filesystem::path(config.file).parent_path();
                    std::error_code mkdirError;
                    if (!parent.empty()) std::filesystem::create_directories(parent, mkdirError);
                    if (!storage.Update(AvailableBytes())) {
                        StopWriting(Error::InsufficientStorage, "Not enough storage to record.");
                        return false;
                    }
                    fd = open(config.file.c_str(), O_CREAT | O_TRUNC | O_RDWR | O_CLOEXEC, 0644);
                    if (fd < 0) storageFull = errno == ENOSPC || errno == EDQUOT ||
                        mkdirError == std::errc::no_space_on_device;
                    openedFile = fd >= 0;
                }
                if (fd < 0 || !(muxer = AMediaMuxer_new(fd, config.format.container == media::RecordingContainer::WebM
                        ? AMEDIAMUXER_OUTPUT_FORMAT_WEBM : AMEDIAMUXER_OUTPUT_FORMAT_MPEG_4))) {
                    StopWriting(OutputError(Error::InvalidOutputOptions, storageFull), "The recording destination cannot be opened.");
                    return false;
                }
                if (config.orientationHint) AMediaMuxer_setOrientationHint(muxer, config.orientationHint);
                // Only MP4 has a place for the coordinates.
                if (const auto& loc = config.location; loc && config.format.container == media::RecordingContainer::Mpeg4 &&
                    AMediaMuxer_setLocation(muxer, float(loc->latitude), float(loc->longitude)) != AMEDIA_OK) {
                    StopWriting(Error::InvalidOutputOptions, "The muxer cannot store the recording coordinates.");
                    return false;
                }
                return true;
            }
            void StartMuxerIfReady() {
                // Under muxMutex. Don't start with an empty track if the first batch cannot fit.
                if (started || stopping || outputStopped || !videoFormat || !pendingVideo ||
                    (audioEnabled && (!audioFormat || pendingAudio.empty()))) return;
                firstUs = pendingVideo->info.presentationTimeUs;
                std::int64_t firstBytes = pendingVideo->info.size;
                for (const auto& a : pendingAudio)
                    if (a.info.presentationTimeUs >= firstUs) firstBytes += a.info.size;
                if (!limits.FitsPayload(0, firstBytes)) {
                    StopWriting(Error::FileSizeLimitReached, "The initial samples exceed the file size limit.");
                    return;
                }
                // Once an accepted first batch opens the destination, finish writing it even
                // if Stop arrives while the provider is opening the file.
                if (!PrepareMuxer()) return;
                // Recorder registers video before audio, independent of callback order.
                videoTrack = int(AMediaMuxer_addTrack(muxer, videoFormat.get()));
                if (videoTrack >= 0 && audioEnabled) audioTrack = int(AMediaMuxer_addTrack(muxer, audioFormat.get()));
                if (videoTrack < 0 || (audioEnabled && audioTrack < 0)) {
                    StopWriting(Error::RecorderError, "The muxer cannot add an encoder track.");
                    return;
                }
                videoFormat.reset();
                audioFormat.reset();
                if (AMediaMuxer_start(muxer) != AMEDIA_OK) {
                    StopWriting(OutputError(Error::RecorderError), "The muxer cannot start.");
                    return;
                }
                started = true;
                WriteLocked(true, pendingVideo->data.data(), pendingVideo->info);
                for (auto& a : pendingAudio) {
                    if (outputStopped) break;
                    WriteLocked(false, a.data.data(), a.info);
                }
                pendingVideo.reset();
                pendingAudio.clear();
            }
            void SetOutputFormat(AMediaCodec* codec, bool isVideo) {
                std::lock_guard lock(muxMutex);
                if (outputStopped || started || stopping) return;
                auto& format = isVideo ? videoFormat : audioFormat;
                format.reset(AMediaCodec_getOutputFormat(codec));
                if (!format) {
                    StopWriting(Error::RecorderError, "The encoder has no output format.");
                    return;
                }
                if (std::int32_t delay = 0; !isVideo && audioDelay && AMediaFormat_getInt32(format.get(), AMEDIAFORMAT_KEY_ENCODER_DELAY, &delay)) {
                    std::int32_t rate = 0;
                    const bool hasRate = AMediaFormat_getInt32(format.get(), AMEDIAFORMAT_KEY_SAMPLE_RATE, &rate);
                    if (audioDelay->Reported(delay, hasRate ? std::optional<int>(rate) : std::nullopt))
                        AMediaFormat_setInt32(format.get(), AMEDIAFORMAT_KEY_ENCODER_DELAY, 0);
                }
                if (isVideo && config.hdrEncoder) {
                    const auto& hdr = *config.hdrEncoder;
                    const char* mime = nullptr;
                    std::int32_t color = 0, transfer = 0;
                    if (!AMediaFormat_getString(format.get(), AMEDIAFORMAT_KEY_MIME, &mime) || !mime || hdr.mime != mime ||
                        !AMediaFormat_getInt32(format.get(), AMEDIAFORMAT_KEY_COLOR_STANDARD, &color) || color != HdrColorStandard(hdr.range) ||
                        !AMediaFormat_getInt32(format.get(), AMEDIAFORMAT_KEY_COLOR_TRANSFER, &transfer) || transfer != HdrColorTransfer(hdr.range)) {
                        StopWriting(Error::RecorderError, "The encoder did not produce the negotiated HDR output format.");
                        return;
                    }
                }
                StartMuxerIfReady();
            }
            enum class DrainResult { Idle, Progress, End };
            DrainResult Drain(AMediaCodec* codec, bool isVideo, std::int64_t timeoutUs) {
                if (!CodecCanRun()) return DrainResult::End;
                AMediaCodecBufferInfo info{};
                const ssize_t index = AMediaCodec_dequeueOutputBuffer(codec, &info, timeoutUs);
                if (index == AMEDIACODEC_INFO_TRY_AGAIN_LATER) return DrainResult::Idle;
                if (index == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) return DrainResult::Progress;
                if (index == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                    SetOutputFormat(codec, isVideo);
                    return DrainResult::Progress;
                }
                if (index < 0) {
                    if (index != AMEDIA_ERROR_END_OF_STREAM || !stopping)
                        FailCodec(isVideo ? "The video encoder could not dequeue an output buffer." :
                                           "The audio encoder could not dequeue an output buffer.");
                    return DrainResult::End;
                }
                const bool sample = info.size > 0 && !(info.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG);
                std::size_t capacity = 0;
                const auto data = sample ? AMediaCodec_getOutputBuffer(codec, std::size_t(index), &capacity) : nullptr;
                const bool invalid = info.size < 0 || info.offset < 0 || (sample && !data);
                if (sample && !invalid) {
                    if (!isVideo && audioDelay) info.presentationTimeUs = audioDelay->Output(info.presentationTimeUs);
                    Write(isVideo, data, info);
                }
                const auto released = AMediaCodec_releaseOutputBuffer(codec, std::size_t(index), false);
                if (invalid || released != AMEDIA_OK) {
                    FailCodec(isVideo ? "The video encoder returned an unreadable output buffer." :
                                       "The audio encoder returned an unreadable output buffer.");
                    return DrainResult::End;
                }
                if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) {
                    if (!stopping) FailCodec("An encoder ended before the recording stopped.");
                    return DrainResult::End;
                }
                return DrainResult::Progress;
            }

            void VideoLoop() {
                while (Drain(video, true, 10'000) != DrainResult::End) {}
            }
            // The microphone (AudioSource: CAMCORDER, 16-bit PCM), started.
            bool OpenMicrophone() {
                AAudioStreamBuilder* b = nullptr;
                if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return false;
                AAudioStreamBuilder_setDirection(b, AAUDIO_DIRECTION_INPUT);
                AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_I16);
                AAudioStreamBuilder_setSampleRate(b, config.sampleRate);
                AAudioStreamBuilder_setChannelCount(b, config.channels);
                AAudioStreamBuilder_setInputPreset(b, AAUDIO_INPUT_PRESET_CAMCORDER);
                if (AAudioStreamBuilder_openStream(b, &mic) != AAUDIO_OK) mic = nullptr;
                AAudioStreamBuilder_delete(b);
                if (mic && (AAudioStream_getSampleRate(mic) != config.sampleRate || AAudioStream_getChannelCount(mic) != config.channels))
                    AAudioStream_close(std::exchange(mic, nullptr));
                if (mic && AAudioStream_requestStart(mic) != AAUDIO_OK) AAudioStream_close(std::exchange(mic, nullptr));
                return mic != nullptr;
            }
            void CaptureAudio() {
                const int frames = config.sampleRate / 50;   // 20 ms
                media::detail::RecordingAudioClock captureClock;
                std::int64_t framesRead = 0;
                while (!stopping && !codecFailed) {
                    auto packet = audioQueue.Acquire(std::size_t(frames * config.channels));
                    auto& buffer = packet.pcm;
                    const aaudio_result_t n = mic ? AAudioStream_read(mic, buffer.data(), frames, 100'000'000) : AAUDIO_ERROR_DISCONNECTED;
                    if (n < 0) {
                        audioState = media::RecordingStats::AudioState::SourceError;
                        // Not spinning while the error lasts.
                        std::this_thread::sleep_for(std::chrono::milliseconds(mic ? 20 : 100));
                        // A change of microphone (a headset plugged in) ends an AAudio stream, which
                        // AudioRecord would move by itself: open one on the new device.
                        if (!stopping && !codecFailed && (n == AAUDIO_ERROR_DISCONNECTED || !mic)) {
                            if (mic) AAudioStream_close(std::exchange(mic, nullptr));
                            if (OpenMicrophone()) {
                                captureClock = {};
                                framesRead = 0;
                                audioState = muted.load() ? media::RecordingStats::AudioState::Muted : media::RecordingStats::AudioState::Active;
                            }
                        }
                    }
                    if (n > 0) {
                        // The time of the first frame read: the stream's timestamp mapped to it.
                        std::int64_t position = 0, timeNs = 0;
                        const bool available = captureClock.UseTimestamp() &&
                            AAudioStream_getTimestamp(mic, clock, &position, &timeNs) == AAUDIO_OK;
                        const auto us = captureClock.PresentationNs(ClockNs(clock), framesRead, config.sampleRate,
                            available, position, timeNs) / 1000;
                        framesRead += n;
                        int peak = 0;
                        for (aaudio_result_t i = 0; i < n * config.channels; ++i) peak = std::max(peak, std::abs(int(buffer[std::size_t(i)])));
                        amplitude = std::min(peak, 32767);
                        if (muted.load()) std::fill(buffer.begin(), buffer.begin() + n * config.channels, 0);
                        buffer.resize(std::size_t(n) * config.channels);
                        packet.timeUs = PresentationTime(us);
                        audioQueue.Push(std::move(packet));
                    } else audioQueue.Recycle(std::move(packet));
                }
                audioQueue.Close();
            }
            void AudioLoop() {
                bool failed = false;
                while (!codecFailed) {
                    auto packet = audioQueue.Take();
                    if (!packet) break;
                    const auto pcm = std::as_bytes(std::span(packet->pcm));
                    if (!processing.Operational()) Feed(reinterpret_cast<const std::uint8_t*>(pcm.data()), pcm.size(), packet->timeUs, false);
                    else if (!failed) try {
                        processing.Process(pcm, packet->timeUs, [&](std::span<const std::byte> out, std::int64_t us) {
                            Feed(reinterpret_cast<const std::uint8_t*>(out.data()), out.size(), us, false);
                        });
                    } catch (const std::exception& e) {
                        // The recording goes on with the sound it has.
                        failed = true;
                        __android_log_print(ANDROID_LOG_ERROR, "kiln", "camera: audio processor: %s", e.what());
                        audioState = media::RecordingStats::AudioState::SourceError;
                        std::lock_guard lock(muxMutex);
                        if (!started) {
                            audioEnabled = false;
                            StartMuxerIfReady();
                        }
                    }
                    audioQueue.Recycle(std::move(*packet));
                    while (Drain(audio, false, 0) == DrainResult::Progress) {}
                }
                if (Feed(nullptr, 0, PresentationTime(NowUs()), true))
                    while (Drain(audio, false, 10'000) != DrainResult::End) {}
                if (processing.Operational()) try { processing.Reset(); }
                catch (const std::exception& e) { __android_log_print(ANDROID_LOG_ERROR, "kiln", "camera: audio processor: %s", e.what()); }
            }
            bool Feed(const std::uint8_t* pcm, std::size_t length, std::int64_t us, bool end) {
                using Step = media::detail::RecordingCodecInputStep;
                using State = Step::State;
                return media::detail::QueueRecordingCodecInput(length, end, [&](std::size_t offset, std::size_t remaining, bool final) -> Step {
                    if (!CodecCanRun()) return {State::Stopped};
                    const ssize_t index = AMediaCodec_dequeueInputBuffer(audio, 10'000);
                    if (index == AMEDIACODEC_INFO_TRY_AGAIN_LATER) {
                        if ((stopping && !final) || Drain(audio, false, 0) == DrainResult::End) return {State::Stopped};
                        return {State::Retry};
                    }
                    if (index < 0) {
                        FailCodec("The audio encoder could not dequeue an input buffer.");
                        return {State::Stopped};
                    }
                    std::size_t n = 0;
                    if (remaining) {
                        std::size_t capacity = 0;
                        auto* in = AMediaCodec_getInputBuffer(audio, std::size_t(index), &capacity);
                        if (!in || !capacity) {
                            FailCodec("The audio encoder returned an unwritable input buffer.");
                            return {State::Stopped};
                        }
                        n = std::min(capacity, remaining);
                        std::memcpy(in, pcm + offset, n);
                    }
                    const std::int64_t t = us + std::int64_t(offset / (2 * encoded.channels)) * 1'000'000 / encoded.sampleRate;
                    if (AMediaCodec_queueInputBuffer(audio, std::size_t(index), 0, n, std::uint64_t(t),
                            final && n == remaining ? AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM : 0) != AMEDIA_OK) {
                        FailCodec("The audio encoder rejected an input buffer.");
                        return {State::Stopped};
                    }
                    if (n && audioDelay) audioDelay->Input(t);
                    return {State::Queued, n};
                });
            }

            ~Recorder() {
                if (processor) processor->Close();
                if (video) AMediaCodec_delete(video);
                if (audio) AMediaCodec_delete(audio);
                if (input) ANativeWindow_release(input);
                if (mic) AAudioStream_close(mic);
                if (muxer) AMediaMuxer_delete(muxer);
                if (fd >= 0) close(fd);
                if (!pendingVideoUri.empty()) FinishRecordingVideo(pendingVideoUri, false);
                if (openedFile) unlink(config.file.c_str());
            }
        };

        std::map<std::uint64_t, std::shared_ptr<Recorder>> g_Recorders;   // main thread
        std::uint64_t g_NextRecorder = 1;

        AMediaCodec* MakeEncoder(const char* mime, AMediaFormat* format, ANativeWindow** surface, const char* codecName = nullptr) {
            AMediaCodec* c = codecName ? AMediaCodec_createCodecByName(codecName) : AMediaCodec_createEncoderByType(mime);
            if (!c) return nullptr;
            if (AMediaCodec_configure(c, format, nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE) != AMEDIA_OK
                || (surface && AMediaCodec_createInputSurface(c, surface) != AMEDIA_OK) || AMediaCodec_start(c) != AMEDIA_OK) {
                AMediaCodec_delete(c);
                return nullptr;
            }
            return c;
        }

        // CameraX duplicates ParcelFileDescriptor at start; never let muxer cleanup close the
        // caller's descriptor. Reject pipes before the muxer tries to seek back to MP4 headers.
        int DuplicateRecordingDescriptor(int source) {
            const int fd = fcntl(source, F_DUPFD_CLOEXEC, 0);
            if (fd < 0) return -1;
            const int flags = fcntl(fd, F_GETFL);
            if (flags >= 0 && (flags & O_ACCMODE) != O_RDONLY && !(flags & O_APPEND) && lseek(fd, 0, SEEK_CUR) >= 0)
                return fd;
            close(fd);
            return -1;
        }

        // Query the encoder together with the exact existing targets, not a Cartesian product of
        // declared sizes. This NDK query is for stream feasibility; it cannot test stabilization
        // or other request parameters. Keep the live session untouched when no query is possible.
        media::CameraSessionSupport PreflightRecording(const Device& device, ANativeWindow* encoder) {
            using Support = media::CameraSessionSupport;
            const auto& output = device.lastOutputs;
            auto* analysis = device.analysis ? device.analysis->Window() : nullptr;
            if (!encoder || (output.jpegSize.width > 0 && !device.readerWindow) ||
                (output.analysisSize.width > 0 && !analysis)) return Support::Unknown;
            const auto& physical = output.physicalCameras;
            const auto streams = std::array{
                std::pair{ static_cast<ANativeWindow*>(output.preview.nativeWindow), &physical.preview },
                std::pair{ static_cast<ANativeWindow*>(output.secondaryPreview.nativeWindow), &physical.secondaryPreview },
                std::pair{ device.readerWindow, &physical.imageCapture },
                std::pair{ analysis, &physical.imageAnalysis },
                std::pair{ encoder, &physical.videoCapture },
            };
            struct QueryOutputs {
                std::array<ACaptureSessionOutput*, std::tuple_size_v<decltype(streams)>> surfaces{};
                ACaptureSessionOutputContainer* container = nullptr;
                ~QueryOutputs() {
                    if (container) ACaptureSessionOutputContainer_free(container);
                    for (auto* surface : surfaces) if (surface) ACaptureSessionOutput_free(surface);
                }
            } query;
            if (ACaptureSessionOutputContainer_create(&query.container) != ACAMERA_OK) return Support::Unknown;
            for (std::size_t i = 0; i < streams.size(); ++i) {
                const auto [window, route] = streams[i];
                if (!window) continue;
                auto*& surface = query.surfaces[i];
                if (CreateSessionOutput(window, *route, &surface) != ACAMERA_OK ||
                    ACaptureSessionOutputContainer_add(query.container, surface) != ACAMERA_OK)
                    return Support::Unknown;
            }
            const auto result = ACameraDevice_isSessionConfigurationSupported(device.device, query.container);
            if (result == ACAMERA_OK) return Support::Supported;
            if (result == ACAMERA_ERROR_STREAM_CONFIGURE_FAIL) return Support::Unsupported;
            return Support::Unknown;
        }

        auto RecorderBufferTransforms(const media::RecordingConfig& config, bool mirrored) {
            media::detail::CameraLayerTransforms transforms{};
            transforms[0] = media::detail::RecordingBufferTransform(config.pixelRotation, config.orientationHint, config.sensorCrop, mirrored);
            return transforms;
        }

        auto RecorderSharedTransforms(const media::RecordingConfig& config, bool mirrored) {
            auto transforms = config.encoderTransforms;
            const auto axes = media::detail::RecordingBufferTransform(0, config.orientationHint, {}, mirrored);
            transforms[0].mirror = axes.mirror;
            transforms[0].mirrorVertically = axes.mirrorVertically;
            return transforms;
        }

        auto MatchSensorClock(const std::shared_ptr<Recorder>& r) {
            return [weak = std::weak_ptr(r)](std::int64_t sensorNs, bool realtime) {
                const auto recorder = weak.lock();
                if (!recorder) return false;
                const auto now = SystemClocks();
                // REALTIME means elapsedRealtimeNanos. Anchor UNKNOWN to this attachment.
                const auto mapped = realtime ? sensorNs / 1000 - (now.realtimeUs - now.uptimeUs) : now.uptimeUs;
                std::lock_guard lock(recorder->muxMutex);
                if (!recorder->directStarts) return false;
                recorder->directStarts->Started(sensorNs, mapped);
                return true;
            };
        }

        bool AttachDirectEncoder(const std::shared_ptr<Recorder>& r, std::uint64_t camera) {
            // The processor forwards the SurfaceTexture's sensor time even on API 31/32,
            // which cannot request a monotonic output timestamp base.
            const bool viewport = !r->config.sensorCrop.Empty();
            const int transform = r->processor ? 0 : media::detail::PackCameraLayerOrientation(
                RecorderBufferTransforms(r->config, r->config.displayMirrored)[0]);
            const bool sensorClock = r->config.persistent || UsesSensorRecordingClock(camera) || viewport || transform != 0;
            SensorVideoSource source{ .recording = r->id, .persistent = r->config.persistent };
            if (sensorClock) source.started = MatchSensorClock(r);
            const bool processedTarget = bool(r->processor);
            const auto sensorSize = viewport ? r->config.sensorInputSize : r->config.size;
            // Keep the codec sink and app processor together until the last Camera2
            // producer releases the input, even if the file has already finalized.
            if (!SetDirectVideoEncoder(camera, { .nativeWindow = r->CameraTarget() }, sensorSize, [id = r->id] {
                    StopRecording(id, media::VideoRecordEvent::Error::RecorderError);
                }, sensorClock || processedTarget ? &source : nullptr, processedTarget, r->processor ? r : nullptr,
                transform, processedTarget ? ui::IntRect{} : r->config.sensorCrop)) return false;
            r->sourceReleased = std::move(source.released);
            if (sensorClock) {
                std::lock_guard lock(r->muxMutex);
                r->videoAttached = true;
                r->timebase.reset();
                r->directStarts.emplace();
            }
            return true;
        }

        const auto& RecordingProfiles() {
            static const auto cls = jvm::FindClass("dev/kiln/KilnCameraRecordingProfile");
            return cls;
        }
        std::vector<std::string> RecordingStrings(JNIEnv* env, jobject array) {
            std::vector<std::string> out;
            auto* strings = static_cast<jobjectArray>(array);
            for (jsize i = 0, n = strings ? env->GetArrayLength(strings) : 0; i < n; ++i) {
                const jvm::Local<jstring> line(static_cast<jstring>(env->GetObjectArrayElement(strings, i)), env);
                out.push_back(jvm::ToString(env, line.get()));
            }
            jvm::Check(env);
            return out;
        }

        std::optional<media::RecordingProfile> QueryRecordingProfile(const std::string& cameraId, ui::IntSize size) {
            try {
                auto* env = jvm::Env();
                const auto& cls = RecordingProfiles();
                const auto query = jvm::detail::StaticMethod(env, cls.get(), "query", "(Ljava/lang/String;II)[Ljava/lang/String;");
                const auto id = jvm::ToJava(env, cameraId);
                const jvm::Local<jobject> data(env->CallStaticObjectMethod(
                    cls.get(), query, id.get(), jint(size.width), jint(size.height)), env);
                jvm::Check(env);
                if (!data) return std::nullopt;
                media::RecordingProfile out;
                for (const auto& line : RecordingStrings(env, data.get())) {
                    std::vector<std::string> f;
                    std::stringstream fields(line);
                    for (std::string field; std::getline(fields, field, ',');) f.push_back(field);
                    const auto number = [&](std::size_t i) { return i < f.size() ? std::atoi(f[i].c_str()) : 0; };
                    if (f[0] == "f" && number(1)) out.container = number(1) == 2 ? media::RecordingContainer::WebM : media::RecordingContainer::Mpeg4;
                    else if (f[0] == "v") out.video.push_back({ f[1], number(2), number(3), number(4), number(5), number(6) != 0 });
                    else if (f[0] == "a") out.audio.push_back({ f[1], number(2), number(3), number(4), number(5) });
                }
                return out;
            } catch (const std::exception&) { return std::nullopt; }
        }

        std::vector<std::uint8_t> EncodeJpeg(const gfx::ImageBitmap& image, int quality) {
            const AndroidBitmapInfo info{ .width = std::uint32_t(image.Width()), .height = std::uint32_t(image.Height()),
                .stride = std::uint32_t(image.Width()) * 4, .format = ANDROID_BITMAP_FORMAT_RGBA_8888, .flags = ANDROID_BITMAP_FLAGS_ALPHA_OPAQUE };
            std::vector<std::uint8_t> out;
            const int result = AndroidBitmap_compress(&info, ADATASPACE_SRGB, image.Pixels(), ANDROID_BITMAP_COMPRESS_FORMAT_JPEG, quality, &out,
                [](void* to, const void* data, std::size_t size) {
                    const auto* bytes = static_cast<const std::uint8_t*>(data);
                    static_cast<std::vector<std::uint8_t>*>(to)->insert(static_cast<std::vector<std::uint8_t>*>(to)->end(), bytes, bytes + size);
                    return true;
                });
            return result == ANDROID_BITMAP_RESULT_SUCCESS ? out : std::vector<std::uint8_t>{};
        }

        // The device's encoders don't change while the app runs.
        const media::detail::RecordingEncoders& Encoders() {
            static const auto found = [] {
                media::detail::RecordingEncoders out;
                out.apiLevel = android_get_device_api_level();
                try {
                    auto* env = jvm::Env();
                    const auto& cls = RecordingProfiles();
                    const auto query = jvm::detail::StaticMethod(env, cls.get(), "encoders", "()[Ljava/lang/String;");
                    const jvm::Local<jobject> data(env->CallStaticObjectMethod(cls.get(), query), env);
                    jvm::Check(env);
                    for (const auto& line : RecordingStrings(env, data.get()))
                        (line[0] == 'a' ? out.audio : line[0] == 'h' ? out.hardwareVideo : out.video).push_back(line.substr(1));
                } catch (const std::exception& e) { __android_log_print(ANDROID_LOG_ERROR, "kiln", "camera: encoders: %s", e.what()); }
                return out;
            }();
            return found;
        }

        std::vector<std::uint8_t> CropUltraHdrJpeg(std::span<const std::uint8_t> jpeg, ui::IntRect crop, int quality) {
            auto* env = jvm::Env();
            static const auto cls = jvm::FindClass("dev/kiln/KilnCameraJpegCrop");
            const auto method = jvm::detail::StaticMethod(env, cls.get(), "cropUltraHdr", "([BIIIII)[B");
            const jvm::Local<jbyteArray> source(env->NewByteArray(jsize(jpeg.size())), env);
            jvm::Check(env);
            env->SetByteArrayRegion(source.get(), 0, jsize(jpeg.size()), reinterpret_cast<const jbyte*>(jpeg.data()));
            jvm::Check(env);
            const jvm::Local<jbyteArray> out(static_cast<jbyteArray>(env->CallStaticObjectMethod(cls.get(), method, source.get(),
                jint(crop.left), jint(crop.top), jint(crop.right), jint(crop.bottom), jint(quality))), env);
            jvm::Check(env);
            if (!out) return {};
            std::vector<std::uint8_t> bytes(std::size_t(env->GetArrayLength(out.get())));
            env->GetByteArrayRegion(out.get(), 0, jsize(bytes.size()), reinterpret_cast<jbyte*>(bytes.data()));
            jvm::Check(env);
            return bytes;
        }

        bool EncodesVideoSize(const std::string& mime, ui::IntSize size) {
            try {
                auto* env = jvm::Env();
                const auto& cls = RecordingProfiles();
                const auto query = jvm::detail::StaticMethod(env, cls.get(), "encodesSize", "(Ljava/lang/String;II)Z");
                const auto type = jvm::ToJava(env, mime);
                const bool takes = env->CallStaticBooleanMethod(cls.get(), query, type.get(), jint(size.width), jint(size.height));
                jvm::Check(env);
                return takes;
            } catch (const std::exception&) { return false; }
        }

        std::optional<media::CameraHost::RecordingCropEncoder> SelectNamedRecordingCrop(std::string_view mime, std::string_view codec,
                ui::IntSize desired, ui::IntSize maximum, int frameRate) {
            try {
                auto* env = jvm::Env();
                static const auto cls = jvm::FindClass("dev/kiln/KilnCameraRecordingCrop");
                const auto query = jvm::detail::StaticMethod(env, cls.get(), "select", "(Ljava/lang/String;Ljava/lang/String;IIIII)[Ljava/lang/String;");
                const auto type = jvm::ToJava(env, mime), encoder = jvm::ToJava(env, codec);
                const jvm::Local<jobject> data(env->CallStaticObjectMethod(cls.get(), query, type.get(), encoder.get(),
                    jint(desired.width), jint(desired.height), jint(maximum.width), jint(maximum.height), jint(frameRate)), env);
                jvm::Check(env);
                const auto parts = RecordingStrings(env, data.get());
                if (parts.size() == 3) return media::CameraHost::RecordingCropEncoder{parts[0], {std::atoi(parts[1].c_str()), std::atoi(parts[2].c_str())}};
            } catch (const std::exception& e) { __android_log_print(ANDROID_LOG_WARN, "kiln", "Camera viewport encoder selection: %s", e.what()); }
            return {};
        }

        std::uint64_t StartRecording(std::uint64_t camera, const media::RecordingConfig& config, media::RecordingCallbacks callbacks) {
            const auto d = Find(camera);
            const auto extClock = IsExtensionCamera(camera) ? ExtensionRecordingRealtime(camera, config.compositor.get()) : std::nullopt;
            const bool direct = IsDirectVideoCamera(camera);
            if ((!d || !d->device) && !extClock && !(direct && IsDirectVideoCameraOpen(camera))) return 0;
            if (config.hdrEncoder && !direct) return 0;
            auto r = std::make_shared<Recorder>();
            r->id = g_NextRecorder++;
            r->camera = camera;
            r->config = config;
            auto makeProcessor = [&] {
                auto size = config.sensorInputSize.width > 0 ? config.sensorInputSize : config.size;
                return CreateCameraCompositor(std::span(&size, 1), [id = r->id] {
                    StopRecording(id, media::VideoRecordEvent::Error::RecorderError);
                });
            };
            r->processor = config.processor;
            if (!direct && !config.compositor && !r->processor && config.displayMirrored) {
                r->processor = makeProcessor();
                const std::array layers{media::CameraCompositionSettings{}};
                if (!r->processor || !r->processor->Input(0).nativeWindow || !r->processor->SetComposition(layers)) return 0;
            }
            r->limits = { config.fileSizeLimitBytes, config.durationLimitMs };
            r->callbacks = std::move(callbacks);
            r->main = d ? d->main : &rt::Dispatcher::Main();
            // VideoCapture.resolveTimebase: composed frames keep the camera's clock, and those sent
            // straight to the encoder are on uptime. A direct session times its own frames.
            if (!direct || config.compositor) {
                const bool realtime = direct ? DirectVideoSensorRealtime(camera) : d ? d->realtimeTimestamps : extClock.value_or(false);
                r->timebase.emplace((config.compositor || r->processor) && realtime, InconsistentCameraTimebase());
            }
            r->muted = config.muted;
            const auto reject = [&](media::VideoRecordEvent::Error error, const char* message) {
                r->main->Post([failed = r->callbacks.onFinished, error, message] { if (failed) failed(error, message, {}); });
                return r->id;
            };
            if (config.fileDescriptor) {
                r->fd = DuplicateRecordingDescriptor(*config.fileDescriptor);
                r->config.fileDescriptor.reset();
                if (r->fd < 0)
                    return reject(media::VideoRecordEvent::Error::InvalidOutputOptions, "The recording descriptor must be writable and seekable.");
            }
            if (!r->storage.Update(r->AvailableBytes()))
                return reject(media::VideoRecordEvent::Error::InsufficientStorage, "Not enough storage to record.");
            // The video encoder (VideoEncoderConfig): a surface input, a key frame a second.
            AMediaFormat* vf = AMediaFormat_new();
            const auto* hdr = config.hdrEncoder ? &*config.hdrEncoder : nullptr;
            const char* mime = hdr ? hdr->mime.c_str() : config.format.videoMimeType.c_str();
            const char* codecName = hdr ? hdr->name.c_str() : config.viewportEncoder.empty() ? nullptr : config.viewportEncoder.c_str();
            AMediaFormat_setString(vf, AMEDIAFORMAT_KEY_MIME, mime);
            if (hdr) {
                AMediaFormat_setInt32(vf, AMEDIAFORMAT_KEY_PROFILE, hdr->codecProfile);
                AMediaFormat_setInt32(vf, AMEDIAFORMAT_KEY_COLOR_STANDARD, HdrColorStandard(hdr->range));
                AMediaFormat_setInt32(vf, AMEDIAFORMAT_KEY_COLOR_TRANSFER, HdrColorTransfer(hdr->range));
                AMediaFormat_setInt32(vf, AMEDIAFORMAT_KEY_COLOR_RANGE, media::stream::kColorRangeLimited);
            } else if (config.compositor || r->processor || config.displayMirrored || UsesSensorRecordingClock(camera) ||   // the latter: an SDR KilnCameraRecordingProcessor
                       UhdNeedsItsDataSpace(config.size)) {
                // Frames drawn by OpenGL carry no data space, and an encoder would guess one
                // (MediaCodecDefaultDataSpaceQuirk): BT.709, SDR video, limited range.
                AMediaFormat_setInt32(vf, AMEDIAFORMAT_KEY_COLOR_STANDARD, 1);
                AMediaFormat_setInt32(vf, AMEDIAFORMAT_KEY_COLOR_TRANSFER, 3);
                AMediaFormat_setInt32(vf, AMEDIAFORMAT_KEY_COLOR_RANGE, media::stream::kColorRangeLimited);
            }
            const bool sideways = config.pixelRotation % 180 != 0;
            AMediaFormat_setInt32(vf, AMEDIAFORMAT_KEY_WIDTH, sideways ? config.size.height : config.size.width);
            AMediaFormat_setInt32(vf, AMEDIAFORMAT_KEY_HEIGHT, sideways ? config.size.width : config.size.height);
            AMediaFormat_setInt32(vf, AMEDIAFORMAT_KEY_BIT_RATE, config.videoBitrate);
            AMediaFormat_setInt32(vf, AMEDIAFORMAT_KEY_FRAME_RATE, config.frameRate);
            if (config.captureFrameRate > config.frameRate) {
                // GraphicBufferSource scales video timestamps for the mismatched rates.
                AMediaFormat_setInt32(vf, AMEDIAFORMAT_KEY_CAPTURE_RATE, config.captureFrameRate);
                AMediaFormat_setInt32(vf, AMEDIAFORMAT_KEY_OPERATING_RATE, config.captureFrameRate);
                AMediaFormat_setInt32(vf, AMEDIAFORMAT_KEY_PRIORITY, 0);
            }
            AMediaFormat_setInt32(vf, AMEDIAFORMAT_KEY_I_FRAME_INTERVAL, 1);
            AMediaFormat_setInt32(vf, AMEDIAFORMAT_KEY_COLOR_FORMAT, 0x7F000789);   // COLOR_FormatSurface
            if (!hdr && config.format.videoProfile && config.format.videoProfile->codecProfile >= 0) {
                // The device's own profile; an encoder that refuses it picks one itself.
                AMediaFormat* profiled = AMediaFormat_new();
                AMediaFormat_copy(profiled, vf);
                AMediaFormat_setInt32(profiled, AMEDIAFORMAT_KEY_PROFILE, config.format.videoProfile->codecProfile);
                r->video = MakeEncoder(mime, profiled, &r->input, codecName);
                AMediaFormat_delete(profiled);
            }
            if (!r->video) r->video = MakeEncoder(mime, vf, &r->input, codecName);
            AMediaFormat_delete(vf);
            if (!r->video) {
                __android_log_print(ANDROID_LOG_ERROR, "kiln", "camera: no %s encoder for %dx%d", mime, config.size.width, config.size.height);
                return 0;
            }
            if (r->processor) {
                if (!r->processor->SetEncoder({ .nativeWindow = r->input }, RecorderBufferTransforms(config, config.displayMirrored)))
                    return reject(media::VideoRecordEvent::Error::RecorderError, "The recording's video processor cannot reach the encoder.");
            }
            if (d && !direct && !config.compositor && PreflightRecording(*d, r->CameraTarget()) == media::CameraSessionSupport::Unsupported)
                return reject(media::VideoRecordEvent::Error::RecorderError, "The camera does not support this encoder with its current outputs.");
            if (direct && !config.compositor && !AttachDirectEncoder(r, camera))
                return reject(media::VideoRecordEvent::Error::RecorderError, "The camera rejected the recording surfaces.");
            if (config.audio) {
                // The microphone, what the app makes of its sound, and the encoder for that.
                const std::string& mime = config.format.audioMimeType;
                r->processing = media::detail::AudioProcessingPipeline(config.audioProcessors);
                for (const auto& [channels, rate] : media::RecordingAudioCandidates(config.channels, config.sampleRate, config.fallbackChannels)) {
                    auto& chosen = r->config;
                    chosen.channels = channels;
                    chosen.sampleRate = rate;
                    if (!r->OpenMicrophone()) {
                        // 44.1 kHz mono is what every device records: without that there is no microphone.
                        if (channels == 1 && rate == 44100) break;
                        chosen.channels = 1;
                        chosen.sampleRate = 44100;
                        if (!r->OpenMicrophone()) break;
                        AAudioStream_close(std::exchange(r->mic, nullptr));
                        continue;
                    }
                    std::optional<media::PcmFormat> sound;
                    try { sound = r->processing.Configure({ rate, channels, media::PcmEncoding::Pcm16 }); }
                    catch (const std::exception& e) { __android_log_print(ANDROID_LOG_ERROR, "kiln", "camera: audio processor: %s", e.what()); }
                    if (!sound) {
                        AAudioStream_close(std::exchange(r->mic, nullptr));
                        continue;
                    }
                    r->encoded = *sound;
                    if (!chosen.audioBitrateChosen)
                        chosen.audioBitrate = int(double(config.audioBitrate) * sound->channels / config.channels * sound->sampleRate / config.sampleRate);
                    AMediaFormat* af = AMediaFormat_new();
                    AMediaFormat_setString(af, AMEDIAFORMAT_KEY_MIME, mime.c_str());
                    AMediaFormat_setInt32(af, AMEDIAFORMAT_KEY_SAMPLE_RATE, sound->sampleRate);
                    AMediaFormat_setInt32(af, AMEDIAFORMAT_KEY_CHANNEL_COUNT, sound->channels);
                    AMediaFormat_setInt32(af, AMEDIAFORMAT_KEY_BIT_RATE, chosen.audioBitrate);
                    const auto& declared = config.format.audioProfile;
                    const bool aac = mime == "audio/mp4a-latm";
                    if (const int profile = declared && declared->codecProfile >= 0 ? declared->codecProfile : aac ? 2 /* LC */ : -1; profile >= 0)
                        AMediaFormat_setInt32(af, aac ? AMEDIAFORMAT_KEY_AAC_PROFILE : AMEDIAFORMAT_KEY_PROFILE, profile);
                    r->audio = MakeEncoder(mime.c_str(), af, nullptr);
                    AMediaFormat_delete(af);
                    // An encoder can take an unsupported rate and quietly use another, which would
                    // play the sound at the wrong speed.
                    if (AMediaFormat* in = r->audio ? AMediaCodec_getInputFormat(r->audio) : nullptr) {
                        std::int32_t actualRate = sound->sampleRate, actualChannels = sound->channels;
                        AMediaFormat_getInt32(in, AMEDIAFORMAT_KEY_SAMPLE_RATE, &actualRate);
                        AMediaFormat_getInt32(in, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &actualChannels);
                        AMediaFormat_delete(in);
                        if (actualRate != sound->sampleRate || actualChannels != sound->channels) {
                            AMediaCodec_stop(r->audio);
                            AMediaCodec_delete(std::exchange(r->audio, nullptr));
                        }
                    }
                    if (r->audio) break;
                    AAudioStream_close(std::exchange(r->mic, nullptr));
                }
                if (char* name = nullptr; r->audio && AMediaCodec_getName(r->audio, &name) == AMEDIA_OK && name) {
                    r->audioDelay.emplace(name, r->encoded.sampleRate);
                    AMediaCodec_releaseName(r->audio, name);
                }
                r->audioEnabled = r->audio != nullptr;
                // AudioStats: the source failed, the recording goes on without it.
                r->audioState = r->audioEnabled ? (config.muted ? media::RecordingStats::AudioState::Muted : media::RecordingStats::AudioState::Active)
                                                : media::RecordingStats::AudioState::SourceError;
                if (!r->audioEnabled) __android_log_print(ANDROID_LOG_WARN, "kiln", "camera: recording without audio (no microphone)");
            }
            if (config.compositor) {
                // Both Camera2 sessions keep their existing processor inputs. The encoder
                // receives the composited output instead of a third camera target.
                if (!config.compositor->SetEncoder({ .nativeWindow = r->CameraTarget() }, RecorderSharedTransforms(config, config.displayMirrored))) return 0;
            } else if (!direct) {
                d->recordWindow = r->CameraTarget();
                d->recordingLease = std::make_shared<std::shared_ptr<Recorder>>(r);
                if (!Configure(camera, d->lastOutputs, d->settings, false)) {
                    d->recordWindow = nullptr;
                    d->recordingLease.reset();
                    Configure(camera, d->lastOutputs, d->settings);
                    return reject(media::VideoRecordEvent::Error::RecorderError, "The camera rejected the recording session.");
                }
            }
            r->videoThread = std::thread([r] { r->VideoLoop(); });
            if (r->audioEnabled) {
                r->microphoneThread = std::thread([r] { r->CaptureAudio(); });
                r->audioThread = std::thread([r] { r->AudioLoop(); });
            }
            g_Recorders[r->id] = r;
            return r->id;
        }

        void SetRecordingStamp(Device& device, std::shared_ptr<RecordingSourceStamp> stamp) {
            std::lock_guard lock(g_Mutex);
            device.recordingStamp = std::move(stamp);
        }

        // CameraGraphConfigProvider.shouldAbortCapturesOnStop, with DisableAbortCapturesOnStopQuirk's
        // devices: their camera crashes or stalls.
        bool AbortCapturesIsSafe() {
            static const bool safe = [] {
                if (android_get_device_api_level() < 30) return false;
                char manufacturer[PROP_VALUE_MAX]{}, brand[PROP_VALUE_MAX]{}, model[PROP_VALUE_MAX]{}, device[PROP_VALUE_MAX]{};
                __system_property_get("ro.product.manufacturer", manufacturer);
                __system_property_get("ro.product.brand", brand);
                __system_property_get("ro.product.model", model);
                __system_property_get("ro.product.device", device);
                const auto vendor = [&](const char* name) { return !strcasecmp(manufacturer, name) || !strcasecmp(brand, name); };
                const auto either = [&](const char* name) { return !strcasecmp(device, name) || !strcasecmp(model, name); };
                return !(vendor("tecno") || vendor("tecno-mobile") ||
                         (vendor("samsung") && (either("d2q") || either("a53x") || either("SC-53C") || either("SCG15") || !strncasecmp(model, "SM-A536", 7) ||
                                                either("a54x") || either("SC-53D") || either("SCG21") || !strncasecmp(model, "SM-A546", 7))) ||
                         (vendor("motorola") && (!strcasecmp(model, "moto e13") || !strcasecmp(device, "sabahl"))) ||
                         (vendor("poco") && !strcasecmp(model, "M2102J20SG")) ||
                         (vendor("xiaomi") && (!strcasecmp(device, "rothko") || !strcasecmp(device, "popsicle"))) ||
                         (vendor("realme") && !strcasecmp(model, "RMX3762")));
            }();
            return safe;
        }

        void RetireRecordingProducer(Recorder& recorder, const std::shared_ptr<void>& lease) {
            if (!lease) return;
            recorder.sourceReleased = [producer = std::weak_ptr(lease)](std::uint64_t) { return producer.expired(); };
        }

        bool BindRecordingSource(std::uint64_t id, std::uint64_t camera) {
            auto it = g_Recorders.find(id);
            if (it == g_Recorders.end() || !it->second->config.persistent || it->second->stopping) return false;
            auto& r = *it->second;
            if (r.camera == camera) return true;
            if (!camera) {
                if (IsDirectVideoCamera(r.camera) && !SetDirectVideoEncoder(r.camera, {})) return false;
                r.SetVideoSource(false);
                if (auto old = Find(r.camera); old && old->recordWindow == r.CameraTarget()) {
                    old->recordWindow = nullptr;
                    RetireRecordingProducer(r, old->recordingLease);
                    old->recordingLease.reset();
                    SetRecordingStamp(*old, {});
                    if (old->session && AbortCapturesIsSafe()) ACameraCaptureSession_abortCaptures(old->session);
                    if (!Configure(r.camera, old->lastOutputs, old->settings, false)) old->CloseSession();
                }
                r.camera = 0;
                return true;
            }
            if (r.camera || (r.sourceReleased && !r.sourceReleased(camera))) return false;
            if (IsDirectVideoCamera(camera)) {
                if (!AttachDirectEncoder(it->second, camera)) return false;
                r.camera = camera;
                r.RequestKeyFrame();
                return true;
            }
            auto d = Find(camera);
            if (!d || !d->device || d->lost || d->recordWindow) return false;
            if (PreflightRecording(*d, r.CameraTarget()) == media::CameraSessionSupport::Unsupported) return false;
            auto stamp = std::make_shared<RecordingSourceStamp>();
            stamp->realtime = d->realtimeTimestamps;
            SetRecordingStamp(*d, stamp);
            d->recordWindow = r.CameraTarget();
            d->recordingLease = std::make_shared<std::shared_ptr<Recorder>>(it->second);
            if (!Configure(camera, d->lastOutputs, d->settings, false)) {
                d->recordWindow = nullptr;
                d->recordingLease.reset();
                SetRecordingStamp(*d, {});
                Configure(camera, d->lastOutputs, d->settings);
                return false;
            }
            r.camera = camera;
            r.sourceReleased = {};
            r.SetVideoSource(true, std::move(stamp));
            r.RequestKeyFrame();
            return true;
        }

        bool BindRecordingSourceWithGeometry(std::uint64_t id, std::uint64_t camera, const media::RecordingSourceGeometry& geometry) {
            const auto it = g_Recorders.find(id);
            if (it == g_Recorders.end() || !camera) return false;
            const auto r = it->second;
            if (!r->config.persistent || r->config.hdrEncoder || r->config.compositor || r->camera || r->stopping ||
                (r->sourceReleased && !r->sourceReleased(0))) return false;
            if (geometry.crop.Empty() || geometry.crop.left < 0 || geometry.crop.top < 0 ||
                geometry.crop.right > geometry.size.width || geometry.crop.bottom > geometry.size.height) return false;
            const auto oldProcessor = r->processor;
            const media::RecordingSourceGeometry old{r->config.sensorInputSize, r->config.sensorCrop,
                r->config.pixelRotation, r->config.displayMirrored};
            const auto oldSize = old.size.width > 0 ? old.size : r->config.size;
            auto stage = oldProcessor;
            if (!stage || oldSize != geometry.size) {
                stage = CreateCameraCompositor(std::span(&geometry.size, 1), [id] {
                    StopRecording(id, media::VideoRecordEvent::Error::RecorderError);
                });
                const std::array layers{media::CameraCompositionSettings{}};
                if (!stage || !stage->Input(0).nativeWindow || !stage->SetComposition(layers)) return false;
            }
            const ui::PlatformSurface sink{ .nativeWindow = r->input };
            const auto transforms = [&](const media::RecordingSourceGeometry& g) {
                media::detail::CameraLayerTransforms out{};
                out[0] = media::detail::RecordingBufferTransform(g.pixelRotation, r->config.orientationHint, g.crop, g.displayMirrored);
                return out;
            };
            const bool replace = stage != oldProcessor;
            if (replace && oldProcessor && !oldProcessor->SetEncoder({}, {})) return false;
            auto configure = [&](const media::RecordingSourceGeometry& g) {
                r->config.sensorInputSize = g.size;
                r->config.sensorCrop = g.crop;
                r->config.pixelRotation = g.pixelRotation;
                r->config.displayMirrored = g.displayMirrored;
            };
            if (stage->SetEncoder(sink, transforms(geometry))) {
                r->processor = stage;
                configure(geometry);
                if (BindRecordingSource(id, camera)) {
                    r->config.processor = stage;
                    if (replace && oldProcessor) oldProcessor->Close();
                    return true;
                }
            }
            if (replace) stage->Close();
            r->processor = oldProcessor;
            configure(old);
            if (oldProcessor && !oldProcessor->SetEncoder(sink, transforms(old)))
                StopRecording(id, media::VideoRecordEvent::Error::RecorderError);
            return false;
        }

        bool SetRecordingMirror(std::uint64_t id, bool mirrored) {
            const auto found = g_Recorders.find(id);
            if (found == g_Recorders.end() || found->second->stopping) return false;
            const auto r = found->second;
            if (r->config.displayMirrored == mirrored) return true;
            const auto transforms = RecorderBufferTransforms(r->config, mirrored);
            if (r->switchingMirror) {
                r->config.displayMirrored = mirrored; // The pending attach reads the latest transform.
                return true;
            }
            if (r->config.compositor) {
                if (!r->config.compositor->SetEncoder({.nativeWindow = r->input}, RecorderSharedTransforms(r->config, mirrored))) return false;
            } else if (r->processor) {
                if (!r->processor->SetEncoder({.nativeWindow = r->input}, transforms)) return false;
            } else if (IsDirectVideoCamera(r->camera)) {
                SensorVideoSource source{.recording = id, .started = MatchSensorClock(r)};
                const auto result = SetDirectVideoEncoderTransform(r->camera, media::detail::PackCameraLayerOrientation(transforms[0]), source);
                if (!result) return false;
                if (result == 2) {
                    {
                        std::lock_guard lock(r->muxMutex);
                        r->timebase.reset();
                        r->pendingVideo.reset();
                        r->directStarts.emplace();
                    }
                    r->mirrorJob = rt::Launch(*r->main, [](std::weak_ptr<Recorder> pending) -> rt::Task<> {
                        co_await rt::Delay(Recorder::kCodecDrainLimitUs / 1000);
                        const auto r = pending.lock();
                        if (!r || r->stopping) co_return;
                        bool waiting;
                        {
                            std::lock_guard lock(r->muxMutex);
                            waiting = r->directStarts.has_value();
                        }
                        if (waiting) StopRecording(r->id, media::VideoRecordEvent::Error::RecorderError);
                    }(r));
                }
            } else {
                const auto d = Find(r->camera);
                if (!d || !d->device || d->lost || d->recordWindow != r->input) return false;
                const auto size = r->config.size;
                auto processor = CreateCameraCompositor(std::span(&size, 1), [id] {
                    StopRecording(id, media::VideoRecordEvent::Error::RecorderError);
                });
                const std::array layers{media::CameraCompositionSettings{}};
                if (!processor || !processor->Input(0).nativeWindow || !processor->SetComposition(layers)) return false;
                auto* input = static_cast<ANativeWindow*>(processor->Input(0).nativeWindow);
                if (PreflightRecording(*d, input) == media::CameraSessionSupport::Unsupported) return false;
                const auto previous = std::exchange(d->recordingLease, std::make_shared<std::shared_ptr<Recorder>>(r));
                const auto retired = std::weak_ptr(previous);
                r->SetVideoSource(false);
                auto stamp = std::make_shared<RecordingSourceStamp>();
                stamp->realtime = d->realtimeTimestamps;
                SetRecordingStamp(*d, stamp);
                d->recordWindow = input;
                r->processor = std::move(processor);
                if (!Configure(r->camera, d->lastOutputs, d->settings, false)) {
                    // A failed replacement may have reached Camera2; leave its lease intact.
                    d->recordWindow = nullptr;
                    d->recordingLease.reset();
                    SetRecordingStamp(*d, {});
                    Configure(r->camera, d->lastOutputs, d->settings, false);
                    StopRecording(id, media::VideoRecordEvent::Error::RecorderError);
                    return false;
                }
                r->switchingMirror = true;
                const auto deadline = r->NowUs() + Recorder::kCodecDrainLimitUs;
                r->mirrorJob = rt::Launch(*r->main, [](std::weak_ptr<Recorder> weak, std::weak_ptr<void> retired,
                        std::shared_ptr<RecordingSourceStamp> stamp, std::int64_t deadline) -> rt::Task<> {
                    do {
                        co_await rt::Delay(10);
                        auto r = weak.lock();
                        if (!r || r->stopping || !r->switchingMirror) co_return;
                        if (r->NowUs() >= deadline) {
                            StopRecording(r->id, media::VideoRecordEvent::Error::RecorderError);
                            co_return;
                        }
                        if (!retired.expired()) continue;
                        r->switchingMirror = false;
                        if (!r->processor->SetEncoder({.nativeWindow = r->input}, RecorderBufferTransforms(r->config, r->config.displayMirrored))) {
                            StopRecording(r->id, media::VideoRecordEvent::Error::RecorderError);
                            co_return;
                        }
                        r->SetVideoSource(true, std::move(stamp));
                        r->RequestKeyFrame();
                        co_return;
                    } while (true);
                }(r, retired, std::move(stamp), deadline));
            }
            r->config.displayMirrored = mirrored;
            r->RequestKeyFrame();
            return true;
        }

        void PauseRecording(std::uint64_t id, bool paused) {
            auto it = g_Recorders.find(id);
            if (it == g_Recorders.end()) return;
            Recorder& r = *it->second;
            {
                std::lock_guard lock(r.timeMutex);
                if (paused == r.paused) return;
                r.paused = paused;
                const auto now = r.PresentationTime(r.NowUs());
                if (paused) r.pauseStartUs = now;
                else r.pauses.push_back({ r.pauseStartUs, now });
            }
            if (!paused) r.RequestKeyFrame();   // resume on a keyframe
        }
        void MuteRecording(std::uint64_t id, bool muted) {
            auto it = g_Recorders.find(id);
            if (it == g_Recorders.end()) return;
            it->second->muted = muted;
            if (it->second->audioEnabled)
                it->second->audioState = muted ? media::RecordingStats::AudioState::Muted : media::RecordingStats::AudioState::Active;
        }

        void FinishRecording(std::shared_ptr<Recorder> r, Recorder::Error reason);

        // Ends the recording: the camera stops feeding the encoder, the streams end, the file is
        // finished on a thread of its own, then onFinished runs on the main thread.
        void StopRecording(std::uint64_t id, media::VideoRecordEvent::Error reason) {
            auto it = g_Recorders.find(id);
            if (it == g_Recorders.end()) return;
            std::shared_ptr<Recorder> r = std::move(it->second);
            g_Recorders.erase(it);
            r->codecDrainDeadlineUs = r->NowUs() + Recorder::kCodecDrainLimitUs;
            r->stopping = true;
            r->mirrorJob.Cancel();
            const bool directHdrEffect = r->config.hdrEncoder && r->processor;
            if (r->processor && !directHdrEffect) r->processor->SetEncoder({}, {});
            if (r->config.compositor) {
                // Finish the last GL draw before ending or releasing the input surface.
                r->config.compositor->SetEncoder({}, {});
            } else if (IsDirectVideoCamera(r->camera)) {
                SetDirectVideoEncoder(r->camera, {});
            } else if (auto d = Find(r->camera); d && d->recordWindow == r->CameraTarget()) {
                d->recordWindow = nullptr;
                d->recordingLease.reset();
                SetRecordingStamp(*d, {});
                if (d->device) Configure(r->camera, d->lastOutputs, d->settings);
            }
            if (directHdrEffect) {
                // A custom processor owns the input, including its consumer. Retire the Camera2
                // graph and wait for the last session using it before asking the app to release it.
                // Don't wait on this looper: Camera2 posts its session-closed callbacks here.
                auto& dispatcher = *r->main;
                r->finishJob = rt::Launch(dispatcher, [](std::shared_ptr<Recorder> recorder, Recorder::Error error) -> rt::Task<> {
                    bool released = true;
                    while (recorder->sourceReleased && !recorder->sourceReleased(0)) {
                        if (recorder->NowUs() >= recorder->codecDrainDeadlineUs) {
                            recorder->FailCodec("The camera did not release the HDR effect input after stop.");
                            released = false;
                            break;
                        }
                        co_await rt::Delay(10);
                    }
                    recorder->sourceReleased = {};
                    // On a timeout, the Java producer still owns its input lease. It will
                    // stop the effect on onClosed even if codec finalization finishes first.
                    if (released) recorder->processor->SetEncoder({}, {});
                    FinishRecording(std::move(recorder), error);
                }(r, reason));
                return;
            }
            FinishRecording(std::move(r), reason);
        }

        void FinishRecording(std::shared_ptr<Recorder> r, Recorder::Error reason) {
            std::thread([r = std::move(r), reason] {
                if (!r->codecFailed && AMediaCodec_signalEndOfInputStream(r->video) != AMEDIA_OK)
                    r->FailCodec("The video encoder rejected end of stream.");
                if (r->videoThread.joinable()) r->videoThread.join();
                if (r->microphoneThread.joinable()) r->microphoneThread.join();
                if (r->audioThread.joinable()) r->audioThread.join();
                if (r->mic) AAudioStream_requestStop(r->mic);
                if (reason != media::VideoRecordEvent::Error::None && r->error == media::VideoRecordEvent::Error::None) {
                    r->error = reason;
                    r->errorMessage = reason == Recorder::Error::RecorderError ? "The camera rejected the recording session." : "The camera closed.";
                }
                bool kept = r->started && r->videoWritten && (!r->audioEnabled || r->previousAudioUs.has_value());
                if (r->started && AMediaMuxer_stop(r->muxer) != AMEDIA_OK) {
                    if (r->error == Recorder::Error::None) {
                        const auto error = r->OutputError(kept ? Recorder::Error::RecorderError : Recorder::Error::NoValidData);
                        r->error = error;
                        r->errorMessage = error == Recorder::Error::InsufficientStorage ? "Not enough storage to finish the video."
                            : error == Recorder::Error::NoValidData ? "No valid data was recorded." : "The muxer cannot finalize the video.";
                    }
                    kept = false;
                }
                if (r->muxer) AMediaMuxer_delete(std::exchange(r->muxer, nullptr));
                if (r->fd >= 0) close(std::exchange(r->fd, -1));
                auto error = r->error;
                std::string message = r->errorMessage;
                std::string outputUri;
                if (!r->pendingVideoUri.empty()) {
                    if (kept && FinishRecordingVideo(r->pendingVideoUri, true)) {
                        outputUri = std::exchange(r->pendingVideoUri, {});
                    } else {
                        if (kept) {
                            kept = false;
                            error = media::VideoRecordEvent::Error::RecorderError;
                            message = "The video could not be published to MediaStore.";
                        }
                        if (FinishRecordingVideo(r->pendingVideoUri, false)) r->pendingVideoUri.clear();
                    }
                } else if (r->openedFile) {
                    if (kept) outputUri = r->config.file;
                    else unlink(r->config.file.c_str());
                    r->openedFile = false;
                }
                if (!kept) {
                    if (error == media::VideoRecordEvent::Error::None) {
                        error = media::VideoRecordEvent::Error::NoValidData;
                        message = "No valid data was recorded.";
                    }
                }
                r->main->PostFromAnyThread([r, error, message = std::move(message), outputUri = std::move(outputUri)]() mutable {
                    if (r->callbacks.onFinalStats) r->callbacks.onFinalStats(r->Stats());
                    if (r->callbacks.onFinished) r->callbacks.onFinished(error, std::move(message), std::move(outputUri));
                    r.reset();   // the codecs go here, on the main thread
                });
            }).detach();
        }

        void Close(std::uint64_t handle) {
            std::shared_ptr<Device> d;
            {
                std::lock_guard lock(g_Mutex);
                auto it = g_Devices.find(handle);
                if (it == g_Devices.end()) return;
                d = std::move(it->second);
                g_Devices.erase(it);
            }
            // Ordinary recordings end with this source. Persistent recordings keep their
            // encoder/muxer/audio and become available to a later camera.
            std::vector<std::uint64_t> end;
            for (auto& [id, r] : g_Recorders) {
                if (r->camera != handle) continue;
                if (r->config.persistent) {
                    RetireRecordingProducer(*r, d->recordingLease);
                    r->SetVideoSource(false);
                    r->camera = 0;
                } else end.push_back(id);
            }
            d->recordWindow = nullptr;   // the device is gone from the map: nothing is reconfigured
            d->recordingLease.reset(); // the last configured session still retains it until onClosed
            SetRecordingStamp(*d, {});
            for (auto id : end) StopRecording(id, media::VideoRecordEvent::Error::SourceInactive);
            // Closing the session and device here (synchronously) frees the windows; callbacks
            // still in flight find no device, or a closed one.
            d->Shutdown();
        }
    }

    static std::vector<std::uint8_t> WriteStillExif(std::span<const std::uint8_t> bytes, int tag,
                                                    const std::optional<media::StillLocation>& location) {
        auto* env = jvm::Env();
        static const auto cls = jvm::FindClass("dev/kiln/KilnCameraStillExif");
        const auto rewrite = jvm::detail::StaticMethod(env, cls.get(), "rewrite", "([BILjava/lang/String;ZDDDDJ)[B");
        auto input = jvm::ToJava(env, bytes);
        auto provider = jvm::ToJava(env, location ? location->provider : std::string{});
        const auto none = std::numeric_limits<double>::quiet_NaN();
        jvm::Local<jbyteArray> result(static_cast<jbyteArray>(env->CallStaticObjectMethod(cls.get(), rewrite, input.get(), jint(tag),
            provider.get(), jboolean(location.has_value()), location ? location->latitude : 0.0, location ? location->longitude : 0.0,
            location ? location->altitudeMeters.value_or(none) : none, location ? location->speedMetersPerSecond.value_or(none) : none,
            jlong(location ? location->timeMillis.value_or(-1) : -1))), env);
        jvm::Check(env);
        return result ? jvm::ToBytes(env, result.get()) : std::vector<std::uint8_t>{};
    }

    void InstallCamera() {
        InstallCameraExtensionQuery();
        InstallCameraHighSpeedQuery();
        InstallCameraDynamicRangeQuery();
        InstallCameraSessionQuery();
        InstallHdrVideoQuery();
        InstallConcurrentCameraQuery();
        media::CameraHost h;
        h.cameras = ListCameras;
        h.mustPlayShutterSound = MustPlayAndroidShutterSound;
        h.intrinsicZoomRatio = AndroidIntrinsicZoomRatio;
        h.resolutionSizes = AndroidResolutionSizes;
        h.observeCameraIds = ObserveCameraIds;
        h.activeCameraResume = [] {
            // CameraPipe's active-resume exemption ends after Android 12L.
            return android_get_device_api_level() <= 32 &&
                lifecycle::ProcessLifecycleOwner::Get().GetLifecycle().CurrentState() == lifecycle::State::Resumed;
        };
        h.physicalCameras = PhysicalCameraInfos;
        h.open = Open;
        h.configure = [](std::uint64_t handle, const media::CameraOutputs& o, const media::CameraRequest& r) {
            if (IsExtensionCamera(handle)) return ConfigureExtensionCamera(handle, o, r);
            if (IsRawCamera(handle)) return ConfigureRawCamera(handle, o, r);
            const auto configure = [&](const media::CameraOutputs& outputs) {
                return IsDirectVideoCamera(handle) ? ConfigureDirectVideoCamera(handle, outputs, r) : Configure(handle, outputs, r);
            };
            if (o.meteringSize.width <= 0) return configure(o);
            AImageReader* raw = nullptr;
            const auto status = AImageReader_newWithUsage(o.meteringSize.width, o.meteringSize.height, AIMAGE_FORMAT_PRIVATE,
                AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE, 2, &raw);
            const std::shared_ptr<AImageReader> reader(raw, [](auto* r) { if (r) AImageReader_delete(r); });
            ANativeWindow* window = nullptr;
            AImageReader_ImageListener drain{nullptr, [](void*, AImageReader* r) {
                AImage* image = nullptr;
                if (AImageReader_acquireLatestImage(r, &image) == AMEDIA_OK && image) AImage_delete(image);
            }};
            if (status != AMEDIA_OK || !reader || AImageReader_getWindow(raw, &window) != AMEDIA_OK || !window ||
                AImageReader_setImageListener(raw, &drain) != AMEDIA_OK) return false;
            auto outputs = o;
            outputs.preview = {window};
            outputs.previewSize = o.meteringSize;
            outputs.physicalCameras.preview.clear();
            outputs.previewLease = reader;
            outputs.embeddedPreview = false;
            return configure(outputs);
        };
        h.meteringSizes = [](const std::string& id, int rate) -> std::vector<ui::IntSize> {
            try {
                auto* env = jvm::Env();
                static const auto cls = jvm::FindClass("dev/kiln/KilnCameraSessionQuery");
                const auto fn = jvm::detail::StaticMethod(env, cls.get(), "meteringSizes", "(Ljava/lang/String;I)[I");
                const auto camera = jvm::ToJava(env, id);
                jvm::Local<jintArray> row(static_cast<jintArray>(env->CallStaticObjectMethod(cls.get(), fn, camera.get(), jint(rate))), env);
                jvm::Check(env);
                if (!row) return {};
                const auto count = env->GetArrayLength(row.get());
                if (count != 2 && count != 4) return {};
                std::array<jint, 4> values{};
                env->GetIntArrayRegion(row.get(), 0, count, values.data());
                jvm::Check(env);
                std::vector<ui::IntSize> sizes;
                for (int i = 0; i < count; i += 2) sizes.push_back({values[i],values[i+1]});
                return sizes;
            } catch (const std::exception&) { return {}; }
        };
        h.setRequest = [](std::uint64_t handle, const media::CameraRequest& r) {
            if (IsExtensionCamera(handle)) UpdateExtensionRequest(handle, r);
            else if (IsDirectVideoCamera(handle)) UpdateDirectVideoRequest(handle, r);
            else if (IsRawCamera(handle)) UpdateRawCamera(handle, r);
            else SetRequest(handle, r);
        };
        h.trigger = [](std::uint64_t handle, const media::CameraRequest& r, media::CameraTrigger trigger) {
            if (IsExtensionCamera(handle)) TriggerExtensionRequest(handle, r, trigger);
            else if (IsDirectVideoCamera(handle)) UpdateDirectVideoRequest(handle, r, trigger);
            else if (IsRawCamera(handle)) UpdateRawCamera(handle, r, trigger);
            else Trigger(handle, r, trigger);
        };
        h.capture = [](std::uint64_t handle, const media::CameraRequest& r, int quality, int orientation, Done done) {
            if (IsDirectVideoCamera(handle)) CaptureRegularCameraJpeg(handle, r, quality, orientation, { .onJpeg = std::move(done) });
            else Capture(handle, r, quality, orientation, { .onJpeg = std::move(done) });
        };
        h.captureWithEvents = [](std::uint64_t handle, const media::CameraRequest& r, int quality, int orientation,
                                 media::CameraHost::StillCallbacks callbacks) {
            if (IsDirectVideoCamera(handle)) CaptureRegularCameraJpeg(handle, r, quality, orientation, std::move(callbacks));
            else Capture(handle, r, quality, orientation, std::move(callbacks));
        };
        h.captureExtension = CaptureExtensionCamera;
        h.close = [](std::uint64_t handle) {
            if (IsExtensionCamera(handle)) CloseExtensionCamera(handle);
            else if (IsDirectVideoCamera(handle)) CloseDirectVideoCamera(handle);
            else if (IsRawCamera(handle)) CloseRawCamera(handle);
            else Close(handle);
        };
        h.openExtension = OpenExtensionCamera;
        h.queryPostviewSizes = [](const std::string& id, media::ExtensionMode mode, ui::IntSize still, media::StillBufferFormat format)
                -> std::optional<media::CameraHost::PostviewSizes> {
            try {
                auto* env = jvm::Env();
                static const auto cls = jvm::FindClass("dev/kiln/KilnCameraExtensions");
                const auto get = jvm::detail::StaticMethod(env, cls.get(), "queryPostview", "(Ljava/lang/String;IIII)[I");
                const auto camera = jvm::ToJava(env,id);
                jvm::Local<jintArray> data(static_cast<jintArray>(env->CallStaticObjectMethod(cls.get(), get, camera.get(),
                    jint(mode), jint(still.width), jint(still.height), jint(format))), env);
                jvm::Check(env);
                if (!data) return {};
                std::vector<jint> values(static_cast<std::size_t>(env->GetArrayLength(data.get())));
                if (values.size() < 3 || values.size() % 2 == 0) return {};
                env->GetIntArrayRegion(data.get(),0,jsize(values.size()),values.data());
                jvm::Check(env);
                if (values[0] < 0 || values[0] > 2) return {};
                media::CameraHost::PostviewSizes out{media::StillBufferFormat(values[0]),{}};
                for (std::size_t i=1; i+1<values.size(); i+=2) if (values[i] > 0 && values[i+1] > 0)
                    out.sizes.push_back({values[i],values[i+1]});
                return out;
            } catch (const std::exception&) { return {}; }
        };
        h.openHighSpeed = OpenHighSpeedCamera;
        h.openHdrVideo = OpenHdrVideoCamera;
        h.openRegularPreview = OpenRegularPreviewCamera;
        h.supportsHlgDisplay = SupportsHlgDisplay;
        h.openHlgPreview = OpenHlgPreview;
        h.openRaw = OpenRawCamera;
        h.captureRaw = CaptureRawCamera;
        h.setExtensionStrength = SetExtensionStrength;
        h.realtimeCaptureLatency = RealtimeExtensionCaptureLatency;
        h.startRecording = StartRecording;
        h.recordingProfile = QueryRecordingProfile;
        h.encodeJpeg = EncodeJpeg;
        if (android_get_device_api_level() >= 34) h.cropUltraHdrJpeg = CropUltraHdrJpeg;
        h.recordingEncoders = [] { return Encoders(); };
        h.encodesVideoSize = EncodesVideoSize;
        h.selectRecordingCrop = [](auto mime, auto desired, auto maximum, int frameRate) {
            return SelectNamedRecordingCrop(mime, {}, desired, maximum, frameRate);
        };
        h.selectNamedRecordingCrop = SelectNamedRecordingCrop;
        h.pauseRecording = PauseRecording;
        h.muteRecording = MuteRecording;
        h.stopRecording = [](std::uint64_t id) { StopRecording(id); };
        h.bindRecordingSource = BindRecordingSource;
        h.bindRecordingSourceWithGeometry = BindRecordingSourceWithGeometry;
        h.setRecordingMirror = SetRecordingMirror;
        h.createCompositor = CreateCameraCompositor;
        h.createHdrPreviewCompositor = CreateHdrPreviewCompositor;
        h.saveStillMediaStore = StoreCameraStill;
        h.writeStillExif = WriteStillExif;
        h.supportsPreviewMirrorMode = [] { return android_get_device_api_level() >= 33; };
        InstallCameraOverlay();
        media::SetCameraHost(std::move(h));
    }

}

extern "C" void kiln_part_camera() { kiln::android::InstallCamera(); }
