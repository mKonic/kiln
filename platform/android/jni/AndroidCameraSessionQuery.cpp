#include "AndroidMedia.h"

#include "kiln/jvm/Jvm.h"
#include "kiln/media/CameraSessionQuery.h"

#include <limits>

namespace kiln::android {
    namespace {
        media::CameraSessionSupport QuerySession(std::string_view cameraId, std::span<const media::CameraSessionStream> streams,
                                                const media::CameraSessionParameters& parameters) {
            using Support = media::CameraSessionSupport;
            static constexpr std::size_t kFields = 5;
            if (streams.size() > std::size_t(std::numeric_limits<jsize>::max()) / kFields) return Support::Unknown;
            try {
                auto* env = jvm::Env();
                static const auto cls = jvm::FindClass("dev/kiln/KilnCameraSessionQuery");
                const auto method = jvm::detail::StaticMethod(env, cls.get(), "query", "(Ljava/lang/String;[J[Ljava/lang/String;ZIII)I");
                const auto id = jvm::ToJava(env, cameraId);
                jvm::Local<jclass> stringClass(env->FindClass("java/lang/String"), env);
                jvm::Check(env);
                jvm::Local<jobjectArray> physical(env->NewObjectArray(jsize(streams.size()), stringClass.get(), nullptr), env);
                jvm::Check(env);
                std::vector<jlong> values;
                values.reserve(streams.size() * kFields);
                for (std::size_t i = 0; i < streams.size(); ++i) {
                    const auto& s = streams[i];
                    values.insert(values.end(), { jlong(s.kind), s.size.width, s.size.height, s.dynamicRangeProfile, s.streamUseCase });
                    if (!s.physicalCameraId.empty()) {
                        const auto route = jvm::ToJava(env, s.physicalCameraId);
                        env->SetObjectArrayElement(physical.get(), jsize(i), route.get());
                        jvm::Check(env);
                    }
                }
                jvm::Local<jlongArray> dims(env->NewLongArray(jsize(values.size())), env);
                jvm::Check(env);
                env->SetLongArrayRegion(dims.get(), 0, jsize(values.size()), values.data());
                jvm::Check(env);
                const auto fps = parameters.targetFps.value_or(std::pair{ 0, 0 });
                const auto result = env->CallStaticIntMethod(cls.get(), method, id.get(), dims.get(), physical.get(),
                    jboolean(parameters.highSpeed), parameters.stabilization ? jint(*parameters.stabilization) : jint(-1),
                    jint(fps.first), jint(fps.second));
                jvm::Check(env);
                if (result == 0) return Support::Unsupported;
                if (result == 1) return Support::Supported;
                return Support::Unknown;
            } catch (const std::exception&) { return Support::Unknown; }
        }
    }

    void InstallCameraSessionQuery() { media::detail::SetCameraSessionQuery(QuerySession); }
}
