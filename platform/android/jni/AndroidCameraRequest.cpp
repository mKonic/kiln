#include "AndroidCameraRequest.h"

namespace kiln::android {
    jvm::Local<jintArray> PackAndroidCameraRequest(JNIEnv* env, const media::CameraRequest& request) {
        const int flags = (request.torch ? 1 : 0) | (request.aeLock ? 2 : 0) | (request.awbLock ? 4 : 0) | (request.cropRegion ? 8 : 0) | (request.allowZeroShutterLag ? 16 : 0);
        const auto crop = request.cropRegion.value_or(ui::IntRect{});
        std::vector<jint> values{ flags, request.afMode, request.aeMode, request.aeCompensation,
            crop.left, crop.top, crop.right, crop.bottom };
        for (const auto* regions : { &request.afRegions, &request.aeRegions, &request.awbRegions }) {
            values.push_back(*regions ? jint((*regions)->size()) : -1);
            if (*regions) for (const auto& region : **regions)
                values.insert(values.end(), { region.rect.left, region.rect.top, region.rect.right, region.rect.bottom, region.weight });
        }
        values.push_back(request.targetFrameRate ? request.targetFrameRate->first : 0);
        values.push_back(request.targetFrameRate ? request.targetFrameRate->second : 0);
        values.push_back(request.torchStrengthLevel);
        values.push_back(request.stabilization ? jint(*request.stabilization) : -1);
        const auto count = jsize(values.size());
        jvm::Local<jintArray> data(env->NewIntArray(count), env);
        jvm::Check(env);
        if (data) env->SetIntArrayRegion(data.get(), 0, count, values.data());
        jvm::Check(env);
        return data;
    }
}
