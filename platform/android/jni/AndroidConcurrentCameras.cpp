#include "AndroidMedia.h"

#include "kiln/jvm/Jvm.h"
#include "kiln/media/ConcurrentCamera.h"

namespace kiln::android {
    namespace {
        jclass Bridge() {
            static const auto cls = jvm::FindClass("dev/kiln/KilnConcurrentCameras");
            return cls.get();
        }

        bool HasConcurrentFeature() {
            try {
                auto* env = jvm::Env();
                auto cls = Bridge();
                const bool supported = env->CallStaticBooleanMethod(cls, jvm::detail::StaticMethod(env, cls, "hasConcurrentFeature", "()Z"));
                jvm::Check(env);
                return supported;
            } catch (const std::exception&) { return false; }
        }

        std::vector<std::vector<std::string>> QueryConcurrentCameraIds() {
            std::vector<std::vector<std::string>> groups;
            try {
                auto* env = jvm::Env();
                const auto cls = Bridge();
                const auto query = jvm::detail::StaticMethod(env, cls, "query", "()[[Ljava/lang/String;");
                jvm::Local<jobjectArray> result(static_cast<jobjectArray>(env->CallStaticObjectMethod(cls, query)), env);
                jvm::Check(env);
                if (!result) return groups;
                const auto count = env->GetArrayLength(result.get());
                for (jsize i = 0; i < count; ++i) {
                    jvm::Local<jobjectArray> row(static_cast<jobjectArray>(env->GetObjectArrayElement(result.get(), i)), env);
                    jvm::Check(env);
                    if (!row || env->GetArrayLength(row.get()) != 2) continue;
                    std::vector<std::string> ids;
                    for (jsize j = 0; j < 2; ++j) {
                        jvm::Local<jstring> id(static_cast<jstring>(env->GetObjectArrayElement(row.get(), j)), env);
                        jvm::Check(env);
                        if (id) ids.push_back(jvm::ToString(env, id.get()));
                    }
                    if (ids.size() == 2) groups.push_back(std::move(ids));
                }
                return groups;
            } catch (const std::exception&) { return {}; }
        }
    }

    void InstallConcurrentCameraQuery() { media::SetConcurrentCameraQuery(QueryConcurrentCameraIds, HasConcurrentFeature); }
}
