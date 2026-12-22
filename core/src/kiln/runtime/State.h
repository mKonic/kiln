#pragma once

// Observable state (spec 14 req. 1).
//
// kiln's UI lives on one thread (architecture 3.2), so this is not Compose's MVCC snapshot system:
// a write lands immediately and is recorded as a change; ApplyChanges() (frame step 3) hands the
// set of changed objects to every subscriber that read one of them. Reads are recorded per
// Subscriber, so composition, measure, layout, draw and semantics each invalidate only on what
// they actually read.

#include <cstdint>
#include <kiln/Function.h>
#include <functional>
#include <memory>
#include <type_traits>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace kiln::rt {

    class StateObject;

    // Something that reads state and wants to hear when it changes: a recompose scope, a layout
    // node's measure, a draw layer.
    class Subscriber {
    public:
        virtual ~Subscriber();
        // Called from ApplyChanges for each subscriber that read at least one changed object.
        virtual void OnStateChanged() = 0;

        // Drops every subscription; the next tracked run records a fresh set.
        void Unsubscribe();

    protected:
        const std::unordered_map<StateObject*, std::size_t>& Reads() const { return m_Reads; }

    private:
        friend class Observation;
        std::unordered_map<StateObject*, std::size_t> m_Reads;   // and its place among the state's readers
        int m_TrackDepth = 0;   // nested Track runs of this subscriber
    };

    // Common base of every observable value.
    class StateObject {
    public:
        StateObject() = default;
        StateObject(const StateObject&) = delete;
        StateObject& operator=(const StateObject&) = delete;
        virtual ~StateObject();

        std::uint64_t Version() const { return m_Version; }

    protected:
        void RecordRead() const;
        void RecordWrite();
        static void RequireWritable();

    private:
        friend class Observation;
        friend class DerivedBase;
        std::uint64_t m_Version = 0;
    };

    // The per-thread bookkeeping: who is reading right now, who read what, what changed.
    class Observation {
    public:
        // Runs fn with reads attributed to subscriber (nested runs restore the outer reader).
        // The subscriber's previous reads are replaced.
        static void Track(Subscriber& subscriber, const kiln::Function<void()>& fn);
        // snapshotFlow runs its read block in a read-only observation, including nested reads.
        static void TrackReadOnly(Subscriber& subscriber, const kiln::Function<void()>& fn);
        // Runs fn with no reader: reads inside are not recorded (event handlers, effects).
        static void Untracked(const kiln::Function<void()>& fn);

        // Frame step 3: notifies each subscriber that read a changed object, once. Returns
        // whether anything changed. Writes made by notified subscribers are applied next call.
        static bool ApplyChanges();
        static bool HasPendingChanges();

        // Called whenever the first change after an apply is recorded, so the host can schedule
        // a frame (Compose's global snapshot apply observer, 14 §Recomposer).
        static void SetChangeListener(kiln::Function<void()> listener);

    private:
        static bool ReadOnly();
        friend class StateObject;
        friend class Subscriber;
        friend class DerivedBase;
        static void OnRead(const StateObject* object);
        static void OnWrite(StateObject* object);
        static void Forget(StateObject* object);
        static void Forget(Subscriber* subscriber);
    };

    // Equality policies (SnapshotMutationPolicy).
    struct StructuralEquality {
        template<typename T> bool operator()(const T& a, const T& b) const { return a == b; }
    };
    struct NeverEqual {
        template<typename T> bool operator()(const T&, const T&) const { return false; }
    };

    inline void StateObject::RequireWritable() {
        if (Observation::ReadOnly()) [[unlikely]] throw std::logic_error("Cannot mutate state in a snapshotFlow read block");
    }

    template<typename T, typename Policy = StructuralEquality>
    class State final : public StateObject {
    public:
        State() = default;
        explicit State(T value) : m_Value(std::move(value)) {}

        const T& Get() const { RecordRead(); return m_Value; }
        const T& Peek() const { return m_Value; }   // read without subscribing
        void Set(T value) {
            if (Policy{}(m_Value, value)) return;
            RequireWritable();
            m_Value = std::move(value);
            RecordWrite();
        }
        // Mutate in place; always counts as a change.
        template<typename Fn> void Update(Fn&& fn) { RequireWritable(); fn(m_Value); RecordWrite(); }

    private:
        T m_Value{};
    };

    // Base of derived (computed) values: tracks its own dependencies and is notified by them.
    class DerivedBase : public StateObject, private Subscriber {
    public:
        ~DerivedBase() override;

    protected:
        // Recomputes if a dependency changed since the last computation.
        void Refresh();
        virtual bool Recompute() = 0;   // returns whether the value changed (policy)

    private:
        friend class Observation;
        void OnStateChanged() override;
        bool Stale();
        void Compute();
        bool m_HasComputed = false;
        std::uint64_t m_AnnouncedVersion = 0;   // last version readers were notified of
        bool m_AnnouncedVersionSet = false;
        std::unordered_map<StateObject*, std::uint64_t> m_DepVersions;
    };

    template<typename T, typename Policy = StructuralEquality>
    class Derived final : public DerivedBase {
    public:
        explicit Derived(kiln::Function<T()> compute) : m_Compute(std::move(compute)) {}
        const T& Get() { Refresh(); RecordRead(); return m_Value; }

    private:
        bool Recompute() override {
            T next = m_Compute();
            if (m_HasValue && Policy{}(m_Value, next)) return false;
            m_Value = std::move(next);
            m_HasValue = true;
            return true;
        }
        kiln::Function<T()> m_Compute;
        T m_Value{};
        bool m_HasValue = false;
    };

    // Observable list (SnapshotStateList): any mutation is one change of the whole list.
    template<typename T>
    class StateList final : public StateObject {
    public:
        const std::vector<T>& Get() const { RecordRead(); return m_Items; }
        std::size_t Size() const { RecordRead(); return m_Items.size(); }
        const T& operator[](std::size_t i) const { RecordRead(); return m_Items[i]; }
        void Add(T item) { RequireWritable(); m_Items.push_back(std::move(item)); RecordWrite(); }
        void Insert(std::size_t at, T item) { RequireWritable(); m_Items.insert(m_Items.begin() + std::ptrdiff_t(at), std::move(item)); RecordWrite(); }
        void RemoveAt(std::size_t i) { RequireWritable(); m_Items.erase(m_Items.begin() + std::ptrdiff_t(i)); RecordWrite(); }
        // removeRange: [from, to), one change.
        void RemoveRange(std::size_t from, std::size_t to) {
            if (from >= to) return;
            RequireWritable();
            m_Items.erase(m_Items.begin() + std::ptrdiff_t(from), m_Items.begin() + std::ptrdiff_t(to));
            RecordWrite();
        }
        void Clear() { if (!m_Items.empty()) { RequireWritable(); m_Items.clear(); RecordWrite(); } }
        template<typename Fn> void Update(Fn&& fn) { RequireWritable(); fn(m_Items); RecordWrite(); }

    private:
        std::vector<T> m_Items;
    };

    // Observable map (SnapshotStateMap, mutableStateMapOf): any mutation is one change.
    template<typename K, typename V, typename Hash = std::hash<K>>
    class StateMap final : public StateObject {
    public:
        StateMap() = default;
        explicit StateMap(std::unordered_map<K, V, Hash> items) : m_Items(std::move(items)) {}
        const std::unordered_map<K, V, Hash>& Get() const { RecordRead(); return m_Items; }
        std::size_t Size() const { RecordRead(); return m_Items.size(); }
        bool Contains(const K& k) const { RecordRead(); return m_Items.contains(k); }
        const V* Find(const K& k) const { RecordRead(); auto it = m_Items.find(k); return it == m_Items.end() ? nullptr : &it->second; }
        void Put(K k, V v) { RequireWritable(); m_Items.insert_or_assign(std::move(k), std::move(v)); RecordWrite(); }
        // putAll: one change for all the entries.
        template<typename Range> void PutAll(const Range& entries) {
            bool any = false;
            for (const auto& [k, v] : entries) {
                if (!any) RequireWritable();
                m_Items.insert_or_assign(k, v);
                any = true;
            }
            if (any) RecordWrite();
        }
        bool ContainsValue(const V& v) const {
            RecordRead();
            for (const auto& [k, value] : m_Items) if (value == v) return true;
            return false;
        }
        std::vector<K> Keys() const {
            RecordRead();
            std::vector<K> out;
            out.reserve(m_Items.size());
            for (const auto& [k, v] : m_Items) out.push_back(k);
            return out;
        }
        bool Remove(const K& k) {
            auto at = m_Items.find(k);
            if (at == m_Items.end()) return false;
            RequireWritable();
            m_Items.erase(at);
            RecordWrite();
            return true;
        }
        void Clear() { if (!m_Items.empty()) { RequireWritable(); m_Items.clear(); RecordWrite(); } }
        template<typename Fn> void Update(Fn&& fn) { RequireWritable(); fn(m_Items); RecordWrite(); }

    private:
        std::unordered_map<K, V, Hash> m_Items;
    };

    // Observable set (SnapshotStateSet, mutableStateSetOf).
    template<typename T, typename Hash = std::hash<T>>
    class StateSet final : public StateObject {
    public:
        StateSet() = default;
        explicit StateSet(std::unordered_set<T, Hash> items) : m_Items(std::move(items)) {}
        const std::unordered_set<T, Hash>& Get() const { RecordRead(); return m_Items; }
        std::size_t Size() const { RecordRead(); return m_Items.size(); }
        bool Contains(const T& v) const { RecordRead(); return m_Items.contains(v); }
        bool Add(T v) { RequireWritable(); if (!m_Items.insert(std::move(v)).second) return false; RecordWrite(); return true; }
        bool Remove(const T& v) { RequireWritable(); if (!m_Items.erase(v)) return false; RecordWrite(); return true; }
        void Clear() { if (!m_Items.empty()) { RequireWritable(); m_Items.clear(); RecordWrite(); } }
        template<typename Fn> void Update(Fn&& fn) { RequireWritable(); fn(m_Items); RecordWrite(); }
        // addAll / removeAll / retainAll: one change when the set changed; containsAll.
        template<typename Range> bool AddAll(const Range& r) {
            RequireWritable();
            bool changed = false;
            for (const auto& v : r) changed |= m_Items.insert(v).second;
            if (changed) RecordWrite();
            return changed;
        }
        template<typename Range> bool RemoveAll(const Range& r) {
            RequireWritable();
            bool changed = false;
            for (const auto& v : r) changed |= m_Items.erase(v) > 0;
            if (changed) RecordWrite();
            return changed;
        }
        template<typename Range> bool RetainAll(const Range& r) {
            RequireWritable();
            const std::unordered_set<T, Hash> keep(std::begin(r), std::end(r));
            const std::size_t before = m_Items.size();
            std::erase_if(m_Items, [&](const T& v) { return !keep.contains(v); });
            if (m_Items.size() == before) return false;
            RecordWrite();
            return true;
        }
        template<typename Range> bool ContainsAll(const Range& r) const {
            RecordRead();
            for (const auto& v : r) if (!m_Items.contains(v)) return false;
            return true;
        }

    private:
        std::unordered_set<T, Hash> m_Items;
    };

}
