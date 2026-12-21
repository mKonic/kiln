#include "AndroidCameraCompositor.h"

#include "kiln/Log.h"
#include "kiln/jvm/Jvm.h"

#include <android/native_window_jni.h>
#include <algorithm>
#include <array>
#include <bit>
#include <deque>
#include <map>

namespace kiln::android {
    namespace {
        struct Compositor;
        std::mutex g_Mutex;
        std::map<jlong, std::weak_ptr<Compositor>> g_Compositors;
        jlong g_Next = 1;  // camera dispatcher

        void JNICALL Failed(JNIEnv*, jclass, jlong handle);
        void JNICALL SnapshotTaken(JNIEnv* env, jclass, jlong handle, jobject pixels, jint width, jint height);

        jclass Bridge(JNIEnv* env) {
            static const auto bridge = [env] {
                auto cls = jvm::FindClass("dev/kiln/KilnCameraCompositor");
                const std::array callbacks{ JNINativeMethod{ "nativeError", "(J)V", reinterpret_cast<void*>(&Failed) },
                                            JNINativeMethod{ "nativeSnapshot", "(JLjava/nio/ByteBuffer;II)V", reinterpret_cast<void*>(&SnapshotTaken) } };
                const auto result = env->RegisterNatives(cls.get(), callbacks.data(), jint(callbacks.size()));
                jvm::Check(env);
                if (result != JNI_OK) throw std::runtime_error("Cannot register camera compositor callbacks");
                return cls;
            }();
            return bridge.get();
        }

        jvm::Local<jintArray> Ints(JNIEnv* env, std::span<const jint> values) {
            const auto count = jsize(values.size());
            jvm::Local<jintArray> array(env->NewIntArray(count), env);
            jvm::Check(env);
            env->SetIntArrayRegion(array.get(), 0, count, values.data());
            jvm::Check(env);
            return array;
        }

        struct Compositor final : media::detail::CameraCompositor {
            jlong handle = 0;
            std::size_t count = 0;
            rt::Dispatcher* dispatcher = nullptr;
            kiln::Function<void()> failed;
            jvm::Global<jobject> peer;
            std::array<ANativeWindow*, 2> inputs{};
            std::array<ANativeWindow*, 2> outputWindows{};
            std::array<jvm::Global<jobject>, 2> outputSurfaces;
            std::deque<SnapshotCallback> snapshots;   // in the order they were asked for
            bool closed = false;

            ~Compositor() override { Close(); }
            ui::PlatformSurface Input(int index) const override { return { inputs.at(index) }; }
            bool SetPreview(ui::PlatformSurface surface, const media::detail::CameraLayerTransforms& transforms) override {
                return SetOutput(0, surface, transforms);
            }
            bool SetTimestampedPreview(ui::PlatformSurface surface, const media::detail::CameraLayerTransforms& transforms) override {
                return SetOutput(0, surface, transforms, true);
            }
            bool SetEncoder(ui::PlatformSurface surface, const media::detail::CameraLayerTransforms& transforms) override {
                return SetOutput(1, surface, transforms);
            }
            bool SetOutput(int slot, ui::PlatformSurface surface, const media::detail::CameraLayerTransforms& transforms, bool timestamped = false) {
                if (closed) return !surface.nativeWindow;
                try {
                    auto* env = jvm::Env();
                    auto* window = static_cast<ANativeWindow*>(surface.nativeWindow);
                    const bool replace = window != outputWindows[slot];
                    if (window && window == outputWindows[1 - slot]) return false;
                    jvm::Local<jobject> local(replace && window ? ANativeWindow_toSurface(env, window) : nullptr, env);
                    jvm::Check(env);
                    if (replace && window && !local) return false;
                    jvm::Global<jobject> next(local.get(), env);
                    jvm::Check(env);
                    std::array<jint, 10> packed{};
                    for (std::size_t i = 0; i < count; ++i) {
                        const auto& transform = transforms[i];
                        const auto& crop = transform.sensorCrop;
                        packed[5 * i] = media::detail::PackCameraLayerOrientation(transform);
                        packed[5 * i + 1] = crop.left;
                        packed[5 * i + 2] = crop.top;
                        packed[5 * i + 3] = crop.right;
                        packed[5 * i + 4] = crop.bottom;
                    }
                    auto data = Ints(env, std::span(packed).first(count * 5));
                    auto setOutput = jvm::detail::Method(env, Bridge(env), "setOutput", "(ILandroid/view/Surface;[IZ)V");
                    env->CallVoidMethod(peer.get(), setOutput, jint(slot), replace ? next.get() : outputSurfaces[slot].get(), data.get(), jboolean(timestamped));
                    jvm::Check(env);
                    if (replace) {
                        outputWindows[slot] = window;
                        outputSurfaces[slot] = std::move(next);
                    }
                    return true;
                } catch (const std::exception& e) {
                    log::Error("kiln", "Camera compositor output: {}", e.what());
                    return false;
                }
            }

            bool SetComposition(std::span<const media::CameraCompositionSettings> settings) override {
                if (closed || settings.size() != count) return false;
                try {
                    auto* env = jvm::Env();
                    std::array<jfloat, 14> values{};
                    std::array<jint, 4> inks{};
                    for (std::size_t i = 0; i < count; ++i) {
                        const auto& s = settings[i];
                        const std::array layer{ s.scaleX, s.scaleY, s.offsetX, s.offsetY, s.alpha, s.roundedCornerRatio, s.borderWidthRatio };
                        std::copy(layer.begin(), layer.end(), values.begin() + 7 * i);
                        inks[2 * i] = std::bit_cast<jint>(s.borderArgb);
                        inks[2 * i + 1] = s.zOrder;
                    }
                    const auto size = jsize(count * 7);
                    jvm::Local<jfloatArray> geometry(env->NewFloatArray(size), env);
                    jvm::Check(env);
                    env->SetFloatArrayRegion(geometry.get(), 0, size, values.data());
                    jvm::Check(env);
                    auto styles = Ints(env, std::span(inks).first(count * 2));
                    const auto setComposition = jvm::detail::Method(env, Bridge(env), "setComposition", "([F[I)V");
                    env->CallVoidMethod(peer.get(), setComposition, geometry.get(), styles.get());
                    jvm::Check(env);
                    return true;
                } catch (const std::exception& e) {
                    log::Error("kiln", "Camera compositor settings: {}", e.what());
                    return false;
                }
            }

            bool Snapshot(const media::detail::CameraLayerTransforms& transforms, SnapshotCallback done) override {
                if (closed) return false;
                try {
                    auto* env = jvm::Env();
                    const auto take = jvm::detail::Method(env, Bridge(env), "snapshot", "(I)V");
                    snapshots.push_back(std::move(done));
                    env->CallVoidMethod(peer.get(), take, jint(((transforms[0].rotation % 360 + 360) % 360) + (transforms[0].mirror ? 360 : 0)));
                    jvm::Check(env);
                    return true;
                } catch (const std::exception& e) {
                    log::Error("kiln", "Camera compositor snapshot: {}", e.what());
                    return false;
                }
            }

            void Close() override {
                if (std::exchange(closed, true)) return;
                for (auto& done : std::exchange(snapshots, {}))
                    dispatcher->Post([done = std::move(done)] { done({}); });
                {
                    std::lock_guard lock(g_Mutex);
                    g_Compositors.erase(handle);
                }
                if (peer) {
                    try {
                        auto* env = jvm::Env();
                        env->CallVoidMethod(peer.get(), jvm::detail::Method(env, Bridge(env), "close", "()V"));
                        jvm::Check(env);
                    } catch (const std::exception& e) { log::Error("kiln", "Camera compositor close: {}", e.what()); }
                    peer = {};
                }
                for (auto*& window : inputs) if (window) ANativeWindow_release(std::exchange(window, nullptr));
                outputSurfaces = {};
                outputWindows = {};
            }
        };

        void JNICALL SnapshotTaken(JNIEnv* env, jclass, jlong handle, jobject pixels, jint width, jint height) {
            try {
                gfx::ImageBitmap picture;
                const auto* rows = pixels ? static_cast<const std::uint8_t*>(env->GetDirectBufferAddress(pixels)) : nullptr;
                if (rows && width > 0 && height > 0) {
                    // OpenGL reads from the bottom row up.
                    const std::size_t stride = std::size_t(width) * 4;
                    std::vector<std::uint8_t> upright(stride * std::size_t(height));
                    for (std::size_t y = 0; y < std::size_t(height); ++y)
                        std::copy_n(rows + (std::size_t(height) - 1 - y) * stride, stride, upright.begin() + std::ptrdiff_t(y * stride));
                    picture = gfx::ImageBitmap::FromPixels(width, height, upright, true);
                }
                std::shared_ptr<Compositor> processor;
                {
                    std::lock_guard lock(g_Mutex);
                    if (const auto it = g_Compositors.find(handle); it != g_Compositors.end()) processor = it->second.lock();
                }
                if (processor) processor->dispatcher->PostFromAnyThread([weak = std::weak_ptr(processor), picture] {
                    const auto owner = weak.lock();
                    if (!owner || owner->snapshots.empty()) return;
                    auto done = std::move(owner->snapshots.front());
                    owner->snapshots.pop_front();
                    done(picture);
                });
            } catch (const std::exception& e) { log::Error("kiln", "Camera compositor snapshot: {}", e.what()); }
        }

        void JNICALL Failed(JNIEnv*, jclass, jlong handle) {
            try {
                std::shared_ptr<Compositor> processor;
                {
                    std::lock_guard lock(g_Mutex);
                    if (const auto it = g_Compositors.find(handle); it != g_Compositors.end()) processor = it->second.lock();
                }
                if (processor) processor->dispatcher->PostFromAnyThread([weak = std::weak_ptr(processor)] {
                    if (auto owner = weak.lock(); owner && !owner->closed && owner->failed) owner->failed();
                });
            } catch (const std::exception& e) { log::Error("kiln", "Camera compositor error callback: {}", e.what()); }
        }
    }

    static std::shared_ptr<media::detail::CameraCompositor> NewCameraCompositor(std::span<const ui::IntSize> sizes,
            std::uint64_t profile, kiln::Function<void()> failed) {
        if (sizes.empty() || sizes.size() > 2) return {};
        try {
            auto* env = jvm::Env();
            auto cls = Bridge(env);
            auto processor = std::make_shared<Compositor>();
            processor->count = sizes.size();
            processor->handle = g_Next++;
            processor->dispatcher = &rt::Dispatcher::Main();
            processor->failed = std::move(failed);
            {
                std::lock_guard lock(g_Mutex);
                g_Compositors[processor->handle] = processor;
            }
            std::array<jint, 4> packed{};
            for (std::size_t i = 0; i < sizes.size(); ++i) {
                packed[2 * i] = sizes[i].width;
                packed[2 * i + 1] = sizes[i].height;
            }
            const auto inputSizes = Ints(env, std::span(packed).first(sizes.size() * 2));
            const auto constructor = jvm::detail::Method(env, cls, "<init>", "([IJJ)V");
            jvm::Local<jobject> peer(env->NewObject(cls, constructor, inputSizes.get(), jlong(processor->handle), jlong(profile)), env);
            jvm::Check(env);
            if (!peer) return {};
            processor->peer = jvm::Global(peer.get(), env);
            jvm::Check(env);
            const auto getInput = jvm::detail::Method(env, cls, "inputSurface", "(I)Landroid/view/Surface;");
            for (std::size_t i = 0; i < sizes.size(); ++i) {
                jvm::Local<jobject> surface(env->CallObjectMethod(peer.get(), getInput, jint(i)), env);
                jvm::Check(env);
                if (!surface) return {};
                processor->inputs[i] = ANativeWindow_fromSurface(env, surface.get());
                jvm::Check(env);
                if (!processor->inputs[i]) return {};
            }
            return processor;
        } catch (const std::exception& e) {
            log::Error("kiln", "Camera compositor creation: {}", e.what());
            return {};
        }
    }

    std::shared_ptr<media::detail::CameraCompositor> CreateCameraCompositor(std::span<const ui::IntSize> sizes,
                                                                          kiln::Function<void()> failed) {
        return NewCameraCompositor(sizes, 0, std::move(failed));
    }
    std::shared_ptr<media::detail::CameraCompositor> CreateHdrPreviewCompositor(ui::IntSize size, std::uint64_t profile,
                                                                                kiln::Function<void()> failed) {
        if (profile <= 1) return {};
        return NewCameraCompositor(std::span(&size, 1), profile, std::move(failed));
    }
}
