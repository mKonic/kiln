// ui::Notifications' host on Android: dev.kiln.KilnNotifications over NotificationManager, with
// notifications, channels and groups passed as bytes (ui::detail's encoders), and handlers
// reached through dev.kiln.KilnNotificationReceiver (a process may start for one).
#include "AndroidServices.h"
#include "kiln/PlatformPart.h"

#include "kiln/jvm/Codec.h"
#include "kiln/jvm/Jvm.h"
#include "kiln/ui/Notifications.h"

#include <android/log.h>

namespace kiln::android {

    namespace {
        jvm::Global<jclass> g_Notes;
        jmethodID g_Notify, g_Cancel, g_CancelAll, g_Enabled, g_Importance, g_Filter, g_FullScreen, g_Promoted, g_Active, g_CreateChannel,
            g_DeleteChannel, g_Channel, g_Channels, g_CreateGroup, g_DeleteGroup, g_Groups, g_Promotable, g_Listeners;

        bool Clear(JNIEnv* env) {
            if (!env->ExceptionCheck()) return false;
            env->ExceptionDescribe();
            env->ExceptionClear();
            return true;
        }

        bool CallBytes(jmethodID m, const std::vector<std::uint8_t>& bytes) {
            JNIEnv* env = jvm::Env();
            jvm::Local<jbyteArray> b = jvm::ToJava(env, std::span<const std::uint8_t>(bytes));
            const bool ok = env->CallStaticBooleanMethod(g_Notes.get(), m, b.get());
            return !Clear(env) && ok;
        }
        void CallString(jmethodID m, const std::string& s) {
            JNIEnv* env = jvm::Env();
            jvm::Local<jstring> js = jvm::ToJava(env, s);
            env->CallStaticVoidMethod(g_Notes.get(), m, js.get());
            Clear(env);
        }
        bool CallBool(jmethodID m) {
            JNIEnv* env = jvm::Env();
            const bool r = env->CallStaticBooleanMethod(g_Notes.get(), m);
            return !Clear(env) && r;
        }
        int CallInt(jmethodID m, int fallback) {
            JNIEnv* env = jvm::Env();
            const int r = env->CallStaticIntMethod(g_Notes.get(), m);
            return Clear(env) ? fallback : r;
        }
        // A byte[][] method's elements, each read by `read`.
        template<typename T, typename F>
        std::vector<T> CallList(jmethodID m, F read) {
            JNIEnv* env = jvm::Env();
            std::vector<T> out;
            jvm::Local<jobjectArray> all(static_cast<jobjectArray>(env->CallStaticObjectMethod(g_Notes.get(), m)), env);
            if (Clear(env) || !all) return out;
            for (jsize i = 0, n = env->GetArrayLength(all.get()); i < n; ++i) {
                jvm::Local<jbyteArray> b(static_cast<jbyteArray>(env->GetObjectArrayElement(all.get(), i)), env);
                try {
                    out.push_back(read(jvm::ToBytes(env, b.get())));
                } catch (const std::exception& e) {
                    __android_log_print(ANDROID_LOG_ERROR, "kiln", "notification: %s", e.what());
                }
            }
            return out;
        }

        void DispatchJni(JNIEnv* env, jclass, jbyteArray bytes) {
            try {
                jvm::detail::EnsureMainPump();   // no activity may drive the main dispatcher
                ui::DispatchNotificationAction(ui::detail::DecodeActionEvent(jvm::ToBytes(env, bytes)));
            } catch (const std::exception& e) {
                __android_log_print(ANDROID_LOG_ERROR, "kiln", "notification: %s", e.what());
            }
        }
    }

    void InstallNotifications(JNIEnv* env) {
        try {
            g_Notes = jvm::FindClass("dev/kiln/KilnNotifications");
            jclass c = g_Notes.get();
            auto m = [&](const char* name, const char* sig) { return jvm::detail::StaticMethod(env, c, name, sig); };
            g_Notify = m("notify", "([B)Z");
            g_Cancel = m("cancel", "(ILjava/lang/String;)V");
            g_CancelAll = m("cancelAll", "()V");
            g_Enabled = m("enabled", "()Z");
            g_Importance = m("importance", "()I");
            g_Filter = m("interruptionFilter", "()I");
            g_FullScreen = m("canUseFullScreenIntent", "()Z");
            g_Promoted = m("canPostPromoted", "()Z");
            g_Active = m("active", "()[B");
            g_CreateChannel = m("createChannel", "([B)Z");
            g_DeleteChannel = m("deleteChannel", "(Ljava/lang/String;)V");
            g_Channel = m("channel", "(Ljava/lang/String;Ljava/lang/String;)[B");
            g_Channels = m("channels", "()[[B");
            g_CreateGroup = m("createGroup", "([B)Z");
            g_DeleteGroup = m("deleteGroup", "(Ljava/lang/String;)V");
            g_Groups = m("groups", "()[[B");
            g_Promotable = m("promotable", "([B)Z");
            g_Listeners = m("enabledListeners", "()Ljava/lang/String;");
            static const JNINativeMethod natives[] = { { "dispatch", "([B)V", reinterpret_cast<void*>(&DispatchJni) } };
            jvm::detail::RegisterNatives(env, c, natives, 1);
        } catch (const std::exception& e) {
            __android_log_print(ANDROID_LOG_ERROR, "kiln", "notification: no NotificationManager host: %s", e.what());
            return;
        }
        ui::SetNotificationHost({
            .createChannel = [](const ui::NotificationChannel& ch) { return CallBytes(g_CreateChannel, ui::detail::EncodeChannel(ch)); },
            .deleteChannel = [](const std::string& id) { CallString(g_DeleteChannel, id); },
            .channels = [] { return CallList<ui::NotificationChannel>(g_Channels, [](const std::vector<std::uint8_t>& b) { return ui::detail::DecodeChannel(b); }); },
            .channel = [](const std::string& id, const std::string& conversation) -> std::optional<ui::NotificationChannel> {
                JNIEnv* env = jvm::Env();
                jvm::Local<jstring> a = jvm::ToJava(env, id), b = jvm::ToJava(env, conversation);
                jvm::Local<jbyteArray> r(static_cast<jbyteArray>(env->CallStaticObjectMethod(g_Notes.get(), g_Channel, a.get(), b.get())), env);
                if (Clear(env) || !r) return std::nullopt;
                return ui::detail::DecodeChannel(jvm::ToBytes(env, r.get()));
            },
            .createGroup = [](const ui::NotificationChannelGroup& g) { return CallBytes(g_CreateGroup, ui::detail::EncodeChannelGroup(g)); },
            .deleteGroup = [](const std::string& id) { CallString(g_DeleteGroup, id); },
            .groups = [] {
                return CallList<ui::NotificationChannelGroup>(g_Groups, [](const std::vector<std::uint8_t>& b) { return ui::detail::DecodeChannelGroup(b); });
            },
            .notify = [](const ui::Notification& n) { return CallBytes(g_Notify, ui::detail::EncodeNotification(n)); },
            .cancel = [](int id, const std::string& tag) {
                JNIEnv* env = jvm::Env();
                jvm::Local<jstring> t = jvm::ToJava(env, tag);
                env->CallStaticVoidMethod(g_Notes.get(), g_Cancel, jint(id), t.get());
                Clear(env);
            },
            .cancelAll = [] {
                JNIEnv* env = jvm::Env();
                env->CallStaticVoidMethod(g_Notes.get(), g_CancelAll);
                Clear(env);
            },
            .active = [] {
                JNIEnv* env = jvm::Env();
                std::vector<ui::ActiveNotification> out;
                jvm::Local<jbyteArray> r(static_cast<jbyteArray>(env->CallStaticObjectMethod(g_Notes.get(), g_Active)), env);
                if (Clear(env) || !r) return out;
                try {
                    std::vector<std::uint8_t> bytes = jvm::ToBytes(env, r.get());
                    jvm::Reader rd(bytes);
                    for (std::int32_t i = 0, n = rd.I32(); i < n; ++i) {
                        ui::ActiveNotification a;
                        a.id = rd.I32();
                        a.tag = rd.Str();
                        a.channelId = rd.Str();
                        a.group = rd.Str();
                        a.postTimeMillis = rd.I64();
                        out.push_back(std::move(a));
                    }
                } catch (const std::exception& e) {
                    __android_log_print(ANDROID_LOG_ERROR, "kiln", "notification: %s", e.what());
                }
                return out;
            },
            .enabled = [] { return CallBool(g_Enabled); },
            .importance = [] { return CallInt(g_Importance, ui::kImportanceUnspecified); },
            .interruptionFilter = [] { return CallInt(g_Filter, ui::kInterruptionFilterUnknown); },
            .canUseFullScreenIntent = [] { return CallBool(g_FullScreen); },
            .canPostPromoted = [] { return CallBool(g_Promoted); },
            .promotable = [](const ui::Notification& n) { return CallBytes(g_Promotable, ui::detail::EncodeNotification(n)); },
            .enabledListeners = [] {
                JNIEnv* env = jvm::Env();
                jvm::Local<jstring> r(static_cast<jstring>(env->CallStaticObjectMethod(g_Notes.get(), g_Listeners)), env);
                if (Clear(env) || !r) return std::string();
                return jvm::ToString(env, r.get());
            },
        });
    }

}

KILN_START_PART(notifications, [] { kiln::android::InstallNotifications(kiln::jvm::Env()); });
