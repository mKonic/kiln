#include "kiln/runtime/State.h"
#include "kiln/runtime/ApplyObserver.h"
#include <kiln/Function.h>

namespace kiln::rt {

    namespace {
        struct Read {
            Subscriber* subscriber;
            std::uint64_t version;
        };
        struct Registry {
            Subscriber* reader = nullptr;
            bool untracked = false;
            std::unordered_map<StateObject*, std::vector<Read>> readers;
            std::unordered_set<StateObject*> changed;
            std::vector<StateObject*> inOrder;   // of the writes: readers are told in it, not by address
            std::vector<std::weak_ptr<ApplyObserver>> observers;
            kiln::Function<void()> listener;
            std::unordered_set<Subscriber*>* notifying = nullptr;
        };
        // A thread's registry goes with the thread's other thread_locals, before static objects
        // on the main thread; a static holding a state (a lifecycle registry) forgets itself
        // later. Past that point the thread gets a registry that is never destroyed.
        thread_local bool t_ReadOnly = false;
        thread_local bool t_RegistryGone = false;   // trivially destructible: readable to the end
        struct RegistryHolder {
            Registry registry;
            ~RegistryHolder() { t_RegistryGone = true; }
        };
        Registry& R() {
            if (t_RegistryGone) [[unlikely]] {
                thread_local Registry* late = new Registry;   // left to the process's exit
                return *late;
            }
            thread_local RegistryHolder holder;
            return holder.registry;
        }
    }

    ApplyObserver::~ApplyObserver() { std::erase_if(R().observers, [](const auto& weak) { return weak.expired(); }); }
    void ApplyObserver::Register(const std::shared_ptr<ApplyObserver>& observer) { R().observers.push_back(observer); }

    Subscriber::~Subscriber() { Observation::Forget(this); }
    void Subscriber::Unsubscribe() { Observation::Forget(this); }

    StateObject::~StateObject() { Observation::Forget(this); }
    void StateObject::RecordRead() const { Observation::OnRead(this); }
    void StateObject::RecordWrite() { ++m_Version; Observation::OnWrite(this); }

    void Observation::OnRead(const StateObject* object) {
        Registry& r = R();
        if (!r.reader || r.untracked) return;
        auto* obj = const_cast<StateObject*>(object);
        // A scope may read a write made earlier in this very composition. It already
        // saw that change. Keep the *first* version so a later backwards write still
        // invalidates the scope even if it reads the object again before returning.
        const auto [mine, added] = r.reader->m_Reads.try_emplace(obj);
        if (!added) return;
        auto& readers = r.readers[obj];
        mine->second = readers.size();
        readers.push_back({ r.reader, obj->Version() });
    }

    void Observation::OnWrite(StateObject* object) {
        Registry& r = R();
        const bool first = r.changed.empty();
        if (r.changed.insert(object).second) r.inOrder.push_back(object);
        if (!r.observers.empty()) {
            const auto observers = r.observers;
            for (const auto& weak : observers) if (auto o = weak.lock()) o->OnWrite(object);
        }
        if (first && r.listener) r.listener();
    }

    void Observation::Forget(StateObject* object) {
        Registry& r = R();
        if (auto it = r.readers.find(object); it != r.readers.end()) {
            for (const Read& read : it->second) read.subscriber->m_Reads.erase(object);
            r.readers.erase(it);
        }
        r.changed.erase(object);   // left in inOrder: without readers it is only an address
    }

    void Observation::Forget(Subscriber* subscriber) {
        Registry& r = R();
        for (const auto& [obj, at] : subscriber->m_Reads) {
            const auto it = r.readers.find(obj);
            if (it == r.readers.end()) continue;
            // The last reader takes its place: a state all the content reads (a theme) has
            // thousands, and a search for each of them would add up.
            auto& readers = it->second;
            if (at >= readers.size() || readers[at].subscriber != subscriber) continue;   // read on another thread
            if (at + 1 < readers.size()) {
                readers[at] = readers.back();
                readers[at].subscriber->m_Reads[obj] = at;
            }
            readers.pop_back();
        }
        if (!subscriber->m_Reads.empty()) subscriber->m_Reads.clear();
        if (r.reader == subscriber) r.reader = nullptr;
        if (r.notifying) r.notifying->erase(subscriber);
    }

    void Observation::Track(Subscriber& subscriber, const kiln::Function<void()>& fn) {
        Registry& r = R();
        // Only the outermost run starts the reads over: a run nested in one of the same
        // subscriber (directly or through another) adds to them (SnapshotStateObserver).
        if (subscriber.m_TrackDepth == 0) Forget(&subscriber);
        Subscriber* outer = r.reader;
        const bool outerUntracked = r.untracked;
        r.reader = &subscriber;
        r.untracked = false;
        ++subscriber.m_TrackDepth;
        struct Restore { Registry& r; Subscriber* o; bool u; Subscriber& s; ~Restore() { r.reader = o; r.untracked = u; --s.m_TrackDepth; } } restore{ r, outer, outerUntracked, subscriber };
        fn();
    }

    bool Observation::ReadOnly() { return t_ReadOnly; }

    void Observation::TrackReadOnly(Subscriber& subscriber, const kiln::Function<void()>& fn) {
        struct Restore { bool previous; ~Restore() { t_ReadOnly = previous; } } restore{ t_ReadOnly };
        t_ReadOnly = true;
        Track(subscriber, fn);
    }

    void Observation::Untracked(const kiln::Function<void()>& fn) {
        Registry& r = R();
        const bool outer = r.untracked;
        r.untracked = true;
        struct Restore { Registry& r; bool u; ~Restore() { r.untracked = u; } } restore{ r, outer };
        fn();
    }

    bool Observation::HasPendingChanges() { return !R().changed.empty(); }
    void Observation::SetChangeListener(kiln::Function<void()> listener) { R().listener = std::move(listener); }

    bool Observation::ApplyChanges() {
        Registry& r = R();
        if (r.changed.empty()) return false;
        std::unordered_set<StateObject*> changed;
        changed.swap(r.changed);
        const auto inOrder = std::exchange(r.inOrder, {});
        if (!r.observers.empty()) {
            const auto observers = r.observers;
            for (const auto& weak : observers) if (auto o = weak.lock()) o->OnApply(changed);
        }
        // Collect first: notifying can re-track subscribers and mutate the reader lists.
        std::vector<Subscriber*> notify;
        std::unordered_set<Subscriber*> seen;
        for (StateObject* obj : inOrder)
            if (auto it = r.readers.find(obj); it != r.readers.end())
                for (const auto& [s, version] : it->second)
                    if (version != obj->Version() && seen.insert(s).second) notify.push_back(s);
        // A subscriber disposed by an earlier notification (a scope removed by its parent's
        // recomposition) is dropped from `seen` by Forget and skipped here.
        r.notifying = &seen;
        for (Subscriber* s : notify)
            if (seen.count(s)) s->OnStateChanged();
        r.notifying = nullptr;
        return true;
    }

    DerivedBase::~DerivedBase() = default;

    bool DerivedBase::Stale() {
        if (!m_HasComputed) return true;
        // Reads() only holds live objects (Forget removes destroyed ones). Refresh derived
        // dependencies first so their versions are current.
        for (const auto& [dep, at] : Reads()) {
            if (auto* d = dynamic_cast<DerivedBase*>(dep)) d->Refresh();
            auto it = m_DepVersions.find(dep);
            if (it == m_DepVersions.end() || it->second != dep->Version()) return true;
        }
        return false;
    }

    void DerivedBase::Compute() {
        bool changed = false;
        Observation::Track(*this, [&] { changed = Recompute(); });
        m_HasComputed = true;
        m_DepVersions.clear();
        for (const auto& [dep, at] : Reads()) m_DepVersions[dep] = dep->Version();
        if (changed) ++m_Version;
        if (!m_AnnouncedVersionSet) { m_AnnouncedVersion = m_Version; m_AnnouncedVersionSet = true; }
        // A Get() before apply may have already consumed the changed dependency.
        // Announce the new result now so existing readers are still notified.
        if (m_Version != m_AnnouncedVersion) {
            m_AnnouncedVersion = m_Version;
            Observation::OnWrite(this);
        }
    }

    void DerivedBase::Refresh() {
        if (Stale()) Compute();
    }

    void DerivedBase::OnStateChanged() { Refresh(); }

}
