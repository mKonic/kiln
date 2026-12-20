#include "AndroidRecordingOutput.h"

#include "kiln/jvm/Jvm.h"
#include "kiln/ui/ContentResolver.h"
#include <type_traits>

namespace kiln::android {
    namespace {
        jclass OutputClass() {
            static auto cls = jvm::FindClass("dev/kiln/KilnRecordingOutputs");
            return cls.get();
        }

        template<class T>
        jvm::Local<jobject> Box(JNIEnv* env, const char* name, const char* signature, T value) {
            jvm::Local<jclass> cls(env->FindClass(name), env);
            jvm::Check(env);
            auto method = env->GetStaticMethodID(cls.get(), "valueOf", signature);
            jvm::Check(env);
            auto object = env->CallStaticObjectMethod(cls.get(), method, value);
            jvm::Check(env);
            return jvm::Local<jobject>(object, env);
        }
    }

    static std::string InsertPending(std::string_view collectionUri,
        std::span<const std::pair<std::string, media::MediaStoreValue>> columns, std::string_view mime, bool& storageFull) {
        try {
            auto* env = jvm::Env();
            jvm::Local<jclass> cls(env->FindClass("android/content/ContentValues"), env);
            jvm::Check(env);
            jvm::Local<jobject> values(env->NewObject(cls.get(), jvm::detail::Method(env, cls.get(), "<init>", "()V")), env);
            jvm::Check(env);
            for (const auto& [name, value] : columns) {
                auto key = jvm::ToJava(env, name);
                const auto put = [&](const char* signature, jobject argument) {
                    env->CallVoidMethod(values.get(), jvm::detail::Method(env, cls.get(), "put", signature), key.get(), argument);
                };
                std::visit([&]<class T>(const T& typed) {
                    if constexpr (std::is_same_v<T, std::monostate>) {
                        env->CallVoidMethod(values.get(), jvm::detail::Method(env, cls.get(), "putNull", "(Ljava/lang/String;)V"), key.get());
                    } else if constexpr (std::is_same_v<T, bool>) {
                        auto object = Box(env, "java/lang/Boolean", "(Z)Ljava/lang/Boolean;", jboolean(typed));
                        put("(Ljava/lang/String;Ljava/lang/Boolean;)V", object.get());
                    } else if constexpr (std::is_same_v<T, std::int64_t>) {
                        auto object = Box(env, "java/lang/Long", "(J)Ljava/lang/Long;", jlong(typed));
                        put("(Ljava/lang/String;Ljava/lang/Long;)V", object.get());
                    } else if constexpr (std::is_same_v<T, double>) {
                        auto object = Box(env, "java/lang/Double", "(D)Ljava/lang/Double;", jdouble(typed));
                        put("(Ljava/lang/String;Ljava/lang/Double;)V", object.get());
                    } else if constexpr (std::is_same_v<T, std::string>) {
                        auto string = jvm::ToJava(env, typed);
                        put("(Ljava/lang/String;Ljava/lang/String;)V", string.get());
                    } else {
                        auto bytes = jvm::ToJava(env, std::span(typed));
                        put("(Ljava/lang/String;[B)V", bytes.get());
                    }
                }, value);
                jvm::Check(env);
            }
            auto collection = jvm::ToJava(env, collectionUri);
            auto contentType = jvm::ToJava(env, mime);
            const auto outputs = OutputClass();
            const auto insert = jvm::detail::StaticMethod(env, outputs, "insertPending",
                "(Ljava/lang/String;Landroid/content/ContentValues;Ljava/lang/String;)Ljava/lang/String;");
            jvm::Local<jstring> uri(static_cast<jstring>(env->CallStaticObjectMethod(outputs, insert, collection.get(), values.get(), contentType.get())), env);
            jvm::Check(env);
            return uri ? jvm::ToString(env, uri.get()) : std::string{};
        } catch (const jvm::JavaException& e) {
            storageFull = e.className == "dev.kiln.KilnRecordingOutputs$StorageFull";
            return {};
        } catch (const std::exception&) { return {}; }
    }

    std::string InsertRecordingVideo(const media::MediaStoreOutputOptions& options, bool& storageFull) {
        return InsertPending(options.collectionUri, options.contentValues, "video/mp4", storageFull);
    }

    int OpenRecordingVideo(std::string_view uri, bool& storageFull) {
        try {
            auto* env = jvm::Env();
            auto item = jvm::ToJava(env, uri);
            const auto outputs = OutputClass();
            const auto open = jvm::detail::StaticMethod(env, outputs, "openVideoFd", "(Ljava/lang/String;)I");
            const int fd = env->CallStaticIntMethod(outputs, open, item.get());
            jvm::Check(env);
            return fd;
        } catch (const jvm::JavaException& e) {
            storageFull = e.className == "dev.kiln.KilnRecordingOutputs$StorageFull";
            return -1;
        } catch (const std::exception&) { return -1; }
    }

    std::optional<std::int64_t> RecordingVideoAvailableBytes(std::string_view collection) {
        try {
            auto* env = jvm::Env();
            auto uri = jvm::ToJava(env, collection);
            const auto outputs = OutputClass();
            const auto available = jvm::detail::StaticMethod(env, outputs, "availableVideoBytes", "(Ljava/lang/String;)J");
            const auto bytes = env->CallStaticLongMethod(outputs, available, uri.get());
            jvm::Check(env);
            if (bytes >= 0) return bytes;
        } catch (const std::exception&) {}
        return std::nullopt;
    }

    static bool FinishPending(std::string_view uri, bool keep) {
        try {
            auto* env = jvm::Env();
            auto item = jvm::ToJava(env, uri);
            const auto outputs = OutputClass();
            const auto finish = jvm::detail::StaticMethod(env, outputs, "finishPending", "(Ljava/lang/String;Z)Z");
            const bool result = env->CallStaticBooleanMethod(outputs, finish, item.get(), jboolean(keep));
            jvm::Check(env);
            return result;
        } catch (const std::exception&) { return false; }
    }

    bool FinishRecordingVideo(std::string_view uri, bool keep) { return FinishPending(uri, keep); }

    std::string StoreCameraStill(const media::MediaStoreStillOutput& options, std::span<const std::uint8_t> bytes, bool raw) {
        bool storageFull = false;
        auto uri = InsertPending(options.collectionUri, options.contentValues, raw ? "image/x-adobe-dng" : "image/jpeg", storageFull);
        if (uri.empty()) return {};
        try {
            if (ui::WriteContent(uri, bytes) && FinishPending(uri, true)) return uri;
        } catch (const std::exception&) {}
        FinishPending(uri, false);
        return {};
    }
}
