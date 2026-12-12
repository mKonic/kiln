#pragma once

#include <kiln/Function.h>
#include <memory>
#include <unordered_set>

namespace kiln::rt {
    class StateObject;

    // As in Snapshot, discarding a handle doesn't dispose its registration.
    class ObserverHandle {
    public:
        explicit ObserverHandle(kiln::Function<void()> dispose) : m_Dispose(std::move(dispose)) {}
        void Dispose() const { if (m_Dispose) m_Dispose(); }
    private:
        kiln::Function<void()> m_Dispose;
    };

    // UI-thread hooks for tracing changes, independent of subscriptions to individual
    // state objects. Observation holds only weak references. Hooks must not throw.
    class ApplyObserver {
    public:
        virtual ~ApplyObserver();
        static void Register(const std::shared_ptr<ApplyObserver>& observer);
        virtual void OnWrite(const StateObject*) noexcept {}
        virtual void OnApply(const std::unordered_set<StateObject*>& changed) noexcept = 0;
    };
}
