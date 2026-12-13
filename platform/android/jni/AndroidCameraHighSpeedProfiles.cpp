#include "AndroidMedia.h"

#include "kiln/jvm/Jvm.h"
#include "kiln/media/CameraHighSpeed.h"

namespace kiln::android {
    namespace {
        std::vector<media::HighSpeedVideoProfile> QueryHighSpeedProfiles(std::string_view cameraId) {
            constexpr std::array qualities{ media::Quality::Sd, media::Quality::Hd, media::Quality::Fhd, media::Quality::Uhd };
            try {
                auto* env = jvm::Env();
                static const auto cls = jvm::FindClass("dev/kiln/KilnCameraHighSpeedProfiles");
                const auto query = jvm::detail::StaticMethod(env, cls.get(), "query", "(Ljava/lang/String;)[[I");
                const auto id = jvm::ToJava(env, cameraId);
                const jvm::Local<jobjectArray> data(static_cast<jobjectArray>(env->CallStaticObjectMethod(cls.get(), query, id.get())), env);
                jvm::Check(env);
                std::vector<media::HighSpeedVideoProfile> profiles;
                if (!data) return profiles;
                const auto count = env->GetArrayLength(data.get());
                for (jsize i = 0; i < count; ++i) {
                    const jvm::Local<jintArray> row(static_cast<jintArray>(env->GetObjectArrayElement(data.get(), i)), env);
                    jvm::Check(env);
                    std::array<jint, 7> p{};
                    if (!row || env->GetArrayLength(row.get()) != jsize(p.size())) continue;
                    env->GetIntArrayRegion(row.get(), 0, jsize(p.size()), p.data());
                    jvm::Check(env);
                    if (p[0] >= 0 && std::size_t(p[0]) < qualities.size()) {
                        profiles.push_back({ qualities[p[0]], { p[1], p[2] }, { p[3], p[4] }, p[5], p[6] });
                    }
                }
                return profiles;
            } catch (const std::exception&) { return {}; }
        }
    }

    void InstallCameraHighSpeedQuery() { media::SetCameraHighSpeedQuery(QueryHighSpeedProfiles); }
}
