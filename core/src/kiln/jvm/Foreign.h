#pragma once

// The JVM bridge for apps in C and Rust: what tools/gen-jvm's code for them is made of, over the
// C++ classes it writes for every app. A function the app implements gets an answer to give, at
// once or, for a suspend function, whenever it has one; a suspend function the app calls in Kotlin
// runs as a task with a number to stop it by.

#include "kiln/jvm/Jvm.h"

#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace kiln::jvm {

    // What the app's code gives back for one call. Any thread may give it; the first answer counts.
    class Answer : public std::enable_shared_from_this<Answer> {
    public:
        // What the app holds for it: good for one answer. A second one, or one after a plain
        // function returned, is logged and does nothing.
        using Handle = void*;
        static Handle ToApp(const std::shared_ptr<Answer>& a);
        static std::shared_ptr<Answer> Find(Handle h);

        static void Give(Handle h, std::shared_ptr<void> value) { Finish(h, std::move(value), {}); }
        static void Fail(Handle h, std::string message) { Finish(h, nullptr, message.empty() ? "it failed" : std::move(message)); }
        // A plain function returned: it can no longer answer.
        static void Close(Handle h);
        // The caller stopped waiting: whatever is given is dropped.
        bool Cancelled();
        // Runs when the caller stops waiting (now, when it has), on kiln's main thread.
        void OnCancel(std::function<void()> f);

        // A plain function's answer, given while it ran.
        template<typename T>
        T Take(const char* function) {
            std::lock_guard lock(m_Mutex);
            if (m_Error) throw std::runtime_error(*m_Error);
            if constexpr (!std::is_void_v<T>) {
                if (!m_Value) throw std::runtime_error(std::string(function) + " returned without an answer");
                return std::move(*static_cast<T*>(m_Value.get()));
            }
        }
        // co_await Later{ [&](Answer::Handle h) { ... } }: a suspend function's.
        struct Later {
            kiln::Function<void(Handle)> start;
            std::shared_ptr<Answer> answer = std::make_shared<Answer>();
            bool await_ready() const noexcept { return false; }
            template<typename P>
            void await_suspend(std::coroutine_handle<P> h) {
                std::shared_ptr<rt::JobState> job = h.promise().job;
                answer->m_Home = job && job->dispatcher ? job->dispatcher : &rt::Dispatcher::Main();
                answer->m_Waiter = job;
                answer->m_Waiting = h;
                if (job) job->unregister = [a = answer] { a->Cancel(); };
                start(ToApp(answer));
            }
            std::shared_ptr<Answer> await_resume() { return std::move(answer); }
        };

    private:
        static void Finish(Handle h, std::shared_ptr<void> value, std::optional<std::string> error);
        void Cancel();

        std::mutex m_Mutex;
        bool m_Cancelled = false;
        std::shared_ptr<void> m_Value;
        std::optional<std::string> m_Error;
        std::function<void()> m_OnCancel;
        rt::Dispatcher* m_Home = nullptr;   // a suspend function's caller
        std::weak_ptr<rt::JobState> m_Waiter;
        std::coroutine_handle<> m_Waiting;
    };

    // The app's calls of Kotlin's suspend functions, on kiln's main thread.
    std::int64_t StartCall(kiln::Function<rt::Task<>()> call);
    void StopCall(std::int64_t id);

    // What the app passed with a call: gone when the call is, answered or not.
    class UserData {
    public:
        UserData(void* user, void (*drop)(void*)) : m_User(user), m_Drop(drop) {}
        UserData(UserData&& o) noexcept : m_User(o.m_User), m_Drop(std::exchange(o.m_Drop, nullptr)) {}
        UserData(const UserData&) = delete;
        UserData& operator=(const UserData&) = delete;
        ~UserData() { if (m_Drop) m_Drop(m_User); }
        void* get() const { return m_User; }

    private:
        void* m_User;
        void (*m_Drop)(void*);
    };

    // The message of the exception being handled.
    std::string CurrentError();

    // --- C's values -----------------------------------------------------------------------------
    // C<T>::type is what C has for a T; To makes one (what it points to lives in the arena), From
    // copies one. The generated code adds the app's lists, structs and enums.
    class Arena {
    public:
        template<typename T>
        T* Array(std::size_t n) {
            if (n == 0) return nullptr;
            auto items = std::shared_ptr<T[]>(new T[n]());
            m_Kept.push_back(items);
            return items.get();
        }
        const char* Text(const std::string& s) { return m_Texts.emplace_back(s).c_str(); }

    private:
        std::vector<std::shared_ptr<void>> m_Kept;
        std::deque<std::string> m_Texts;
    };

    template<typename T, typename = void>
    struct C;

    template<typename T>
    struct C<T, std::enable_if_t<std::is_arithmetic_v<T>>> {
        using type = T;
        static T To(Arena&, T v) { return v; }
        static T From(T v) { return v; }
    };
    template<> struct C<std::string> {
        using type = const char*;
        static type To(Arena& a, const std::string& v) { return a.Text(v); }
        static std::string From(type v) { return v ? v : ""; }
    };
    template<> struct C<std::optional<std::string>> {
        using type = const char*;
        static type To(Arena& a, const std::optional<std::string>& v) { return v ? a.Text(*v) : nullptr; }
        static std::optional<std::string> From(type v) { return v ? std::optional<std::string>(v) : std::nullopt; }
    };
    template<typename T>
    struct C<std::optional<T>> {
        using type = const typename C<T>::type*;
        static type To(Arena& a, const std::optional<T>& v) {
            if (!v) return nullptr;
            auto* one = a.template Array<typename C<T>::type>(1);
            *one = C<T>::To(a, *v);
            return one;
        }
        static std::optional<T> From(type v) { return v ? std::optional<T>(C<T>::From(*v)) : std::nullopt; }
    };
    // A list as { const E* items; size_t count; }.
    template<typename T, typename List>
    struct ListOf {
        using type = List;
        static List To(Arena& a, const std::vector<T>& v) {
            auto* items = a.template Array<typename C<T>::type>(v.size());
            for (std::size_t i = 0; i < v.size(); ++i) items[i] = C<T>::To(a, v[i]);
            return { items, v.size() };
        }
        static std::vector<T> From(const List& v) {
            std::vector<T> out;
            out.reserve(v.count);
            for (std::size_t i = 0; v.items && i < v.count; ++i) out.push_back(C<T>::From(v.items[i]));
            return out;
        }
    };

}
