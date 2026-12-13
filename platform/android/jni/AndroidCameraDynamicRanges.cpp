#include "AndroidMedia.h"

#include "kiln/jvm/Jvm.h"
#include "kiln/media/CameraDynamicRange.h"

namespace kiln::android {
    namespace {
        media::CameraDynamicRangeCapabilities QueryRanges(std::string_view cameraId) {
            try {
                auto* env = jvm::Env();
                static const auto cls = jvm::FindClass("dev/kiln/KilnCameraDynamicRanges");
                const auto query = jvm::detail::StaticMethod(env, cls.get(), "query", "(Ljava/lang/String;)[J");
                const auto id = jvm::ToJava(env, cameraId);
                const jvm::Local<jlongArray> data(static_cast<jlongArray>(env->CallStaticObjectMethod(cls.get(), query, id.get())), env);
                jvm::Check(env);
                if (!data) return {};
                const auto count = env->GetArrayLength(data.get());
                if (count < 4 || (count - 1) % 3 != 0) return {};
                std::vector<jlong> value(count);
                env->GetLongArrayRegion(data.get(), 0, count, value.data());
                jvm::Check(env);
                media::CameraDynamicRangeCapabilities caps;
                caps.recommendedTenBitProfile = std::uint64_t(value[0]);
                for (jsize i = 1; i < count; i += 3) {
                    const auto profileId = std::uint64_t(value[i]);
                    if (auto range = media::detail::Camera2DynamicRange(profileId))
                        caps.profiles.push_back({ *range, profileId, std::uint64_t(value[i + 1]), value[i + 2] != 0 });
                }
                return caps;
            } catch (const std::exception&) { return {}; }
        }
    }

    void InstallCameraDynamicRangeQuery() { media::detail::SetCameraDynamicRangeQuery(QueryRanges); }
}
