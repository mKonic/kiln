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
                return media::CameraExtensionCapabilities{
                    .previewSizes = ReadSizes(env, data.get(), 0),
                    .jpegSizes = ReadSizes(env, data.get(), 1),
                    .yuvSizes = ReadSizes(env, data.get(), 2),
                    .jpegRSizes = ReadSizes(env, data.get(), 3),
                    .strengthAvailable = (bits & 1) != 0,
                    .currentModeAvailable = (bits & 2) != 0,
                    .postviewAvailable = (bits & 4) != 0,
                    .captureProcessProgressAvailable = (bits & 8) != 0,
                };
            } catch (const std::exception&) { return std::nullopt; }
        }
    }

    void InstallCameraExtensionQuery() { media::SetCameraExtensionQuery(QueryExtension); }
}
