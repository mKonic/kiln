// kiln::work's long runs on Android: the foreground service dev.kiln.KilnLongWork.
#include "AndroidServices.h"

#include "kiln/jvm/Jvm.h"
#include "kiln/ui/Notifications.h"
#include "kiln/work/Work.h"

#include <android/log.h>

namespace kiln::android {

    namespace {
        jvm::Global<jclass> g_LongWork;
        jmethodID g_Show = nullptr, g_Ended = nullptr;

        bool Clear(JNIEnv* env) {
            if (!env->ExceptionCheck()) return false;
            env->ExceptionDescribe();
            env->ExceptionClear();
            return true;
        }
        void StopJni(JNIEnv* env, jclass, jstring id, jint reason) { work::StopForeground(jvm::ToString(env, id), reason); }
    }

    static void InstallLongWork(JNIEnv* env) {
        try {
            g_LongWork = jvm::FindClass("dev/kiln/KilnLongWork");
            jclass c = g_LongWork.get();
            g_Show = jvm::detail::StaticMethod(env, c, "show", "(Ljava/lang/String;[BIIZZZ)Z");
            g_Ended = jvm::detail::StaticMethod(env, c, "ended", "(Ljava/lang/String;)V");
            static const JNINativeMethod natives[] = { { "stop", "(Ljava/lang/String;I)V", reinterpret_cast<void*>(&StopJni) } };
            jvm::detail::RegisterNatives(env, c, natives, 1);
        } catch (const std::exception& e) {
            __android_log_print(ANDROID_LOG_ERROR, "kiln", "work: no service for long work: %s", e.what());
            return;
        }
        work::SetForegroundHost({
            .show = [](const work::WorkSpec& s, const ui::Notification& n, work::ForegroundServiceType type) {
                JNIEnv* env = jvm::Env();
                const std::vector<std::uint8_t> bytes = ui::detail::EncodeNotification(n);
                jvm::Local<jstring> id = jvm::ToJava(env, s.id);
                jvm::Local<jbyteArray> b = jvm::ToJava(env, std::span<const std::uint8_t>(bytes));
                const work::Constraints& k = s.request.constraints;
                const jboolean ok = env->CallStaticBooleanMethod(g_LongWork.get(), g_Show, id.get(), b.get(), jint(type), jint(k.requiredNetwork),
                    jboolean(k.requiresCharging), jboolean(k.requiresBatteryNotLow), jboolean(k.requiresStorageNotLow));
                return !Clear(env) && ok;
            },
            .ended = [](const std::string& workId) {
                JNIEnv* env = jvm::Env();
                jvm::Local<jstring> id = jvm::ToJava(env, workId);
                env->CallStaticVoidMethod(g_LongWork.get(), g_Ended, id.get());
                Clear(env);
            },
        });
    }

}

extern "C" void kiln_part_long_work() { kiln::android::InstallLongWork(kiln::jvm::Env()); }
