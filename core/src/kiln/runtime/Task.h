#pragma once

// Main-thread coroutines (architecture 3.7): what Compose does with kotlinx.coroutines on
// AndroidUiDispatcher (14 §dispatcher). A Task is lazy; Launch() starts it on the dispatcher and
// returns a Job that cancels it. Cancelling destroys the suspended frames, so RAII is `finally`.
//
//   kiln::rt::Task<> Blink(State<bool>& on) {
//       for (;;) { co_await Delay(500); on.Set(!on.Peek()); }
//   }
//   Job job = Launch(dispatcher, Blink(on));   // job.Cancel() or ~Job stops it

#include <chrono>
#include <kiln/Function.h>
#include <coroutine>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace kiln::rt {

    class Dispatcher;
    class EffectContext;

    // Shared by every frame of one launched task tree.
    // Holds a job's frames: while `held`, its NextFrame waits (an animation does not start). A
    // dialog's content is gated until its window can show it, so its first frame is the
    // animation's first, as when Compose composes it into the window's own surface.
    struct FrameGate { bool held = false; };

    struct JobState {
        Dispatcher* dispatcher = nullptr;
        std::shared_ptr<const FrameGate> gate;
        std::shared_ptr<const EffectContext> context;
        bool cancelled = false;
        bool done = false;
        // What escaped the root task: rethrown where it was resumed (the dispatcher's caller), as
        // kotlinx hands a launch's uncaught exception to the thread's handler.
        std::exception_ptr error;
        kiln::Function<void()> unregister;   // removes the current suspension from the dispatcher
        std::coroutine_handle<> root;
        // Resumes of this job's coroutines in progress: a cancel while one runs (the coroutine
        // cancelling itself through what it calls) frees the frames once it returns.
        int resuming = 0;
    };

    // Resumes a suspended coroutine of `job` (null: untracked); frames cancelled meanwhile are
    // freed when it returns.
    void ResumeJob(const std::shared_ptr<JobState>& job, std::coroutine_handle<> h);

    template<typename T = void> class Task;

    namespace detail {
        struct PromiseBase {
            std::shared_ptr<JobState> job;
            std::coroutine_handle<> continuation;
            std::exception_ptr error;
            std::suspend_always initial_suspend() noexcept { return {}; }
            struct Final {
                bool await_ready() noexcept { return false; }
                template<typename P>
                std::coroutine_handle<> await_suspend(std::coroutine_handle<P> h) noexcept {
                    auto& p = h.promise();
                    if (p.continuation) return p.continuation;
                    if (p.job) { p.job->done = true; p.job->error = p.error; }
                    return std::noop_coroutine();
                }
                void await_resume() noexcept {}
            };
            Final final_suspend() noexcept { return {}; }
            void unhandled_exception() { error = std::current_exception(); }
        };
    }

    template<typename T>
    class Task {
    public:
        struct promise_type : detail::PromiseBase {
            std::optional<T> value;
            Task get_return_object() { return Task(std::coroutine_handle<promise_type>::from_promise(*this)); }
            void return_value(T v) { value = std::move(v); }
        };
        Task(Task&& o) noexcept : m_H(std::exchange(o.m_H, {})) {}
        Task& operator=(Task&& o) noexcept { if (this != &o) { Reset(); m_H = std::exchange(o.m_H, {}); } return *this; }
        ~Task() { Reset(); }

        bool await_ready() const noexcept { return false; }
        template<typename P>
        std::coroutine_handle<> await_suspend(std::coroutine_handle<P> parent) noexcept {
            m_H.promise().job = parent.promise().job;
            m_H.promise().continuation = parent;
            return m_H;
        }
        T await_resume() {
            if (m_H.promise().error) std::rethrow_exception(m_H.promise().error);
            return std::move(*m_H.promise().value);
        }
        std::coroutine_handle<promise_type> Handle() const { return m_H; }
        std::coroutine_handle<promise_type> Release() { return std::exchange(m_H, {}); }

    private:
        explicit Task(std::coroutine_handle<promise_type> h) : m_H(h) {}
        void Reset() { if (m_H) m_H.destroy(); m_H = {}; }
        std::coroutine_handle<promise_type> m_H;
    };

    template<>
    class Task<void> {
    public:
        struct promise_type : detail::PromiseBase {
            Task get_return_object() { return Task(std::coroutine_handle<promise_type>::from_promise(*this)); }
            void return_void() {}
        };
        Task(Task&& o) noexcept : m_H(std::exchange(o.m_H, {})) {}
        Task& operator=(Task&& o) noexcept { if (this != &o) { Reset(); m_H = std::exchange(o.m_H, {}); } return *this; }
        ~Task() { Reset(); }

        bool await_ready() const noexcept { return false; }
        template<typename P>
        std::coroutine_handle<> await_suspend(std::coroutine_handle<P> parent) noexcept {
            m_H.promise().job = parent.promise().job;
            m_H.promise().continuation = parent;
            return m_H;
        }
        void await_resume() { if (m_H.promise().error) std::rethrow_exception(m_H.promise().error); }
        std::coroutine_handle<promise_type> Handle() const { return m_H; }
        std::coroutine_handle<promise_type> Release() { return std::exchange(m_H, {}); }

    private:
        explicit Task(std::coroutine_handle<promise_type> h) : m_H(h) {}
        void Reset() { if (m_H) m_H.destroy(); m_H = {}; }
        std::coroutine_handle<promise_type> m_H;
    };

    // Owns a launched task. Destroying or cancelling it stops the task at its current suspension.
    class Job {
    public:
        Job() = default;
        explicit Job(std::shared_ptr<JobState> s) : m_State(std::move(s)) {}
        Job(Job&&) noexcept = default;
        Job& operator=(Job&& o) noexcept { if (this != &o) { Cancel(); m_State = std::move(o.m_State); } return *this; }
        Job(const Job&) = delete;
        Job& operator=(const Job&) = delete;
        ~Job() { Cancel(); }

        void Cancel();
        bool Active() const { return m_State && !m_State->done && !m_State->cancelled; }
        bool Done() const { return !m_State || m_State->done; }
        bool Cancelled() const { return m_State && m_State->cancelled; }

    private:
        std::shared_ptr<JobState> m_State;
    };

    // AndroidUiDispatcher.android.kt: a Queued instant and a UiTask section share a flow
    // ID. Posting and queue counters can come from any thread. Sections run on the UI
    // thread. Implementations must not throw or keep the borrowed spans.
    class UiDispatcherTracer {
    public:
        virtual ~UiDispatcherTracer() = default;
        virtual bool IsEnabled() const = 0;
        virtual void Instant(std::string_view name, std::span<const std::int64_t> flowIds) = 0;
        virtual void BeginSection(std::string_view name, std::span<const std::int64_t> flowIds) = 0;
        virtual void EndSection() = 0;
        virtual void Counter(std::string_view name, std::int64_t value) = 0;
    };

    // The main-thread dispatcher: a task queue drained before each frame and on idle, frame
    // waiters resumed together with the vsync time, and timers.
    class Dispatcher {
    public:
        using Clock = std::chrono::steady_clock;

        // Process-wide, including dispatchers that already exist. In-flight sections
        // always close on the tracer they opened on.
        static void SetTracer(std::shared_ptr<UiDispatcherTracer> tracer);
        static void RemoveTracer();

        void Post(kiln::Function<void()> fn);
        // Thread-safe, with the same FIFO order as Post. Wakes the host through the
        // remote wake (which must be safe to call from any thread).
        void PostFromAnyThread(kiln::Function<void()> fn);
        void SetRemoteWake(kiln::Function<void()> fn) { std::lock_guard lock(m_QueueMutex); m_RemoteWake = std::move(fn); }
        // Runs posted work, then due timers, on an idle wake.
        void RunPending();
        // Drains pending work before resuming every NextFrame() waiter at the same vsync.
        void RunFrame(std::int64_t frameTimeNanos);
        // The frame time RunFrame last ran with (AnimationUtils.currentAnimationTimeMillis while drawing).
        std::int64_t LastFrameTimeNanos() const { return m_LastFrameNanos; }
        // Waiters a frame would resume (not those behind a held gate).
        bool HasFrameWaiters() const;
        // Earliest timer deadline, if any (the host arms a wake-up for it).
        std::optional<Clock::time_point> NextTimer() const;
        // This dispatcher's time: the clock plus whatever a test advanced it by. Timers are due by it.
        Clock::time_point Now() const { return (m_Virtual ? Clock::time_point{} : Clock::now()) + m_Advanced; }
        // Tests: moves Now() forward without waiting (Compose's mainClock.advanceTimeBy). Due
        // timers run at the next RunPending.
        void AdvanceTimeBy(Clock::duration d) { m_Advanced += d; }
        // Virtual time: Now() moves only by AdvanceTimeBy (a host with a fixed frame clock keeps
        // timers on the same time as frames, so a run is the same every time).
        void SetVirtualTime(bool on) { m_Virtual = on; }
        bool VirtualTime() const { return m_Virtual; }

        // Host hooks: request a frame when someone waits for one, wake when work is posted.
        kiln::Function<void()> requestFrame;
        kiln::Function<void()> wake;

        // Used by the awaitables.
        void AddFrameWaiter(std::coroutine_handle<> h, std::int64_t* out, const std::shared_ptr<JobState>& job);
        void AddTimer(Clock::time_point at, std::coroutine_handle<> h, const std::shared_ptr<JobState>& job);

        static Dispatcher& Main();   // the thread's dispatcher
        // The UI thread's, from any thread (Main() is the calling thread's own).
        static Dispatcher& Ui();
        // This one is the UI thread's: the platform says so. Until then it is the first one made.
        void BecomeUi();
        Dispatcher();
        ~Dispatcher();

    private:
        struct FrameWaiter { std::uint64_t id; std::coroutine_handle<> h; std::int64_t* out; std::weak_ptr<JobState> job; };
        struct Timer { std::uint64_t id; Clock::time_point at; std::coroutine_handle<> h; std::weak_ptr<JobState> job; };
        struct Posted { kiln::Function<void()> run; std::int64_t flowId; };
        void Enqueue(kiln::Function<void()> fn, bool remote);
        void Close();   // its thread has ended
        void Drain(std::string_view section);
        std::mutex m_QueueMutex;
        std::deque<Posted> m_Queue;
        bool m_Closed = false;   // under m_QueueMutex
        kiln::Function<void()> m_RemoteWake;
        std::vector<FrameWaiter> m_FrameWaiters;
        std::vector<Timer> m_Timers;
        std::uint64_t m_NextId = 1;
        std::int64_t m_LastFrameNanos = 0;
        Clock::duration m_Advanced{};
        bool m_Virtual = false;
    };

    // Starts `task` now (it runs until its first suspension) under a new Job.
    // The Job must be kept: dropping it cancels the task.
    // Without a gate, a launch takes the one in effect (FrameGateScope): what a composition starts
    // while it recomposes or applies (its nodes attaching) follows its gate.
    [[nodiscard]] Job Launch(Dispatcher& dispatcher, Task<> task, std::shared_ptr<const FrameGate> gate = {});
    class FrameGateScope {
    public:
        explicit FrameGateScope(std::shared_ptr<const FrameGate> gate);
        ~FrameGateScope();
        FrameGateScope(const FrameGateScope&) = delete;
        FrameGateScope& operator=(const FrameGateScope&) = delete;
    private:
        std::shared_ptr<const FrameGate> m_Previous;
    };

    namespace detail {
        template<typename P> std::shared_ptr<JobState> JobOf(std::coroutine_handle<P> h) { return h.promise().job; }
    }

    // Cancels the job (as Job::Cancel) from what runs in it or alongside it, e.g. a mutex
    // cancelling the coroutine of the mutation it replaces.
    void CancelJob(const std::shared_ptr<JobState>& job);
    // co_await ThisJob{} -> the running coroutine's job (resumes at once).
    struct ThisJob {
        std::shared_ptr<JobState> job;
        bool await_ready() const noexcept { return false; }
        template<typename P> bool await_suspend(std::coroutine_handle<P> h) { job = detail::JobOf(h); return false; }
        std::shared_ptr<JobState> await_resume() { return std::move(job); }
    };

    // co_await NextFrame() -> frame time in nanoseconds (withFrameNanos).
    struct NextFrame {
        std::int64_t time = 0;
        bool await_ready() const noexcept { return false; }
        template<typename P> void await_suspend(std::coroutine_handle<P> h) {
            auto job = detail::JobOf(h);
            job->dispatcher->AddFrameWaiter(h, &time, job);
        }
        std::int64_t await_resume() const noexcept { return time; }
    };

    // co_await GateOpen{gate}: the first frame after `gate` opens (at once when it is not held).
    // An animation started from outside a dialog's content (a sheet's show) waits on the
    // dialog's gate this way, so it starts on the window's first visible frame.
    struct GateOpen {
        std::shared_ptr<const FrameGate> gate;
        std::shared_ptr<const FrameGate> saved;
        JobState* job = nullptr;
        std::int64_t time = 0;
        bool await_ready() const noexcept { return !gate || !gate->held; }
        template<typename P> void await_suspend(std::coroutine_handle<P> h) {
            auto j = detail::JobOf(h);
            job = j.get();
            saved = j->gate;
            j->gate = gate;   // this wait only: the job's own gate comes back after it
            j->dispatcher->AddFrameWaiter(h, &time, j);
        }
        void await_resume() noexcept { if (job) job->gate = std::move(saved); }
    };

    // withFrameMillis: the next frame's time in milliseconds.
    inline Task<std::int64_t> NextFrameMillis() { co_return (co_await NextFrame()) / 1000000; }

    // co_await Delay(ms)
    struct Delay {
        std::chrono::milliseconds ms;
        explicit Delay(std::int64_t millis) : ms(millis) {}
        bool await_ready() const noexcept { return ms.count() <= 0; }
        template<typename P> void await_suspend(std::coroutine_handle<P> h) {
            auto job = detail::JobOf(h);
            job->dispatcher->AddTimer(job->dispatcher->Now() + ms, h, job);
        }
        void await_resume() const noexcept {}
    };

    // co_await AwaitCancellation{}: never resumes; the job's cancellation destroys the frames,
    // so destructors of the waiting task's locals are its `finally`.
    struct AwaitCancellation {
        bool await_ready() const noexcept { return false; }
        void await_suspend(std::coroutine_handle<>) const noexcept {}
        void await_resume() const noexcept {}
    };

    // co_await Yield(): resume after the work already queued.
    struct Yield {
        bool await_ready() const noexcept { return false; }
        template<typename P> void await_suspend(std::coroutine_handle<P> h) {
            auto job = detail::JobOf(h);
            job->dispatcher->AddTimer(job->dispatcher->Now(), h, job);
        }
        void await_resume() const noexcept {}
    };

}
