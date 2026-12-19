#include "AndroidCameraCompositor.h"

#include "kiln/Log.h"
#include "kiln/jvm/Jvm.h"
#include "kiln/media/OverlayEffect.h"

#include <android/native_window_jni.h>
#include <map>
#include <mutex>

namespace kiln::android {
    namespace {
        struct Overlay;
        std::mutex g_Mutex;
        std::map<jlong, std::weak_ptr<Overlay>> g_Overlays;
        jlong g_Next = 1;   // main thread

        void JNICALL Frame(JNIEnv*, jclass, jlong handle, jlong stamp, jint ask, jint call);

        jclass Bridge(JNIEnv* env) {
            static const auto bridge = [env] {
                auto cls = jvm::FindClass("dev/kiln/KilnCameraOverlay");
                const JNINativeMethod frame{ "nativeFrame", "(JJII)V", reinterpret_cast<void*>(&Frame) };
                const auto result = env->RegisterNatives(cls.get(), &frame, 1);
                jvm::Check(env);
                if (result != JNI_OK) throw std::runtime_error("Cannot register camera overlay callbacks");
                return cls;
            }();
            return bridge.get();
        }

        struct Overlay final : media::detail::OverlayStream {
            jlong handle = 0;
            rt::Dispatcher* dispatcher = &rt::Dispatcher::Main();   // the GL thread would get its own
            media::detail::OverlayFrameCallback onFrame;
            jvm::Global<jobject> peer;
            ANativeWindow* input = nullptr;

            ~Overlay() override { Close(); }
            ui::PlatformSurface Input() const override { return { .nativeWindow = input }; }

            template<class... Args>
            void Call(const char* name, const char* signature, Args... args) {
                if (!peer) return;
                try {
                    auto* env = jvm::Env();
                    env->CallVoidMethod(peer.get(), jvm::detail::Method(env, Bridge(env), name, signature), args...);
                    jvm::Check(env);
                } catch (const std::exception& e) { log::Error("kiln", "Camera overlay {}: {}", name, e.what()); }
            }
            void SetAsks(bool asks) override { Call("setAsks", "(Z)V", jboolean(asks)); }
            void Answer(int ask, bool draw, const std::optional<gfx::ImageBitmap>& overlay) override {
                auto* env = jvm::Env();
                // Read before answer returns, so it can use the bitmap's own memory.
                const jvm::Local<jobject> pixels(overlay && *overlay ? env->NewDirectByteBuffer(const_cast<std::uint8_t*>(overlay->Pixels()),
                    jlong(overlay->ByteCount())) : nullptr, env);
                Call("answer", "(IZLjava/nio/ByteBuffer;II)V", jint(ask), jboolean(draw), pixels.get(),
                     jint(pixels ? overlay->Width() : 0), jint(pixels ? overlay->Height() : 0));
            }
            void DrawFrame(std::int64_t timestampNs, int call) override { Call("drawFrame", "(JI)V", jlong(timestampNs), jint(call)); }
            void Close() override {
                {
                    std::lock_guard lock(g_Mutex);
                    g_Overlays.erase(handle);
                }
                Call("close", "()V");
                peer = {};
                if (input) ANativeWindow_release(std::exchange(input, nullptr));
            }
        };

        void JNICALL Frame(JNIEnv*, jclass, jlong handle, jlong stamp, jint ask, jint call) {
            std::shared_ptr<Overlay> overlay;
            {
                std::lock_guard lock(g_Mutex);
                if (const auto it = g_Overlays.find(handle); it != g_Overlays.end()) overlay = it->second.lock();
            }
            if (!overlay) return;
            auto* main = overlay->dispatcher;
            // Moved: the last reference must not go on this thread, which closing waits for.
            main->PostFromAnyThread([overlay = std::move(overlay), stamp, ask, call] {
                if (overlay->peer) overlay->onFrame(stamp, ask, call);
            });
        }
    }

    void InstallCameraOverlay() {
        media::detail::SetOverlayStreamFactory([](const media::SurfaceProcessor::Stream& stream, int queueDepth,
                                                  media::detail::OverlayFrameCallback onFrame) -> std::shared_ptr<media::detail::OverlayStream> {
            try {
                auto* env = jvm::Env();
                auto overlay = std::make_shared<Overlay>();
                overlay->handle = g_Next++;
                overlay->onFrame = std::move(onFrame);
                {
                    std::lock_guard lock(g_Mutex);
                    g_Overlays[overlay->handle] = overlay;
                }
                const jvm::Local<jobject> output(ANativeWindow_toSurface(env, static_cast<ANativeWindow*>(stream.output.nativeWindow)), env);
                jvm::Check(env);
                const auto cls = Bridge(env);
                const jvm::Local<jobject> peer(env->NewObject(cls, jvm::detail::Method(env, cls, "<init>", "(Landroid/view/Surface;IIIJ)V"), output.get(),
                    jint(stream.size.width), jint(stream.size.height), jint(queueDepth), overlay->handle), env);
                jvm::Check(env);
                overlay->peer = jvm::Global<jobject>(peer.get(), env);
                const jvm::Local<jobject> input(env->CallObjectMethod(peer.get(), jvm::detail::Method(env, cls, "input", "()Landroid/view/Surface;")), env);
                jvm::Check(env);
                overlay->input = ANativeWindow_fromSurface(env, input.get());
                if (!overlay->input) return {};
                return overlay;
            } catch (const std::exception& e) {
                log::Error("kiln", "Camera overlay: {}", e.what());
                return {};
            }
        });
    }
}
