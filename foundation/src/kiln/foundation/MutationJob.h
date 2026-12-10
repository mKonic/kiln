#pragma once

#include "kiln/runtime/Task.h"

namespace kiln::foundation::detail {

    // Get an interrupt callback for a mutation without suspending. Cancelling the job destroys
    // its suspended coroutine frames, running their cleanup as Compose runs finally blocks.
    struct MutationJob {
        std::weak_ptr<rt::JobState> job;
        bool await_ready() const noexcept { return false; }
        template<typename P> bool await_suspend(std::coroutine_handle<P> h) noexcept {
            job = rt::detail::JobOf(h);
            return false;
        }
        auto await_resume() const { return [job = job] { if (auto j = job.lock()) rt::Job(std::move(j)).Cancel(); }; }
    };

}
