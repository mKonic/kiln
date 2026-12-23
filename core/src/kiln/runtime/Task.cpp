#include "kiln/runtime/Task.h"
#include "kiln/runtime/EffectContext.h"
#include <kiln/Function.h>

#include <algorithm>
#include <atomic>
#include <utility>

namespace kiln::rt {

    namespace {
        std::mutex tracerMutex;
        std::shared_ptr<UiDispatcherTracer> dispatcherTracer;
        std::atomic<bool> tracerInstalled{ false };
        std::atomic<std::int64_t> nextFlow{ 1 };

        std::shared_ptr<UiDispatcherTracer> EnabledTracer() {
            if (!tracerInstalled.load(std::memory_order_acquire)) return {};
            std::shared_ptr<UiDispatcherTracer> tracer;
            {
                std::lock_guard lock(tracerMutex);
                tracer = dispatcherTracer;
            }
            if (tracer && !tracer->IsEnabled()) tracer.reset();
            return tracer;
        }
        struct DispatchSection {
            UiDispatcherTracer* tracer;
            DispatchSection(UiDispatcherTracer* t, std::string_view name, std::span<const std::int64_t> flows = {}) : tracer(t) {
                if (tracer) tracer->BeginSection(name, flows);
            }
            ~DispatchSection() { if (tracer) tracer->EndSection(); }
        };
    }

    void Dispatcher::SetTracer(std::shared_ptr<UiDispatcherTracer> tracer) {
        std::lock_guard lock(tracerMutex);
        dispatcherTracer.swap(tracer);
        tracerInstalled.store(bool(dispatcherTracer), std::memory_order_release);
    }
    void Dispatcher::RemoveTracer() { SetTracer(nullptr); }

    namespace { std::atomic<Dispatcher*> uiDispatcher{ nullptr }; }
    Dispatcher::Dispatcher() {
        Dispatcher* none = nullptr;
        uiDispatcher.compare_exchange_strong(none, this);
    }
    Dispatcher::~Dispatcher() {
        Dispatcher* self = this;
        uiDispatcher.compare_exchange_strong(self, nullptr);
    }
    Dispatcher& Dispatcher::Ui() {
        Dispatcher* ui = uiDispatcher.load();
        return ui ? *ui : Main();
    }
    void Dispatcher::BecomeUi() { uiDispatcher.store(this); }

    // Other threads may still post to it when its thread ends, as the pools do while the process
    // exits, so it stays allocated and only closes.
    Dispatcher& Dispatcher::Main() {
        thread_local constinit Dispatcher* mine = nullptr;
        if (mine) return *mine;
        static std::mutex& mutex = *new std::mutex;
        static auto& all = *new std::vector<std::unique_ptr<Dispatcher>>;   // never destroyed, as they are not
        {
            std::lock_guard lock(mutex);
            mine = all.emplace_back(std::make_unique<Dispatcher>()).get();
        }
        struct End { Dispatcher* d; ~End() { d->Close(); } };
        thread_local End end{ mine };
        return *mine;
    }

    void Dispatcher::Close() {
        Dispatcher* self = this;
        uiDispatcher.compare_exchange_strong(self, nullptr);
        std::deque<Posted> queue;
        kiln::Function<void()> remoteWake;
        {
            std::lock_guard lock(m_QueueMutex);
            m_Closed = true;
            queue.swap(m_Queue);
            remoteWake = std::move(m_RemoteWake);
            m_RemoteWake = {};
        }
        wake = {};
        requestFrame = {};
        m_FrameWaiters.clear();
        m_Timers.clear();
    }

    void Dispatcher::Post(kiln::Function<void()> fn) { Enqueue(std::move(fn), false); }
    void Dispatcher::PostFromAnyThread(kiln::Function<void()> fn) { Enqueue(std::move(fn), true); }

    void Dispatcher::Enqueue(kiln::Function<void()> fn, bool remote) {
        const auto tracer = EnabledTracer();
        const std::int64_t flow = tracer ? nextFlow.fetch_add(1, std::memory_order_relaxed) : 0;
        if (tracer) tracer->Instant("UiDispatcher:Queued", { &flow, 1 });
        std::size_t size;
        {
            std::lock_guard lock(m_QueueMutex);
            m_Queue.push_back({ std::move(fn), flow });
            size = m_Queue.size();
            if (m_Closed) return;   // never runs, and is not destroyed: this may be another thread than what it holds belongs to
            if (remote && m_RemoteWake) m_RemoteWake();
        }
        if (tracer) tracer->Counter("UiDispatcher:QueueSize", std::int64_t(size));
        if (!remote && wake) wake();
    }

    void Dispatcher::RunPending() { Drain("UiDispatcher:HandlerRun"); }

    void Dispatcher::Drain(std::string_view section) {
        // AndroidUiDispatcher.performTrampolineDispatch: take one at a time. A task posted
        // by another thread during the drain also runs before this frame's callbacks.
        {
            const auto tracer = EnabledTracer();
            DispatchSection dispatch(tracer.get(), section);
            for (;;) {
                std::optional<Posted> task;
                std::size_t size;
                {
                    std::lock_guard lock(m_QueueMutex);
                    if (!m_Queue.empty()) {
                        task.emplace(std::move(m_Queue.front()));
                        m_Queue.pop_front();
                    }
                    size = m_Queue.size();
                }
                if (tracer) tracer->Counter("UiDispatcher:QueueSize", std::int64_t(size));
                if (!task) break;
                if (tracer && !task->flowId) task->flowId = nextFlow.fetch_add(1, std::memory_order_relaxed);
                DispatchSection work(tracer.get(), "UiDispatcher:UiTask", { &task->flowId, 1 });
                task->run();
            }
        }
        const auto now = Now();
        std::vector<Timer> due;
        for (auto it = m_Timers.begin(); it != m_Timers.end();) {
            if (it->at <= now) { due.push_back(*it); it = m_Timers.erase(it); }
            else ++it;
        }
        std::sort(due.begin(), due.end(), [](const Timer& a, const Timer& b) { return a.at < b.at || (a.at == b.at && a.id < b.id); });
        for (auto& t : due) {
            auto job = t.job.lock();
            if (!job || job->cancelled) continue;
            job->unregister = nullptr;
            ResumeJob(job, t.h);
        }
    }

    void Dispatcher::RunFrame(std::int64_t frameTimeNanos) {
        Drain("UiDispatcher:ChoreographerFrame");
        m_LastFrameNanos = frameTimeNanos;
        auto waiters = std::move(m_FrameWaiters);
        m_FrameWaiters.clear();
        for (auto& w : waiters) {
            auto job = w.job.lock();
            if (!job || job->cancelled) continue;
            if (job->gate && job->gate->held) { m_FrameWaiters.push_back(std::move(w)); continue; }   // waits for its window
            job->unregister = nullptr;
            *w.out = frameTimeNanos;
            ResumeJob(job, w.h);
        }
    }

    std::optional<Dispatcher::Clock::time_point> Dispatcher::NextTimer() const {
        std::optional<Clock::time_point> next;
        for (const auto& t : m_Timers)
            if (!next || t.at < *next) next = t.at;
        return next;
    }

    bool Dispatcher::HasFrameWaiters() const {
        for (const auto& w : m_FrameWaiters) {
            auto job = w.job.lock();
            if (job && !job->cancelled && !(job->gate && job->gate->held)) return true;
        }
        return false;
    }

    void Dispatcher::AddFrameWaiter(std::coroutine_handle<> h, std::int64_t* out, const std::shared_ptr<JobState>& job) {
        const std::uint64_t id = m_NextId++;
        m_FrameWaiters.push_back({ id, h, out, job });
        job->unregister = [this, id] {
            std::erase_if(m_FrameWaiters, [id](const FrameWaiter& w) { return w.id == id; });
        };
        if (requestFrame) requestFrame();
    }

    void Dispatcher::AddTimer(Clock::time_point at, std::coroutine_handle<> h, const std::shared_ptr<JobState>& job) {
        const std::uint64_t id = m_NextId++;
        m_Timers.push_back({ id, at, h, job });
        job->unregister = [this, id] {
            std::erase_if(m_Timers, [id](const Timer& t) { return t.id == id; });
        };
        if (wake) wake();
    }

    namespace {
        // A root task that ended by throwing: free its frames, then let the exception reach the
        // caller (an uncaught exception, which ends the app as on Android).
        void RethrowJobError(const std::shared_ptr<JobState>& job) {
            if (!job->done || !job->error || job->resuming > 0) return;
            const std::exception_ptr error = std::exchange(job->error, nullptr);
            if (job->root) { job->root.destroy(); job->root = {}; }
            std::rethrow_exception(error);
        }
    }

    void ResumeJob(const std::shared_ptr<JobState>& job, std::coroutine_handle<> h) {
        if (!job) { h.resume(); return; }
        EffectContext::Scope context(job->context);
        ++job->resuming;
        h.resume();
        --job->resuming;
        // Cancelled from inside the resume: the frames are no longer running.
        if (job->cancelled && job->resuming == 0 && job->root) { job->root.destroy(); job->root = {}; }
        RethrowJobError(job);
    }

    void Job::Cancel() {
        if (!m_State || m_State->cancelled) return;
        m_State->cancelled = true;
        if (m_State->unregister) { m_State->unregister(); m_State->unregister = nullptr; }
        // Running (this cancel came from inside it): ResumeJob frees the frames when it returns.
        if (m_State->resuming > 0) return;
        // Destroying the root frame destroys its locals, including any awaited child Task, which
        // destroys the child's frame in turn.
        if (m_State->root) { m_State->root.destroy(); m_State->root = {}; }
    }

    void CancelJob(const std::shared_ptr<JobState>& job) { if (job) Job(job).Cancel(); }

    namespace { thread_local std::shared_ptr<const FrameGate> t_LaunchGate; }
    FrameGateScope::FrameGateScope(std::shared_ptr<const FrameGate> gate) : m_Previous(std::move(t_LaunchGate)) { t_LaunchGate = std::move(gate); }
    FrameGateScope::~FrameGateScope() { t_LaunchGate = std::move(m_Previous); }

    Job Launch(Dispatcher& dispatcher, Task<> task, std::shared_ptr<const FrameGate> gate) {
        if (!gate) gate = t_LaunchGate;
        auto state = std::make_shared<JobState>();
        state->dispatcher = &dispatcher;
        state->gate = std::move(gate);
        state->context = EffectContext::Current();
        auto h = task.Release();
        h.promise().job = state;
        state->root = h;
        Job job(state);
        ResumeJob(state, h);
        if (state->done && state->root) {   // completed synchronously: free the frame now
            state->root.destroy();
            state->root = {};
        }
        return job;
    }

}
