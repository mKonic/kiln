#include "kiln/runtime/Composition.h"
#include "kiln/runtime/EffectContext.h"
#include "kiln/Trace.h"

#include <stdexcept>
#include <cstdlib>
#include <optional>
#include <kiln/Function.h>

#include <bit>

#include <algorithm>
#include <ranges>

namespace kiln::rt {

    namespace {
        thread_local Composition* t_Current = nullptr;
        thread_local std::vector<Composition*> t_All;
        thread_local std::uint64_t t_Runs = 0;
        thread_local Composition::Tracer t_Tracer = nullptr;
        thread_local std::uint64_t t_PassCounter = 0;
        // RecomposeAll's batch: movable content dropped by one composition stays parked until
        // every composition has recomposed, so another can adopt it (the Recomposer's
        // movableContentRemoved); an insert whose content is still placed in a composition not yet
        // recomposed waits for the end (movableContentAwaitingInsert).
        thread_local int t_BatchDepth = 0;
        thread_local std::uint64_t t_BatchId = 0;
        struct AwaitingInsert {
            Composition* composition;
            std::shared_ptr<MovableHandle> handle;
            std::weak_ptr<Scope*> placeholder;
        };
        thread_local std::vector<AwaitingInsert> t_Awaiting;
        bool IsLive(const Composition* c) { return c && std::find(t_All.begin(), t_All.end(), c) != t_All.end(); }
        struct DisposableTag {};
        struct LaunchedTag {};
        struct SideEffectTag {};
    }

    // --- Scope --------------------------------------------------------------------------------

    namespace {
        // currentCompositeKeyHash: rotate the parent's hash and mix in the group key.
        std::uint64_t Compound(std::uint64_t parent, std::uint64_t key) { return std::rotl(parent, 3) ^ key; }
    }

    Scope::Scope(Composition& composition, Scope* parent, TreeNode* hostNode, std::uint64_t groupKey)
        : m_Composition(&composition), m_Parent(parent), m_Host(hostNode),
          m_Depth(parent ? parent->m_Depth + 1 : 0),
          m_CompositeKey(parent ? Compound(parent->m_CompositeKey, groupKey) : 0) {}

    std::uint64_t Composition::CompositeKey(Key key) const {
        return Compound(m_Current ? m_Current->m_CompositeKey : 0, key.value);
    }

    std::uint64_t Composition::NodeKeyHash(const Group& g) const {
        std::uint64_t ordinal = 0;
        if (!m_Stack.empty() && m_Stack.back().scope)
            for (const Group& o : m_Stack.back().scope->m_Groups) {
                if (&o == &g) break;
                if (o.kind == g.kind && o.type == g.type && o.key.value == g.key.value) ++ordinal;
            }
        const std::uint64_t key = CompositeKey(g.key);
        return ordinal ? Compound(key, ordinal) : key;
    }

    Scope::~Scope() {
        m_Disposed = true;
        *m_Self = nullptr;
        if (m_Lent) m_Composition->m_LentDone.push_back(std::move(m_Lent));
        if (m_LentBefore) m_Composition->m_LentDone.push_back(std::move(m_LentBefore));
        m_Composition->m_Pending.erase(this);
        m_Composition->m_ChildrenDirty.erase(this);
    }

    void Scope::OnStateChanged() { m_Composition->Invalidate(*this); }

    void Scope::CollectNodes(std::vector<TreeNode*>& out) const {
        for (const Group& g : m_Groups) {
            if (g.kind == Group::Kind::Node) out.push_back(g.node.get());
            else if (g.kind == Group::Kind::Scope && g.scope && g.scope->m_Host == m_Host) g.scope->CollectNodes(out);
        }
    }

    std::unordered_map<const void*, std::shared_ptr<void>>& Composition::LocalsOutside() {
        thread_local std::unordered_map<const void*, std::shared_ptr<void>> outside;
        return outside;
    }

    const std::shared_ptr<StateObject>* Composition::FindProvided(Scope* start, const void* local) {
        // Walk out of this composition, then through its inherited measure-time context.
        while (start) {
            Scope* last = start;
            for (Scope* s = start; s; s = s->m_Parent) {
                const auto it = s->m_Provided.find(local);
                if (it != s->m_Provided.end()) return &it->second;
                last = s;
            }
            start = last->m_Composition->m_ParentContext;
        }
        return nullptr;
    }

    void RecomposeScope::Invalidate() const {
        if (auto s = m_Scope.lock(); s && *s) (*s)->m_Composition->Invalidate(**s);
    }

    void Composition::ForgetSlot(Group& g) {
        if (g.remembered) {
            auto old = std::move(g.remembered);
            m_Disposers.push_back([o = old->observer, notified = old->notified] {
                if (notified) o->OnForgotten();
                else o->OnAbandoned();
            });
        }
        if (g.slot) m_DeadSlots.push_back(std::move(g.slot));
    }

    void Composition::RememberSlot(Group& g, std::shared_ptr<void> value, RememberObserver* observer) {
        ForgetSlot(g);
        g.slot = std::move(value);
        if (observer) {
            g.remembered = std::make_shared<Group::RememberState>(Group::RememberState{observer});
            m_Effects.push_back([token = std::weak_ptr(g.remembered), slot = std::weak_ptr(g.slot)] {
                if (auto remember = token.lock()) if (auto keep = slot.lock()) {
                    remember->notified = true;
                    remember->observer->OnRemembered();
                }
            });
        }
    }

    CompositionLocalContext Composition::CurrentLocalContext() const {
        CompositionLocalContext ctx;
        for (Scope* start = m_Current; start;) {
            Scope* last = nullptr;
            for (Scope* s = start; s; s = s->m_Parent) {
                for (const auto& [local, cell] : s->m_Provided) ctx.provided.emplace(local, cell);   // nearest wins
                last = s;
            }
            start = last ? last->m_Composition->m_ParentContext : nullptr;
        }
        return ctx;
    }

    void Composition::Provide(const CompositionLocalContext& context, kiln::Function<void()> content, Key key) {
        Group& g = Take(Group::Kind::Scope, typeid(CompositionLocalContext), key);
        if (!g.scope) g.scope = std::make_unique<Scope>(*this, m_Current, m_Current->m_Host, g.key.value);
        g.scope->m_Provided = context.provided;
        RunChild(*g.scope, std::move(content), nullptr);
    }

    // --- Composition --------------------------------------------------------------------------

    Composition::Composition(TreeNode& root, Dispatcher& dispatcher, RecompositionMode mode)
        : m_Root(root), m_Dispatcher(dispatcher), m_Mode(mode) {
        m_EffectContext = EffectContext::Current();
        if (m_Mode == RecompositionMode::Incremental) t_All.push_back(this);
    }

    void Composition::Reload(const kiln::Function<std::uint64_t(std::uint64_t)>& moved) {
        for (Composition* c : t_All)
            if (c->m_RootScope && c->m_Stack.empty()) c->Reload(*c->m_RootScope, moved);
    }

    void Composition::SetTracer(Tracer tracer) {
        if (std::exchange(t_Tracer, tracer) == tracer || !tracer) return;
        for (Composition* c : t_All)
            if (c->m_RootScope) c->ComposeAgain(*c->m_RootScope);
    }
    void Composition::ComposeAgain(Scope& scope) {
        for (Group& g : scope.m_Groups)
            if (g.scope) ComposeAgain(*g.scope);
        scope.m_HasMemo = false;
        Invalidate(scope);
    }

    std::uint64_t Composition::TotalRuns() { return t_Runs; }

    void Composition::Inspect(const kiln::Function<void(const Inspected&)>& visit) {
        // A composition made during measure belongs in the node that measures.
        std::unordered_set<const Scope*> known;
        const auto note = [&](const auto& self, const Scope& scope) -> void {
            known.insert(&scope);
            for (const Group& g : scope.m_Groups)
                if (g.scope) self(self, *g.scope);
        };
        for (const Composition* c : t_All)
            if (c->m_RootScope) note(note, *c->m_RootScope);
        std::unordered_map<const Scope*, std::vector<const Composition*>> within;
        for (const Composition* c : t_All) {
            const Scope* parent = c->m_ParentContext;
            if (parent)
                for (const TreeNode* n = &c->m_Root; n; n = n->ParentNode())
                    if (n->m_ContentScope && n->m_ContentScope->m_Composition != c && known.contains(n->m_ContentScope)) { parent = n->m_ContentScope; break; }
            within[parent].push_back(c);
        }
        std::unordered_set<const Composition*> seen;
        const auto walk = [&](const auto& self, const Scope& scope, int depth) -> void {
            for (const Group& g : scope.m_Groups) {
                if (!g.scope) continue;
                visit({ depth, g.scope.get(), g.key, g.type.name(), g.node.get() });
                self(self, *g.scope, depth + 1);
            }
            if (const auto it = within.find(&scope); it != within.end())
                for (const Composition* c : it->second)
                    if (c->m_RootScope && seen.insert(c).second) self(self, *c->m_RootScope, depth);
        };
        for (const Composition* c : within[nullptr])
            if (c->m_RootScope && seen.insert(c).second) walk(walk, *c->m_RootScope, 0);
    }

    std::unordered_map<std::uint64_t, std::uint64_t> Composition::MovedKeys(const kiln::Function<std::uint64_t(std::uint64_t)>& moved) {
        std::unordered_map<std::uint64_t, std::uint64_t> all;
        const auto visit = [&](const auto& self, const Scope& scope, std::uint64_t now) -> void {
            for (const Group& g : scope.m_Groups) {
                const std::uint64_t key = Compound(now, g.key.explicitKey ? g.key.value : moved(g.key.value));
                all.emplace(Compound(scope.m_CompositeKey, g.key.value), key);
                if (g.scope) self(self, *g.scope, key);
            }
        };
        for (const Composition* c : t_All)
            if (c->m_RootScope) visit(visit, *c->m_RootScope, c->m_RootScope->m_CompositeKey);
        return all;
    }

    void Composition::Reload(Scope& scope, const kiln::Function<std::uint64_t(std::uint64_t)>& moved) {
        // A lambda's type has a new meaning after an edit: what is remembered by one starts over.
        const auto ofLambda = [](std::type_index type) {
            const std::string_view name = type.name();
            return name.contains("$_") || name.contains("Ul");
        };
        for (Group& g : scope.m_Groups) {
            if (!g.key.explicitKey) g.key.value = moved(g.key.value);
            if (ofLambda(g.type)) g.key.value = 2;   // no call's key: call sites are odd, positional is 0
            if (!g.scope) continue;
            g.scope->m_CompositeKey = Compound(scope.m_CompositeKey, g.key.value);
            Reload(*g.scope, moved);
        }
        scope.m_HasMemo = false;
        // A composition made during measure gets its content from the one around it: by itself it
        // would run the code from before the edit, and lose what the moved calls remember.
        if (!m_ParentContext) Invalidate(scope);
    }

    bool Composition::AnyHasInvalidScopes() {
        return std::ranges::any_of(t_All, [](const Composition* c) { return c->HasInvalidScopes(); });
    }

    bool Composition::RecomposeAll() {
        bool any = false;
        const bool outer = t_BatchDepth == 0;
        if (outer) ++t_BatchId;
        ++t_BatchDepth;
        struct Depth { ~Depth() { --t_BatchDepth; } } depth;
        // Recomposing one composition may create or destroy others (lazy items): iterate a copy
        // and skip ones that are gone.
        auto recomposeAll = [&] {
            auto all = t_All;
            for (Composition* c : all)
                if (IsLive(c)) any |= c->Recompose();
        };
        recomposeAll();
        if (!outer) return any;
        // Inserts that waited: adopt what another composition dropped, else compose anew.
        while (!t_Awaiting.empty()) {
            auto awaiting = std::move(t_Awaiting);
            t_Awaiting.clear();
            for (AwaitingInsert& a : awaiting) {
                auto self = a.placeholder.lock();
                if (self && *self && IsLive(a.composition)) a.composition->InsertAwaiting(a.handle, **self);
            }
            recomposeAll();
        }
        // What no composition adopted leaves now.
        auto all = t_All;
        for (Composition* c : all) {
            if (!IsLive(c)) continue;
            if (!c->m_Parked.empty()) {
                c->DisposeParked();
                c->ApplyNodeChanges();
            } else if (c->m_DeadSlots.empty()) continue;
            // Also release slots held until another composition adopted the parked group.
            c->RunEffects();
        }
        return any;
    }

    Composition::~Composition() {
        std::erase(t_All, this);
        m_Destroying = true;
        ClearComposition();
        for (auto& d : std::views::reverse(m_Disposers)) d();
        m_DeadSlots.clear();
    }

    void Composition::ClearComposition() {
        m_Effects.clear();
        m_SideEffects.clear();
        m_LocalMovableInserts.clear();
        DisposeParked();
        // An unwound scope still owns the previous groups it did not reuse. All of these
        // must leave too; simply clearing the stack could free still-attached nodes.
        for (auto it = m_Stack.rbegin(); it != m_Stack.rend(); ++it)
            for (Group& g : it->old) Dispose(g);
        m_Stack.clear();
        if (m_RootScope) {
            for (Group& g : m_RootScope->m_Groups) Dispose(g);
            m_RootScope->m_Groups.clear();
            m_RootScope.reset();
        }
        // Unhook the nodes from the host tree before freeing them; the root outlives us.
        m_Root.SetChildren({});
        m_DeadNodes.clear();
        m_ChildrenDirty.clear();
        m_Pending.clear();
        m_Invalid.clear();
    }

    void Composition::DiscardFailedComposition() {
        // Compose abandons changes when composition throws. kiln reconciles groups and node
        // properties in place, so it cannot replay the old tree. Unhook the failed tree and
        // let the next SetContent start clean instead of applying any of its pending effects.
        m_Deactivated = true;
        m_Destroying = true;
        struct Restore { bool& destroying; ~Restore() { destroying = false; } } restore{m_Destroying};
        ClearComposition();
        auto disposers = std::exchange(m_Disposers, {});
        Observation::Untracked([&] {
            for (auto& dispose : std::views::reverse(disposers)) {
                try { dispose(); }
                catch (...) {} // One cleanup failure must not hide the composition error or skip other cleanup.
            }
        });
        m_DeadSlots.clear();
    }

    Composition* Composition::Current() { return t_Current; }
    Composition& Composition::Here() {
        if (!t_Current) throw std::logic_error("called outside content: it can only be used while content is composed, not in a click or a timer");
        return *t_Current;
    }

    void Composition::SetContent(kiln::Function<void()> content) {
        m_Deactivated = false;
        if (!m_RootScope) m_RootScope = std::make_unique<Scope>(*this, nullptr, &m_Root);
        m_RootScope->m_Content = std::move(content);
        Invalidate(*m_RootScope);
    }

    void Composition::Invalidate(Scope& requested) {
        if (requested.m_Disposed || m_Deactivated) return;
        auto& scope = m_Mode == RecompositionMode::WholeContent && m_RootScope ? *m_RootScope : requested;
        scope.m_Invalid = true;
        if (m_Pending.insert(&scope).second) {
            m_Invalid.push_back({scope.m_Self, scope.m_Depth});
            if (m_Dispatcher.requestFrame) m_Dispatcher.requestFrame();
        }
    }

    Group& Composition::Take(Group::Kind kind, std::type_index type, Key key) {
        Frame& f = m_Stack.back();
        auto matches = [&](std::size_t j) {
            const Group& o = f.old[j];
            return !f.used[j] && o.kind == kind && o.type == type && o.key.value == key.value;
        };
        std::size_t found = f.old.size();
        for (std::size_t j = f.cursor; j < f.old.size(); ++j)
            if (matches(j)) { found = j; break; }
        if (found == f.old.size())
            for (std::size_t j = 0; j < f.cursor && j < f.old.size(); ++j)
                if (matches(j)) { found = j; break; }

        Scope& scope = *f.scope;
        if (found < f.old.size()) {
            f.used[found] = true;
            f.cursor = found + 1;
            scope.m_Groups.push_back(std::move(f.old[found]));
        } else {
            Group g;
            g.kind = kind;
            g.type = type;
            g.key = key;
            scope.m_Groups.push_back(std::move(g));
        }
        return scope.m_Groups.back();
    }

    void Composition::RunScope(Scope& scope) {
        if (t_Tracer && !m_Stack.empty()) t_Tracer(scope, m_Stack.back().stack);
        Frame frame;
        frame.stack = &frame;
        frame.scope = &scope;
        frame.old = std::move(scope.m_Groups);
        scope.m_Groups.clear();
        scope.m_Groups.reserve(frame.old.size());
        frame.used.assign(frame.old.size(), false);
        m_Stack.push_back(std::move(frame));

        Scope* outer = m_Current;
        Scope* outerContent = m_Content;
        Composition* outerComposition = t_Current;
        m_Current = m_Content = &scope;
        t_Current = this;
        struct Restore {
            Composition& c; Scope *s, *content; Composition* oc;
            ~Restore() { c.m_Current = s; c.m_Content = content; t_Current = oc; }
        } restore{ *this, outer, outerContent, outerComposition };
        if (scope.m_LentBefore) m_LentDone.push_back(std::move(scope.m_LentBefore));
        scope.m_LentBefore = std::move(scope.m_Lent);

        scope.m_Invalid = false;
        ++scope.m_Runs;
        ++t_Runs;
        m_Pending.erase(&scope);
        if (scope.m_Content) Observation::Track(scope, scope.m_Content);

        Frame done = std::move(m_Stack.back());
        m_Stack.pop_back();
        for (std::size_t j = 0; j < done.old.size(); ++j)
            if (!done.used[j]) Dispose(done.old[j]);

        // The host node's child list may have changed; find the top scope that composes it.
        Scope* top = &scope;
        while (top->m_Parent && top->m_Parent->m_Host == scope.m_Host) top = top->m_Parent;
        m_ChildrenDirty.insert(top);
    }

    void Composition::RunChild(Scope& scope, kiln::Function<void()> content, const Keys* memo) {
        if (m_Mode == RecompositionMode::Incremental && memo && scope.m_HasMemo && *memo == scope.m_Memo && !scope.m_Invalid)
            return; // A whole-content consumer needs every child in each snapshot.
        scope.m_Content = std::move(content);
        if (memo) { scope.m_Memo = *memo; scope.m_HasMemo = true; }
        RunScope(scope);
    }

    void Composition::Child(kiln::Function<void()> content, Key key, const Keys* memo) {
        Group& g = Take(Group::Kind::Scope, typeid(Scope), key);
        if (!g.scope) g.scope = std::make_unique<Scope>(*this, m_Current, m_Current->m_Host, g.key.value);
        RunChild(*g.scope, std::move(content), memo);
    }

    void Composition::Section(const kiln::Function<void()>& content, Key key) {
        struct GroupTag {};
        rt::Group& g = Take(Group::Kind::Scope, typeid(GroupTag), key);
        if (!g.scope) g.scope = std::make_unique<Scope>(*this, m_Current, m_Current->m_Host, g.key.value);
        Scope& scope = *g.scope;
        Frame frame;
        frame.scope = &scope;
        frame.old = std::move(scope.m_Groups);
        scope.m_Groups.clear();
        scope.m_Groups.reserve(frame.old.size());
        frame.used.assign(frame.old.size(), false);
        m_Stack.push_back(std::move(frame));
        Scope* outer = m_Current;
        m_Current = &scope;
        struct Restore {
            Composition& c; Scope* s;
            ~Restore() { c.m_Current = s; }
        } restore{ *this, outer };
        // Reads stay with the enclosing scope's observation.
        scope.m_Invalid = false;
        if (content) content();
        Frame done = std::move(m_Stack.back());
        m_Stack.pop_back();
        for (std::size_t j = 0; j < done.old.size(); ++j)
            if (!done.used[j]) Dispose(done.old[j]);
        Scope* top = &scope;
        while (top->m_Parent && top->m_Parent->m_Host == scope.m_Host) top = top->m_Parent;
        m_ChildrenDirty.insert(top);
    }

    void Composition::Dispose(Group& g) {
        if (!m_Destroying && g.kind == Group::Kind::Scope && g.type == typeid(MovableHandle) && g.scope && g.slot &&
            static_cast<MovableHandle*>(g.slot.get())->scope == g.scope.get()) {
            Park(g);
            return;
        }
        if (g.kind == Group::Kind::Scope && g.type == typeid(MovableHandle) && g.scope && g.slot) {
            auto* h = static_cast<MovableHandle*>(g.slot.get());
            if (h->scope == g.scope.get()) h->scope = nullptr;
        }
        if (g.scope) {
            for (Group& child : g.scope->m_Groups) Dispose(child);
            g.scope->m_Groups.clear();
            g.scope.reset();
        }
        if (g.node) m_DeadNodes.push_back(std::move(g.node));   // destroyed after re-childing
        if (g.effect) {
            ++g.effect->revision;
            g.effect->job.Cancel();
            if (g.effect->disposer) m_Disposers.push_back(std::move(g.effect->disposer));
            g.effect.reset();
        }
        ForgetSlot(g);
    }

    void Composition::Deactivate() {
        if (!m_RootScope || m_Deactivated) return;
        DeactivateScope(*m_RootScope);
        m_Deactivated = true;
        ApplyNodeChanges();
        RunEffects();
    }

    // Remembered values and effects go; nodes and the scopes around them stay, so the next
    // content matches them by call site (reuseComposition). Nothing here is observed or pending
    // any more: a scope runs again only when new content calls it.
    void Composition::DeactivateScope(Scope& scope) {
        scope.Unsubscribe();
        m_Pending.erase(&scope);
        scope.m_Invalid = true;
        scope.m_HasMemo = false;
        scope.m_Provided.clear();
        scope.m_ComputedLocals.clear();
        scope.m_Content = nullptr;   // drops what the old content captured
        if (scope.m_Lent) m_LentDone.push_back(std::move(scope.m_Lent));
        if (scope.m_LentBefore) m_LentDone.push_back(std::move(scope.m_LentBefore));
        auto groups = std::move(scope.m_Groups);
        scope.m_Groups.clear();
        for (Group& g : groups) {
            const bool movable = g.kind == Group::Kind::Scope && g.type == typeid(MovableHandle);
            if (g.kind == Group::Kind::Node && g.node) {
                if (g.scope) DeactivateScope(*g.scope);
                g.node->m_Deactivated = true;
                g.node->OnDeactivate();
                scope.m_Groups.push_back(std::move(g));
            } else if (g.kind == Group::Kind::Scope && g.scope && !movable) {
                DeactivateScope(*g.scope);
                scope.m_Groups.push_back(std::move(g));
            } else {
                // Slots, effects and movable content (its state cannot move into a deactivated
                // composition) leave as on disposal.
                const bool destroying = m_Destroying;
                m_Destroying = true;
                Dispose(g);
                m_Destroying = destroying;
                if (movable) {   // its nodes left the host
                    Scope* top = &scope;
                    while (top->m_Parent && top->m_Parent->m_Host == scope.m_Host) top = top->m_Parent;
                    m_ChildrenDirty.insert(top);
                }
            }
        }
    }

    // --- Movable content -----------------------------------------------------------------------

    Composition* Composition::ParkedOwner(MovableHandle* handle, Composition* self) {
        if (self->m_Parked.count(handle)) return self;
        // Another composition's dropped content is adoptable within a RecomposeAll batch.
        Composition* other = handle->composition;
        if (t_BatchDepth > 0 && other != self && IsLive(other) && other->m_Parked.count(handle)) return other;
        return nullptr;
    }

    void Composition::Retarget(Scope& scope) {
        scope.m_Composition = this;
        for (Group& g : scope.m_Groups)
            if (g.scope) Retarget(*g.scope);
    }

    void Composition::Movable(const std::shared_ptr<MovableHandle>& handle, kiln::Function<void()> content) {
        Group& g = Take(Group::Kind::Scope, typeid(MovableHandle), Key(std::int64_t(reinterpret_cast<std::intptr_t>(handle.get()))));
        if (g.scope && g.scope->m_AwaitingInsert) {   // still waiting for the batch to end
            g.scope->m_Content = std::move(content);
            return;
        }
        bool adopted = false;
        if (!g.scope && handle->placedPass != m_PassId) {
            if (Composition* from = ParkedOwner(handle.get(), this)) {
                auto it = from->m_Parked.find(handle.get());
                Group parked = std::move(it->second);
                from->m_Parked.erase(it);
                g.scope = std::move(parked.scope);
                if (from != this) Retarget(*g.scope);
                TreeNode* oldHost = g.scope->m_Host;
                Reparent(*g.scope, m_Current, oldHost, m_Current->m_Host);
                adopted = true;
            } else if (handle->scope && (handle->composition == this ||
                       (t_BatchDepth > 0 && IsLive(handle->composition) && handle->placedBatch != t_BatchId))) {
                // The old group may not have been removed yet, even in this composition
                // (e.g. moving from a direct child into a new node before the parent closes).
                g.scope = std::make_unique<Scope>(*this, m_Current, m_Current->m_Host, g.key.value);
                g.scope->m_Content = std::move(content);
                g.scope->m_AwaitingInsert = true;
                g.scope->m_Invalid = false;
                if (handle->composition == this) m_LocalMovableInserts.push_back({ handle, g.scope->m_Self });
                else t_Awaiting.push_back({ this, handle, g.scope->m_Self });
                return;
            }
        }
        if (!g.scope) g.scope = std::make_unique<Scope>(*this, m_Current, m_Current->m_Host, g.key.value);
        // A second call site in one recomposition gets state of its own.
        if (handle->placedPass != m_PassId || handle->scope == g.scope.get()) {
            handle->scope = g.scope.get();
            handle->composition = this;
            handle->placedPass = m_PassId;
            handle->placedBatch = t_BatchDepth > 0 ? t_BatchId : 0;
            g.slot = handle;
        } else {
            g.slot.reset();
        }
        Scope& scope = *g.scope;
        if (adopted) scope.m_Invalid = true;
        RunChild(scope, std::move(content), nullptr);
        if (adopted) Repend(scope);
    }

    void Composition::InsertAwaiting(const std::shared_ptr<MovableHandle>& handle, Scope& placeholder) {
        EffectContext::Scope context(m_EffectContext);
        placeholder.m_AwaitingInsert = false;
        Scope* parent = placeholder.m_Parent;
        Group* g = nullptr;
        for (Group& o : parent->m_Groups)
            if (o.scope.get() == &placeholder) { g = &o; break; }
        if (!g) return;
        if (Composition* from = ParkedOwner(handle.get(), this)) {
            auto it = from->m_Parked.find(handle.get());
            Group parked = std::move(it->second);
            from->m_Parked.erase(it);
            std::unique_ptr<Scope> moved = std::move(parked.scope);
            if (from != this) Retarget(*moved);
            Reparent(*moved, parent, moved->m_Host, placeholder.m_Host);
            moved->m_Content = std::move(placeholder.m_Content);
            g->scope = std::move(moved);   // the empty placeholder goes
            handle->scope = g->scope.get();
            handle->composition = this;
            handle->placedPass = m_PassId;
            handle->placedBatch = t_BatchDepth > 0 ? t_BatchId : 0;
            g->slot = handle;
            Invalidate(*g->scope);
            Repend(*g->scope);
            return;
        }
        // Nothing dropped it: new state here (the original keeps its own if still placed).
        if (!handle->scope) {
            handle->scope = &placeholder;
            handle->composition = this;
            handle->placedPass = m_PassId;
            handle->placedBatch = t_BatchDepth > 0 ? t_BatchId : 0;
            g->slot = handle;
        }
        Invalidate(placeholder);
    }

    void Composition::Park(Group& g) {
        auto* h = static_cast<MovableHandle*>(g.slot.get());
        Scope& s = *g.scope;
        s.m_Parent = nullptr;
        Unpend(s);
        m_Parked[h] = std::move(g);
    }

    void Composition::Reparent(Scope& scope, Scope* parent, TreeNode* oldHost, TreeNode* newHost) {
        scope.m_Parent = parent;
        if (scope.m_Host == oldHost) scope.m_Host = newHost;
        scope.m_Depth = parent ? parent->m_Depth + 1 : 0;
        for (Group& g : scope.m_Groups)
            if (g.scope) Reparent(*g.scope, &scope, oldHost, newHost);
    }

    void Composition::Unpend(Scope& scope) {
        m_Pending.erase(&scope);
        m_ChildrenDirty.erase(&scope);
        for (Group& g : scope.m_Groups)
            if (g.scope) Unpend(*g.scope);
    }

    void Composition::Repend(Scope& scope) {
        if (scope.m_Invalid) Invalidate(scope);
        for (Group& g : scope.m_Groups)
            if (g.scope) Repend(*g.scope);
    }

    void Composition::DisposeParked() {
        auto parked = std::move(m_Parked);
        m_Parked.clear();
        for (auto& [h, g] : parked) {
            h->scope = nullptr;
            Dispose(g);
        }
    }

    void Composition::SideEffect(kiln::Function<void()> effect) {
        m_SideEffects.push_back(std::move(effect));
    }

    void Composition::SideEffect(Keys keys, kiln::Function<void()> effect, Key key) {
        Group& g = Take(Group::Kind::Effect, typeid(SideEffectTag), key);
        if (g.effect && g.keys == keys) return;
        if (!g.effect) g.effect = std::make_shared<Group::EffectState>();
        g.keys = std::move(keys);
        SideEffect(std::move(effect));
    }

    void Composition::DisposableEffect(Keys keys, kiln::Function<kiln::Function<void()>()> effect, Key key) {
        Group& g = Take(Group::Kind::Effect, typeid(DisposableTag), key);
        if (g.effect && g.keys == keys) return;
        if (!g.effect) g.effect = std::make_shared<Group::EffectState>();
        g.keys = std::move(keys);
        auto& state = g.effect;
        const auto revision = ++state->revision;
        // Restarted: the old one is disposed with the forgotten (before what was remembered next
        // to it and replaced in this pass goes), as Compose forgets it.
        if (state->disposer) {
            m_Disposers.push_back(std::move(state->disposer));
            state->disposer = nullptr;
        }
        m_Effects.push_back([token = std::weak_ptr(state), revision, effect = std::move(effect)] {
            if (auto current = token.lock(); current && current->revision == revision) {
                auto dispose = effect();
                if (current->revision == revision) current->disposer = std::move(dispose);
                else if (dispose) dispose(); // setup itself removed or replaced the effect
            }
        });
    }

    namespace {
        // A coroutine lambda keeps its captures in the closure, not in the coroutine frame: the
        // closure has to outlive the task it starts. This frame holds it for the task's life.
        Task<> HoldClosure(std::shared_ptr<kiln::Function<Task<>()>> fn) { co_await (*fn)(); }
    }

    void Composition::LaunchedEffect(Keys keys, kiln::Function<Task<>()> task, Key key) {
        Group& g = Take(Group::Kind::Effect, typeid(LaunchedTag), key);
        if (g.effect && g.keys == keys) return;
        if (!g.effect) g.effect = std::make_shared<Group::EffectState>();
        g.keys = std::move(keys);
        auto& state = g.effect;
        const auto revision = ++state->revision;
        Dispatcher* dispatcher = &m_Dispatcher;
        m_Effects.push_back([this, token = std::weak_ptr(state), revision, dispatcher,
                             fn = std::make_shared<kiln::Function<Task<>()>>(std::move(task))] {
            if (auto current = token.lock(); current && current->revision == revision) {
                current->job.Cancel();
                auto job = Launch(*dispatcher, HoldClosure(fn), CurrentFrameGate());
                if (current->revision == revision) current->job = std::move(job);
            }
        });
    }

    void Composition::ApplyNodeChanges() {
        EffectContext::Scope context(m_EffectContext);
        FrameGateScope gate(CurrentFrameGate());   // nodes attaching start their work under it
        auto dirty = std::move(m_ChildrenDirty);
        m_ChildrenDirty.clear();
        std::vector<TreeNode*> children;
        for (Scope* top : dirty) {
            children.clear();
            top->CollectNodes(children);
            top->m_Host->SetChildren(children);
        }
        m_DeadNodes.clear();
    }

    void Composition::RunEffects() {
        // What was lent goes last: an effect's cleanup may still use it.
        const auto lent = std::exchange(m_LentDone, {});
        if (m_Disposers.empty() && m_Effects.empty() && m_SideEffects.empty() && m_DeadSlots.empty()) return;
        trace::Section section("Compose:sideeffects");
        EffectContext::Scope context(m_EffectContext);
        FrameGateScope gate(CurrentFrameGate());
        // Disposers first, then remember/effect activation, then SideEffect callbacks.
        // Compose's RememberEventDispatcher delivers SideEffect even if it was recorded
        // before the remember observer or effect that it needs to see.
        // Effects run untracked: their reads do not subscribe anything.
        // A parked movable's disposers can still refer to its enclosing remembers. In a
        // RecomposeAll batch they run only after we know that no other site adopted it.
        while (!m_Disposers.empty() || !m_Effects.empty() || !m_SideEffects.empty() || (m_Parked.empty() && !m_DeadSlots.empty())) {
            auto disposers = std::move(m_Disposers); m_Disposers.clear();
            auto effects = std::move(m_Effects); m_Effects.clear();
            auto sideEffects = std::move(m_SideEffects); m_SideEffects.clear();
            Observation::Untracked([&] {
                // RememberEventDispatcher walks leaving slots backwards, including
                // trailing remembers after a keyed group that was itself removed.
                for (auto& d : std::views::reverse(disposers)) d();
                // The disposers are done with what was remembered next to them.
                if (m_Parked.empty()) {
                    auto dead = std::move(m_DeadSlots); m_DeadSlots.clear();
                    dead.clear();
                }
                for (auto& e : effects) e();
                for (auto& e : sideEffects) e();
            });
        }
    }

    // KILN_RERUN_CONTENT, for the tests with the address sanitizer: runs each piece of content once more
    // by itself, as a change to a state that only it reads does. Content that refers to a variable of the
    // function that made it is then seen to, whether or not the test changes such a state.
    void Composition::RerunContent() {
        static const bool on = std::getenv("KILN_RERUN_CONTENT") != nullptr;
        if (!on || !m_RootScope) return;
        std::vector<std::pair<int, std::weak_ptr<Scope*>>> fresh;
        const auto walk = [&](auto& self, Scope& scope) -> void {
            if (scope.m_Content && scope.m_Runs == 1) fresh.emplace_back(scope.m_Depth, scope.m_Self);
            for (Group& g : scope.m_Groups) if (g.scope) self(self, *g.scope);
        };
        walk(walk, *m_RootScope);
        std::ranges::stable_sort(fresh, std::greater{}, [](const auto& f) { return f.first; });   // before its parent makes it anew
        for (const auto& [depth, token] : fresh)
            if (const auto alive = token.lock(); alive && *alive && (*alive)->m_Composition == this && !(*alive)->m_Disposed) RunScope(**alive);
        ApplyNodeChanges();
        RunEffects();
    }

    bool Composition::Recompose() try {
        // Like Recomposer.performRecompose, do not enter a composition whose groups
        // are already being reconciled. Its enclosing pass picks up any new writes.
        if (m_Destroying || !m_Stack.empty()) return false;
        // Traced only when there is something to recompose, as Compose's composer does.
        std::optional<trace::Section> section;
        if (!m_Pending.empty()) section.emplace("Compose:recompose");
        EffectContext::Scope context(m_EffectContext);
        FrameGateScope gate(CurrentFrameGate());
        bool recomposed = false;
        m_PassId = ++t_PassCounter;
        // Apply until stable: a recomposition or a derived value can write state that other
        // scopes read. The bound stops a scope that writes what it reads from looping forever.
        for (int pass = 0; pass < 32; ++pass) {
            // A derived value that changed announces itself as a new write, picked up by the
            // next apply; keep going while changes are still flowing.
            const bool changed = Observation::ApplyChanges();
            if (m_Pending.empty()) {
                if (changed) continue;
                if (m_LocalMovableInserts.empty()) break;
                auto inserts = std::exchange(m_LocalMovableInserts, {});
                for (auto& insert : inserts)
                    if (auto self = insert.placeholder.lock(); self && *self) InsertAwaiting(insert.handle, **self);
                continue;
            }
            auto list = std::move(m_Invalid);
            m_Invalid.clear();
            // An invalidated scope can be removed before sorting, or by its parent's
            // recomposition below. The queue holds a sort key and an identity token, not
            // an address that could be freed or reused for a new scope.
            std::stable_sort(list.begin(), list.end(), [](const Invalidation& a, const Invalidation& b) { return a.depth < b.depth; });
            for (const auto& invalidation : list) {
                const auto alive = invalidation.scope.lock();
                Scope* s = alive ? *alive : nullptr;
                if (!s || s->m_Composition != this || !m_Pending.contains(s)) continue;
                if (s->m_Invalid) { RunScope(*s); recomposed = true; }
                else m_Pending.erase(s);
            }
        }
        // Movable content no call site adopted leaves now (at the end of a RecomposeAll batch,
        // where another composition may still adopt it).
        if (t_BatchDepth == 0) DisposeParked();
        ApplyNodeChanges();
        RunEffects();
        if (recomposed) RerunContent();
        return recomposed;
    } catch (...) {
        if (!m_Stack.empty()) DiscardFailedComposition();
        throw;
    }

}
