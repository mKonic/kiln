// kiln::work's host on Android: JobScheduler through dev.kiln.KilnWork, jobs run by
// dev.kiln.KilnJobService (installed as the library loads, so a process started for a job has it).
// The works themselves are kept in <data>/databases/kiln_work, as WorkManager keeps its database.
#include "AndroidWork.h"
#include "AndroidServices.h"
#include "kiln/PlatformPart.h"

#include "kiln/jvm/Codec.h"
#include "kiln/jvm/Jvm.h"
#include "kiln/ui/AppDirectories.h"
#include "kiln/work/Work.h"

#include <android/log.h>

namespace kiln::android {

    namespace {
        jvm::Global<jclass> g_Work;
        jmethodID g_Schedule = nullptr, g_Cancel = nullptr, g_Finished = nullptr, g_StorageLocked = nullptr;

        std::vector<std::string> Strings(JNIEnv* env, jobjectArray a) {
            std::vector<std::string> out;
            if (!a) return out;
            for (jsize i = 0, n = env->GetArrayLength(a); i < n; ++i) {
                jvm::Local<jstring> s(static_cast<jstring>(env->GetObjectArrayElement(a, i)), env);
                if (s) out.push_back(jvm::ToString(env, s.get()));
            }
            return out;
        }

        void StartJobJni(JNIEnv* env, jclass, jint jobId, jstring id, jobjectArray uris, jobjectArray authorities) {
            try {
                jvm::detail::EnsureMainPump();   // no activity may drive the main dispatcher
                work::StartJob(jvm::ToString(env, id), { Strings(env, uris), Strings(env, authorities) });
            } catch (const std::exception& e) {
                __android_log_print(ANDROID_LOG_ERROR, "kiln", "work: job %d: %s", int(jobId), e.what());
                env->CallStaticVoidMethod(g_Work.get(), g_Finished, jobId, JNI_FALSE);
            }
        }
        jboolean StopJobJni(JNIEnv*, jclass, jint jobId, jint stopReason) { return work::StopJob(jobId, stopReason) ? JNI_TRUE : JNI_FALSE; }

        void Clear(JNIEnv* env) {
            if (env->ExceptionCheck()) {
                env->ExceptionDescribe();
                env->ExceptionClear();
            }
        }

        // KilnWork.schedule's arguments.
        std::vector<std::uint8_t> JobArgs(const work::WorkSpec& s) {
            const work::WorkRequest& r = s.request;
            const work::Constraints& k = r.constraints;
            jvm::Writer w;
            w.Str(s.id);
            w.I32(int(k.requiredNetwork));
            w.Bool(k.requiresCharging);
            w.Bool(k.requiresDeviceIdle);
            w.Bool(k.requiresBatteryNotLow);
            w.Bool(k.requiresStorageNotLow);
            w.Bool(r.backoffPolicy == work::BackoffPolicy::Linear);
            w.I64(r.backoffDelayMillis);
            w.Bool(r.expedited);
            w.Bool(s.runAttemptCount > 0);
            w.Bool(r.outOfQuotaPolicy == work::OutOfQuotaPolicy::DropWorkRequest);
            w.I32(std::int32_t(k.contentUriTriggers.size()));
            for (const auto& t : k.contentUriTriggers) {
                w.Str(t.uri);
                w.Bool(t.isTriggeredForDescendants);
            }
            w.I64(k.contentTriggerUpdateDelayMillis);
            w.I64(k.contentTriggerMaxDelayMillis);
            return w.Take();
        }
    }

    void InstallWork(JNIEnv* env) {
        try {
            g_Work = jvm::FindClass("dev/kiln/KilnWork");
            jclass c = g_Work.get();
            g_Schedule = jvm::detail::StaticMethod(env, c, "schedule", "(I[BJ)Z");
            g_Cancel = jvm::detail::StaticMethod(env, c, "cancel", "(I)V");
            g_Finished = jvm::detail::StaticMethod(env, c, "finished", "(IZ)V");
            g_StorageLocked = jvm::detail::StaticMethod(env, c, "storageLocked", "()Z");
            static const JNINativeMethod natives[] = {
                { "startJob", "(ILjava/lang/String;[Ljava/lang/String;[Ljava/lang/String;)V", reinterpret_cast<void*>(&StartJobJni) },
                { "stopJob", "(II)Z", reinterpret_cast<void*>(&StopJobJni) },
            };
            jvm::detail::RegisterNatives(env, c, natives, 2);
        } catch (const std::exception& e) {
            __android_log_print(ANDROID_LOG_ERROR, "kiln", "work: no JobScheduler host: %s", e.what());
            return;
        }
        work::WorkHost h;
        h.schedule = [](const work::WorkSpec& s, std::int64_t delay) {
            JNIEnv* env = jvm::Env();
            std::vector<std::uint8_t> args = JobArgs(s);
            jvm::Local<jbyteArray> a = jvm::ToJava(env, std::span<const std::uint8_t>(args));
            jboolean ok = env->CallStaticBooleanMethod(g_Work.get(), g_Schedule, jint(work::JobId(s.id)), a.get(), jlong(delay));
            Clear(env);
            if (!ok) __android_log_print(ANDROID_LOG_ERROR, "kiln", "work: %s was not scheduled", s.id.c_str());
        };
        h.cancel = [](int id) {
            JNIEnv* env = jvm::Env();
            env->CallStaticVoidMethod(g_Work.get(), g_Cancel, jint(id));
            Clear(env);
        };
        h.finished = [](int id, bool reschedule) {
            JNIEnv* env = jvm::Env();
            env->CallStaticVoidMethod(g_Work.get(), g_Finished, jint(id), jboolean(reschedule));
            Clear(env);
        };
        // Read when first used: after the process has its directories.
        h.databasePath = [] { return ui::DatabasePath("kiln_work"); };
        h.storageLocked = [] {
            JNIEnv* env = jvm::Env();
            const jboolean locked = env->CallStaticBooleanMethod(g_Work.get(), g_StorageLocked);
            Clear(env);
            return bool(locked);
        };
        work::SetWorkHost(std::move(h));
        Start(env, "dev/kiln/KilnWork");
    }

}

KILN_START_PART(work, [] { kiln::android::InstallWork(kiln::jvm::Env()); });
