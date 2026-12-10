#pragma once

// MutatorMutex (MutatorMutex.kt): one mutation at a time. A new one with the same or a higher
// priority stops the one running (its interrupt runs at once, so its cleanup happens before the
// new one starts); one with a lower priority does not start.

#include <cstdint>
#include <kiln/Function.h>
#include <functional>
#include <utility>

namespace kiln::foundation {

    enum class MutatePriority : std::uint8_t { Default, UserInput, PreventUserInput };

    class MutatorMutex {
    public:
        // mutate(priority): 0 when the running mutation has a higher priority; otherwise the
        // running one is interrupted and the returned token holds the mutex until Release.
        bool CanAcquire(MutatePriority priority) const { return m_Token == 0 || priority >= m_Priority; }
        bool IsHeld() const { return m_Token != 0; }
        std::uint64_t Acquire(MutatePriority priority, kiln::Function<void()> interrupt) {
            if (!CanAcquire(priority)) return 0;
            auto previous = std::exchange(m_Interrupt, std::move(interrupt));
            m_Priority = priority;
            const auto token = m_Token = ++m_Next;
            if (previous) previous();
            // Cancellation runs user cleanup, which may itself start another mutation.
            return IsHeld(token) ? token : 0;
        }
        void Release(std::uint64_t token) {
            if (token == 0 || token != m_Token) return;
            m_Token = 0;
            m_Interrupt = nullptr;
        }
        bool IsHeld(std::uint64_t token) const { return token != 0 && token == m_Token; }
        // tryMutate: runs `block` holding the mutex if nothing holds it; false (block not run)
        // when a mutation is in progress.
        template<typename F>
        bool TryMutate(F&& block) {
            if (m_Token != 0) return false;
            const std::uint64_t token = Acquire(MutatePriority::Default, {});
            block();
            Release(token);
            return true;
        }

    private:
        kiln::Function<void()> m_Interrupt;
        MutatePriority m_Priority = MutatePriority::Default;
        std::uint64_t m_Token = 0, m_Next = 0;
    };

}
