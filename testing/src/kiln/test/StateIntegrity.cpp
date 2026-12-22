#include "kiln/test/ComposeUiTest.h"

#include <algorithm>
#include <format>
#ifdef KILN_TEST_STACKTRACE
#include <stacktrace>
#endif

namespace kiln::test {
    namespace {
        // Track the block separately even if a layout or composition is currently
        // observing reads. Never subscribe the surrounding scope to the assertion.
        struct ReadSet : rt::Subscriber {
            using Subscriber::Reads;
            void OnStateChanged() override {}
        };
        thread_local bool checking = false;
    }

    // StateIntegrityRegistry / StateIntegrityChecker: like the native snapshot
    // system this is UI-thread only. Dropping a handle leaves its block registered.
    struct ComposeUiTest::Integrity final : rt::ApplyObserver {
        struct Entry {
            kiln::Function<void()> block;
            std::source_location registration;
            bool disposed = false;
        };
        std::vector<std::shared_ptr<Entry>> entries;
        std::exception_ptr pending, reported;
        std::string trace;
#ifdef KILN_TEST_STACKTRACE
        std::unordered_map<const rt::StateObject*, std::stacktrace> writes;
        std::optional<std::unordered_set<const rt::StateObject*>> watched;
        void OnWrite(const rt::StateObject* object) noexcept override {
            if (!entries.empty() && (!watched || watched->contains(object))) {
                try { writes.insert_or_assign(object, std::stacktrace::current(3)); }
                catch (...) {} // Tracing must never interfere with a write.
            }
        }
#endif
        void Remove(const std::shared_ptr<Entry>& entry) {
            if (entry->disposed) return;
            if (!checking) {
                try { rt::Observation::ApplyChanges(); }
                catch (...) { if (!pending) pending = std::current_exception(); }
            }
            entry->disposed = true;
            std::erase(entries, entry);
#ifdef KILN_TEST_STACKTRACE
            if (entries.empty()) writes.clear();
#endif
        }
        void OnApply(const std::unordered_set<rt::StateObject*>& changed) noexcept override {
            if (entries.empty() || checking) return;
            struct Guard { Guard() { checking = true; } ~Guard() { checking = false; } } guard;
            try {
                const auto copy = entries;
#ifdef KILN_TEST_STACKTRACE
                std::unordered_set<const rt::StateObject*> reads;
#else
                (void)changed;
#endif
                for (const auto& entry : copy) {
                    if (entry->disposed) continue;
                    ReadSet probe;
                    try { rt::Observation::TrackReadOnly(probe, entry->block); }
                    catch (...) {
                        if (!pending) {
                            pending = std::current_exception();
                            const auto& at = entry->registration;
                            trace = std::format("RunOnEachSnapshotApply registered at {}:{}", at.file_name(), at.line());
#ifdef KILN_TEST_STACKTRACE
                            for (const auto& [object, at] : probe.Reads()) if (changed.contains(object)) {
                                if (auto it = writes.find(object); it != writes.end())
                                    trace += "\nState was written at:\n" + std::to_string(it->second);
                            }
#endif
                        }
                    }
#ifdef KILN_TEST_STACKTRACE
                    for (const auto& [object, at] : probe.Reads()) reads.insert(object);
#endif
                }
#ifdef KILN_TEST_STACKTRACE
                writes.clear();
                if (entries == copy) watched = std::move(reads);
#endif
            } catch (...) { if (!pending) pending = std::current_exception(); }
        }
    };

    rt::ObserverHandle ComposeUiTest::RunOnEachSnapshotApply(kiln::Function<void()> block, std::source_location registration) {
        CheckUiThread();
        if (!m_Integrity) {
            m_Integrity = std::make_shared<Integrity>();
            rt::ApplyObserver::Register(m_Integrity);
        }
        auto entry = std::make_shared<Integrity::Entry>(std::move(block), registration);
        m_Integrity->entries.push_back(entry);
#ifdef KILN_TEST_STACKTRACE
        m_Integrity->watched.reset();
#endif
        return rt::ObserverHandle([weak = std::weak_ptr(m_Integrity), item = std::weak_ptr(entry)] {
            if (auto registry = weak.lock()) if (auto e = item.lock()) registry->Remove(e);
        });
    }

    void ComposeUiTest::CheckSnapshotAccess() const {
        if (checking) throw std::logic_error("A RunOnEachSnapshotApply block can't synchronize or look up nodes; assert on state instead");
    }

    void ComposeUiTest::ThrowSnapshotFailure() {
        if (m_Integrity && m_Integrity->pending) {
            m_Integrity->reported = std::exchange(m_Integrity->pending, {});
            std::rethrow_exception(m_Integrity->reported);
        }
    }

    std::string ComposeUiTest::SnapshotFailureTrace(const std::exception_ptr& failure) const {
        return m_Integrity && failure && m_Integrity->reported == failure ? m_Integrity->trace : std::string{};
    }
}
