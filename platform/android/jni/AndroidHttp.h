#pragma once

#include <jni.h>

namespace kiln::android {
    // Installs the HTTP engine backed by KilnHttp (HttpURLConnection) and registers KilnHttp's
    // natives. Call on the UI thread.
    void InstallHttp(JNIEnv* env);
    // media's NetworkTypeObserver (dev.kiln.KilnNetworkType).
    void InstallNetworkType(JNIEnv* env);
}
