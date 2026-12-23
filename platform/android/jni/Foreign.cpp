#include "kiln/jvm/Foreign.h"

#include <android/log.h>

#include <map>

namespace kiln::jvm {

    namespace {
        std::mutex g_Mutex;
        std::map<std::uintptr_t, std::shared_ptr<Answer>> g_Answers;
        std::uintptr_t g_NextAnswer = 1;
        std::shared_ptr<Answer> Remove(Answer::Handle h) {
            std::lock_guard lock(g_Mutex);
            auto it = g_Answers.find(reinterpret_cast<std::uintptr_t>(h));
            if (it == g_Answers.end()) return nullptr;
            std::shared_ptr<Answer> a = std::move(it->second);
            g_Answers.erase(it);
            return a;
        }
    }

    Answer::Handle Answer::ToApp(const std::shared_ptr<Answer>& a) {
        std::lock_guard lock(g_Mutex);
        std::uintptr_t id = g_NextAnswer++;
        g_Answers.emplace(id, a);
        return reinterpret_cast<Handle>(id);
    }
    std::shared_ptr<Answer> Answer::Find(Handle h) {
        std::lock_guard lock(g_Mutex);
        auto it = g_Answers.find(reinterpret_cast<std::uintptr_t>(h));
        return it == g_Answers.end() ? nullptr : it->second;
    }
    void Answer::Close(Handle h) { Remove(h); }

    void Answer::Finish(Handle h, std::shared_ptr<void> value, std::optional<std::string> error) {
        std::shared_ptr<Answer> a = Remove(h);
        if (!a) {
            __android_log_print(ANDROID_LOG_ERROR, "kiln", "JVM bridge: an answer after the call was answered or had returned; ignored");
            return;
        }
        std::function<void()> onCancel;   // goes outside the lock
        rt::Dispatcher* home;
        {
            std::lock_guard lock(a->m_Mutex);
            a->m_Value = std::move(value);
            a->m_Error = std::move(error);
            onCancel = std::move(a->m_OnCancel);
            home = a->m_Cancelled ? nullptr : a->m_Home;
        }
        if (!home) return;
        home->PostFromAnyThread([a] {
            if (a->Cancelled()) return;
            auto j = a->m_Waiter.lock();
            if (j) {
                if (j->cancelled) return;
                j->unregister = nullptr;
            }
            rt::ResumeJob(j, a->m_Waiting);
        });
    }

    bool Answer::Cancelled() {
        std::lock_guard lock(m_Mutex);
        return m_Cancelled;
    }

    void Answer::OnCancel(std::function<void()> f) {
        {
            std::lock_guard lock(m_Mutex);
            if (!m_Cancelled) { m_OnCancel = std::move(f); return; }
        }
        rt::Dispatcher::Main().PostFromAnyThread(std::move(f));
    }

    void Answer::Cancel() {
        std::function<void()> f;
        {
            std::lock_guard lock(m_Mutex);
            m_Cancelled = true;
            f = std::move(m_OnCancel);
        }
        if (f) f();
    }

    std::string CurrentError() {
        try {
            throw;
        } catch (const std::exception& e) {
            return *e.what() ? e.what() : "it failed";
        } catch (...) {
            return "it failed";
        }
    }

    namespace {
        std::map<std::int64_t, rt::Job> g_Started;   // main thread
        std::int64_t g_NextStarted = 1;
        rt::Task<> Run(std::int64_t id, kiln::Function<rt::Task<>()> call) {
            co_await call();
            detail::MainDispatcher()->Post([id] { g_Started.erase(id); });
        }
    }

    std::int64_t StartCall(kiln::Function<rt::Task<>()> call) {
        detail::EnsureMainPump();
        std::int64_t id = g_NextStarted++;
        g_Started.emplace(id, rt::Launch(*detail::MainDispatcher(), Run(id, std::move(call))));
        return id;
    }
    void StopCall(std::int64_t id) {
        // Later: it may be stopping itself, from its own answer.
        if (rt::Dispatcher* main = detail::MainDispatcher()) main->PostFromAnyThread([id] { g_Started.erase(id); });
    }

}

// The kiln crate's (bindings/rust/kiln/src/bridge.rs): values cross as Codec's bytes.
extern "C" {
    void kiln_bridge_answer(void* answer, const char* error, const std::uint8_t* bytes, std::size_t count) {
        using kiln::jvm::Answer;
        if (error) Answer::Fail(answer, error);
        else Answer::Give(answer, std::make_shared<std::vector<std::uint8_t>>(bytes, bytes + count));
    }
    bool kiln_bridge_answer_is_cancelled(void* answer) {
        auto a = kiln::jvm::Answer::Find(answer);
        return !a || a->Cancelled();
    }
    void kiln_bridge_answer_on_cancel(void* answer, void (*call)(void*), void* user, void (*drop)(void*)) {
        auto data = std::make_shared<kiln::jvm::UserData>(user, drop);
        if (auto a = kiln::jvm::Answer::Find(answer)) a->OnCancel([call, data] { call(data->get()); });
    }
    void kiln_bridge_stop(std::int64_t call) { kiln::jvm::StopCall(call); }
}
