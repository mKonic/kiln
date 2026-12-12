#include "AndroidMedia.h"

#include "kiln/jvm/Jvm.h"
#include "kiln/media/CameraExtensions.h"

namespace kiln::android {
    namespace {
        std::vector<jint> ReadRow(JNIEnv* env, jobjectArray data, jsize index) {
            jvm::Local<jintArray> arr(static_cast<jintArray>(env->GetObjectArrayElement(data, index)), env);
            jvm::Check(env);
            if (!arr) return {};
            auto count = env->GetArrayLength(arr.get());
            std::vector<jint> result(static_cast<std::size_t>(count));
            if (count > 0) env->GetIntArrayRegion(arr.get(), 0, count, result.data());
            jvm::Check(env);
            return result;
        }

        std::vector<ui::IntSize> ReadSizes(JNIEnv* env, jobjectArray data, jsize index) {
            const auto raw = ReadRow(env, data, index);
            std::vector<ui::IntSize> out;
            out.reserve(raw.size() / 2);
            for (std::size_t i = 0; i + 1 < raw.size(); i += 2)
                if (raw[i] > 0 && raw[i + 1] > 0) out.push_back({ raw[i], raw[i + 1] });
            return out;
        }

        std::optional<media::CameraExtensionCapabilities> QueryExtension(std::string_view cameraId, media::ExtensionMode mode) {
            try {
                auto* env = jvm::Env();
                static auto cls = jvm::FindClass("dev/kiln/KilnCameraExtensions");
                auto id = jvm::ToJava(env, cameraId);
                const auto method = jvm::detail::StaticMethod(env, cls.get(), "query", "(Ljava/lang/String;I)[[I");
                jvm::Local<jobjectArray> data(static_cast<jobjectArray>(env->CallStaticObjectMethod(cls.get(), method, id.get(), jint(mode))), env);
                jvm::Check(env);
                if (!data || env->GetArrayLength(data.get()) != 5) return std::nullopt;
                const auto features = ReadRow(env, data.get(), 4);
                const auto bits = features.empty() ? 0 : features.front();
                const auto controls = features.size() >= 2 ? features[1] : 0;
                const auto has = [controls](unsigned n) { return (controls & (1u << n)) != 0; };
                return media::CameraExtensionCapabilities{
                    .previewSizes = ReadSizes(env, data.get(), 0),
                    .jpegSizes = ReadSizes(env, data.get(), 1),
                    .yuvSizes = ReadSizes(env, data.get(), 2),
                    .jpegRSizes = ReadSizes(env, data.get(), 3),
                    .strengthAvailable = (bits & 1) != 0,
                    .currentModeAvailable = (bits & 2) != 0,
                    .postviewAvailable = (bits & 4) != 0,
                    .captureProcessProgressAvailable = (bits & 8) != 0,
                    .controls = { has(0), has(1), has(2), has(3), has(4), has(5), has(6), has(7), has(8), has(9), has(10) },
                };
            } catch (const std::exception&) { return std::nullopt; }
        }

        std::optional<media::CaptureLatencyRange> QueryLatency(std::string_view cameraId, media::ExtensionMode mode, ui::IntSize size) {
            try {
                auto* env = jvm::Env();
                static auto cls = jvm::FindClass("dev/kiln/KilnCameraExtensions");
                auto id = jvm::ToJava(env, cameraId);
                const auto method = jvm::detail::StaticMethod(env, cls.get(), "estimatedLatency", "(Ljava/lang/String;III)[J");
                jvm::Local<jlongArray> data(static_cast<jlongArray>(env->CallStaticObjectMethod(cls.get(), method, id.get(),
                    jint(mode), jint(size.width), jint(size.height))), env);
                jvm::Check(env);
                if (!data || env->GetArrayLength(data.get()) != 2) return std::nullopt;
                jlong values[2];
                env->GetLongArrayRegion(data.get(), 0, 2, values);
                jvm::Check(env);
                return media::CaptureLatencyRange{ values[0], values[1] };
            } catch (const std::exception&) { return std::nullopt; }
        }
    }

    void InstallCameraExtensionQuery() {
        media::SetCameraExtensionQuery(QueryExtension);
        media::SetCameraExtensionLatencyQuery(QueryLatency);
    }
}
