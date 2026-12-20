#include "AndroidMedia.h"

#include "kiln/jvm/Jvm.h"
#include "kiln/media/CameraHdrVideo.h"

namespace kiln::android {
    namespace {
        std::vector<media::HdrVideoProfile> QueryHdrVideoProfiles(std::string_view cameraId, int frameRate, media::HdrVideoProfileSource source) {
            constexpr std::array qualities{ media::Quality::Sd, media::Quality::Hd, media::Quality::Fhd,
                                             media::Quality::Qhd, media::Quality::Uhd };
            try {
                auto* env = jvm::Env();
                static const auto cls = jvm::FindClass("dev/kiln/KilnCameraHdrVideoProfiles");
                const auto query = jvm::detail::StaticMethod(env, cls.get(), "query", "(Ljava/lang/String;IZ)[[Ljava/lang/Object;");
                const auto id = jvm::ToJava(env, cameraId);
                const jboolean explore = source == media::HdrVideoProfileSource::CodecCapabilities;
                const jvm::Local<jobjectArray> data(static_cast<jobjectArray>(
                    env->CallStaticObjectMethod(cls.get(), query, id.get(), jint(frameRate), explore)), env);
                jvm::Check(env);
                std::vector<media::HdrVideoProfile> profiles;
                if (!data) return profiles;
                for (jsize i = 0, count = env->GetArrayLength(data.get()); i != count; ++i) {
                    const jvm::Local<jobjectArray> row(static_cast<jobjectArray>(env->GetObjectArrayElement(data.get(), i)), env);
                    jvm::Check(env);
                    if (!row || env->GetArrayLength(row.get()) != 3) continue;
                    const jvm::Local<jstring> name(static_cast<jstring>(env->GetObjectArrayElement(row.get(), 0)), env);
                    const jvm::Local<jstring> mime(static_cast<jstring>(env->GetObjectArrayElement(row.get(), 1)), env);
                    const jvm::Local<jintArray> numbers(static_cast<jintArray>(env->GetObjectArrayElement(row.get(), 2)), env);
                    jvm::Check(env);
                    std::array<jint, 9> p{};
                    if (!name || !mime || !numbers || env->GetArrayLength(numbers.get()) != jsize(p.size())) continue;
                    env->GetIntArrayRegion(numbers.get(), 0, jsize(p.size()), p.data());
                    jvm::Check(env);
                    if (p[0] < 0 || std::size_t(p[0]) >= qualities.size() || p[1] <= 0) continue;
                    if (const auto range = media::detail::Camera2DynamicRange(std::uint64_t(p[1]))) {
                        profiles.push_back({ qualities[p[0]], { p[2], p[3] }, *range, jvm::ToString(env, name.get()),
                                             jvm::ToString(env, mime.get()), p[4], p[5], p[6], p[7], p[8] });
                    }
                }
                return profiles;
            } catch (const std::exception&) { return {}; }
        }
    }

    void InstallHdrVideoQuery() { media::detail::SetHdrVideoQuery(QueryHdrVideoProfiles); }
}
