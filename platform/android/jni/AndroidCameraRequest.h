#pragma once

#include "kiln/jvm/Jvm.h"
#include "kiln/media/Camera.h"

namespace kiln::android {
    // Serialized CameraRequest settings shared by the Camera2 Java bridges.
    jvm::Local<jintArray> PackAndroidCameraRequest(JNIEnv* env, const media::CameraRequest& request);
}
