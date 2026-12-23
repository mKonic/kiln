#include "Check.h"
#include <kiln/Function.h>

#include "kiln/runtime/Composition.h"
#include "kiln/runtime/SnapshotFlow.h"
#include "kiln/runtime/Channel.h"
#include "kiln/runtime/TaskDispatchers.h"

#include <algorithm>
#include <atomic>
#include <thread>

#include <map>
#include <stdexcept>
#include <string>

using namespace kiln::rt;

namespace {
    struct Node : TreeNode {
        std::string name;
        std::vector<TreeNode*> children;
        int setChildrenCalls = 0;
        explicit Node(std::string n) : name(std::move(n)) {}
        void SetChildren(std::vector<TreeNode*> c) override { children = std::move(c); ++setChildrenCalls; }
        std::string Dump() const {
            std::string s = name;
            if (!children.empty()) {
                s += "(";
                for (size_t i = 0; i < children.size(); ++i) s += (i ? "," : "") + static_cast<Node*>(children[i])->Dump();
                s += ")";
            }
            return s;
        }
    };

    Node& Emit(Composition& c, std::string name, kiln::Function<void()> content = {}, Key key = {}) {
        return c.Node<Node>([name] { return std::make_unique<Node>(name); },
                            [name](Node& n) { n.name = name; }, std::move(content), key);
    }
}

TEST(StateChangeRecomposesOnlyReaders) {
    Node root("root");
    Composition c(root);
    State<int> a(1), b(10);
    int runsA = 0, runsB = 0, runsRoot = 0;
    c.SetContent([&] {
        ++runsRoot;
        c.Child([&] { ++runsA; Emit(c, "a" + std::to_string(a.Get())); });
        c.Child([&] { ++runsB; Emit(c, "b" + std::to_string(b.Get())); });
    });
    c.Recompose();
    CHECK_EQ(root.Dump(), std::string("root(a1,b10)"));
    a.Set(2);
    c.Recompose();
    CHECK_EQ(root.Dump(), std::string("root(a2,b10)"));
    CHECK_EQ(runsRoot, 1);
    CHECK_EQ(runsA, 2);
    CHECK_EQ(runsB, 1);
    a.Set(2);   // equal value: no change
    CHECK(!c.Recompose());
}

TEST(WholeContentCompositionRetainsSlotsAndRebuildsItsEntireSnapshot) {
    Node root("root");
    Dispatcher dispatcher;
    Composition composition(root, dispatcher, Composition::RecompositionMode::WholeContent);
    State<int> count(1);
    std::vector<int> snapshot;
    const Keys memo{ 42 };
    int runs = 0, initializations = 0, starts = 0, disposes = 0;
    composition.SetContent([&] {
        ++runs;
        snapshot.clear();
        composition.Child([&] { snapshot.push_back(count.Get()); }, {}, &memo);
        composition.Child([&] {
            auto& remembered = composition.Remember<int>([&] { ++initializations; return 33; });
            snapshot.push_back(remembered);
            composition.DisposableEffect({}, [&] { ++starts; return [&] { ++disposes; }; });
        }, {}, &memo);
    });
    Composition::RecomposeAll();
    CHECK(runs == 0);
    CHECK(composition.Recompose());
    CHECK((snapshot == std::vector{1, 33}));
    count.Set(2);
    Composition::RecomposeAll();
    CHECK(runs == 1);
    CHECK(composition.Recompose());
    CHECK((snapshot == std::vector{2, 33}));
    CHECK(initializations == 1 && starts == 1 && disposes == 0);
    composition.Deactivate();
    CHECK(disposes == 1 && !composition.Recompose());
}

TEST(RememberSurvivesConditionalAbove) {
    Node root("root");
    Composition c(root);
    State<bool> show(true);
    int* remembered = nullptr;
    c.SetContent([&] {
        if (show.Get()) Emit(c, "banner");
        int& counter = c.Remember<int>([] { return 41; });
        remembered = &counter;
        Emit(c, "body");
    });
    c.Recompose();
    *remembered = 42;
    int* before = remembered;
    show.Set(false);
    c.Recompose();
    CHECK_EQ(root.Dump(), std::string("root(body)"));
    CHECK(remembered == before);   // same slot: call-site identity, not position
    CHECK_EQ(*remembered, 42);
}

TEST(KeyedChildrenMoveWithTheirState) {
    Node root("root");
    Composition c(root);
    State<std::vector<int>> items(std::vector<int>{ 1, 2, 3 });
    std::map<int, int*> slots;
    c.SetContent([&] {
        for (int id : items.Get()) {
            c.Child([&, id] {
                slots[id] = &c.Remember<int>([id] { return id * 100; });
                Emit(c, std::to_string(id));
            }, Key(id));
        }
    });
    c.Recompose();
    auto* slot2 = slots[2];
    items.Set({ 3, 2 });
    c.Recompose();
    CHECK_EQ(root.Dump(), std::string("root(3,2)"));
    CHECK(slots[2] == slot2);
    CHECK_EQ(*slots[2], 200);
}

TEST(TrailingRememberedValuesAreForgottenWithAKeyedChange) {
    // androidx 18b3b3fa5d0: values remembered after a keyed child, dropped in the recomposition
    // that also changes, adds, moves or removes that child.
    struct Value final : RememberObserver {
        std::vector<std::string>& log;
        std::string name;
        Value(std::vector<std::string>& l, std::string n) : log(l), name(std::move(n)) {}
        void OnRemembered() override { log.push_back("+" + name); }
        void OnForgotten() override { log.push_back("-" + name); }
        void OnAbandoned() override { log.push_back("x" + name); }
    };
    for (const auto& [before, after] : std::vector<std::pair<std::vector<int>, std::vector<int>>>{
             { { 1 }, { 2 } }, { { 1, 2 }, { 2, 1 } }, { { 1 }, { 1, 2 } }, { { 1, 2 }, { 2 } }, { { 1 }, {} } }) {
        Dispatcher dispatcher;
        Node root("root");
        std::vector<std::string> log;
        State<bool> changed{ false };
        {
            Composition comp(root, dispatcher);
            comp.SetContent([&] {
                Composition& c = *Composition::Current();
                for (int id : changed.Get() ? after : before)
                    c.Child([&, id] { Composition::Current()->Remember<Value>([&] { return Value(log, "child" + std::to_string(id)); }); }, Key(id));
                if (changed.Get()) return;
                c.Remember<Value>([&] { return Value(log, "tail1"); }, {}, Key(101));
                c.Remember<Value>([&] { return Value(log, "tail2"); }, {}, Key(102));
            });
            comp.Recompose();
            log.clear();
            changed.Set(true);
            Observation::ApplyChanges();
            dispatcher.RunPending();
            comp.Recompose();
            CHECK(std::ranges::count(log, "-tail1") == 1 && std::ranges::count(log, "-tail2") == 1);
            for (int id : before)
                CHECK(std::ranges::count(log, "-child" + std::to_string(id)) == (std::ranges::find(after, id) == after.end() ? 1 : 0));
        }
        CHECK(std::ranges::count(log, "-tail1") == 1);   // and once only
    }
}

TEST(NodesAreReusedAndRemoved) {
    Node root("root");
    Composition c(root);
    State<int> n(3);
    c.SetContent([&] {
        Emit(c, "list", [&] { for (int i = 0; i < n.Get(); ++i) Emit(c, "item"); });
    });
    c.Recompose();
    auto* list = root.children[0];
    auto* first = static_cast<Node*>(list)->children[0];
    n.Set(1);
    c.Recompose();
    CHECK_EQ(root.Dump(), std::string("root(list(item))"));
    CHECK(root.children[0] == list);
    CHECK(static_cast<Node*>(list)->children[0] == first);
}

TEST(EffectsRunAfterApplyAndDisposeInOrder) {
    Node root("root");
    Composition c(root);
    State<int> key(1);
    State<bool> present(true);
    std::vector<std::string> log;
    c.SetContent([&] {
        if (present.Get()) {
            int k = key.Get();
            c.DisposableEffect(Keys(k), [&, k] {
                log.push_back("start" + std::to_string(k));
                return [&, k] { log.push_back("stop" + std::to_string(k)); };
            });
        }
        c.SideEffect([&] { log.push_back("side"); });
    });
    c.Recompose();
    key.Set(2);
    c.Recompose();
    present.Set(false);
    c.Recompose();
    std::vector<std::string> expect{ "start1", "side", "stop1", "start2", "side", "stop2", "side" };
    CHECK(log == expect);
}

TEST(RecomposeSkipsInvalidationsQueuedBeforeAScopeWasRemoved) {
    Node root("root");
    Composition c(root);
    State<bool> show(true);
    RecomposeScope removed, sibling;
    int removedRuns = 0, siblingRuns = 0;
    c.SetContent([&] {
        const bool visible = show.Get();
        if (!visible) {
            // These entries will be sorted next pass, after the old child is destroyed.
            removed.Invalidate();
            sibling.Invalidate();
        }
        if (visible) c.Child([&] {
            removed = c.CurrentRecomposeScope();
            ++removedRuns;
        }, Key(1));
        c.Child([&] {
            sibling = c.CurrentRecomposeScope();
            ++siblingRuns;
        }, Key(2));
    });
    c.Recompose();
    show.Set(false);
    c.Recompose();
    CHECK_EQ(removedRuns, 1);
    CHECK_EQ(siblingRuns, 2);
    sibling.Invalidate();
    c.Recompose();
    CHECK_EQ(siblingRuns, 3);
}

TEST(RecomposeDoesNotReenterAnActiveCompositionBody) {
    Node root("root");
    State<int> stage(0);
    Composition c(root);
    bool enteredAgain = true;
    int reads = 0;
    c.SetContent([&] {
        const int seen = stage.Get();
        ++reads;
        if (seen == 0) {
            stage.Set(1);
            enteredAgain = c.Recompose();
        }
        Emit(c, seen == 0 ? "first" : "second");
    });
    c.Recompose();
    CHECK(!enteredAgain);
    CHECK_EQ(reads, 2);
    CHECK_EQ(root.Dump(), std::string("root(second)"));
}

TEST(ThrownCompositionAbandonsPendingEffectsAndCanStartAgain) {
    struct Observer final : RememberObserver {
        explicit Observer(std::vector<std::string>& events) : events(events) {}
        void OnRemembered() override { events.push_back("remembered"); }
        void OnForgotten() override { events.push_back("forgotten"); }
        void OnAbandoned() override { events.push_back("abandoned"); }
        std::vector<std::string>& events;
    };
    Node root("root");
    std::vector<std::string> events;
    State<bool> fail(false);
    Composition c(root);
    c.SetContent([&] {
        if (!fail.Get()) {
            c.RememberNew<Observer>({}, Key(1), events);
            c.DisposableEffect({}, [&] { return [&] { events.push_back("dispose"); }; });
            Emit(c, "committed");
        } else {
            c.Section([&] {
                c.RememberNew<Observer>({}, Key(2), events);
                c.DisposableEffect({}, [&] {
                    events.push_back("unexpected setup");
                    return kiln::Function<void()>{};
                });
                c.SideEffect([&] { events.push_back("unexpected side effect"); });
                Emit(c, "partial", [] { throw std::runtime_error("composition failure"); });
            });
        }
    });
    c.Recompose();
    CHECK_EQ(root.Dump(), std::string("root(committed)"));
    fail.Set(true);
    std::string error;
    try { c.Recompose(); }
    catch (const std::runtime_error& e) { error = e.what(); }
    CHECK_EQ(error, std::string("composition failure"));
    CHECK(root.children.empty());
    CHECK(!c.HasInvalidations());
    CHECK_EQ(events.size(), 4u);
    CHECK_EQ(std::ranges::count(events, "forgotten"), 1);
    CHECK_EQ(std::ranges::count(events, "abandoned"), 1);
    CHECK_EQ(std::ranges::count(events, "dispose"), 1);
    c.SetContent([&] { Emit(c, "recovered"); });
    c.Recompose();
    CHECK_EQ(root.Dump(), std::string("root(recovered)"));
    CHECK_EQ(events.size(), 4u);
}

TEST(EffectsRemovedBeforeApplyNeverStart) {
    struct Observer final : RememberObserver {
        explicit Observer(std::vector<std::string>& events) : events(events) {}
        void OnRemembered() override { events.push_back("remembered"); }
        void OnForgotten() override { events.push_back("forgotten"); }
        void OnAbandoned() override { events.push_back("abandoned"); }
        std::vector<std::string>& events;
    };
    Node root("root");
    std::vector<std::string> events;
    State<bool> show(true);
    Composition c(root);
    c.SetContent([&] {
        if (show.Get()) {
            c.RememberNew<Observer>({}, Key(1), events);
            c.DisposableEffect({}, [&] {
                events.push_back("setup");
                return [&] { events.push_back("cleanup"); };
            });
            c.LaunchedEffect({}, [&]() -> Task<> { events.push_back("launch"); co_return; });
            show.Set(false); // the next pass removes the entire group before apply
        }
    });
    c.Recompose();
    CHECK_EQ(events, (std::vector<std::string>{"abandoned"}));
}

TEST(EffectsReplacedBeforeApplyStartOnlyWithTheFinalKeys) {
    Node root("root");
    std::vector<int> setup, launches;
    State<int> key(1);
    Composition c(root);
    c.SetContent([&] {
        const int k = key.Get();
        c.DisposableEffect(Keys(k), [&, k] {
            setup.push_back(k);
            return kiln::Function<void()>{};
        });
        c.LaunchedEffect(Keys(k), [&, k]() -> Task<> { launches.push_back(k); co_return; });
        if (k < 3) key.Set(k + 1);
    });
    c.Recompose();
    CHECK_EQ(setup, (std::vector<int>{3}));
    CHECK_EQ(launches, (std::vector<int>{3}));
}

TEST(SideEffectsRunAfterActivationAndKeyedEffectsSkipUnchangedKeys) {
    Node root("root");
    std::vector<std::string> events;
    Composition c(root);
    State<int> key(0), revision(0);
    c.SetContent([&] {
        const int k = key.Get();
        const int r = revision.Get();
        c.SideEffect([&, r] { events.push_back("side" + std::to_string(r)); });
        c.SideEffect(Keys(k), [&, k] { events.push_back("key" + std::to_string(k)); });
        c.DisposableEffect(Keys(k), [&, k] {
            events.push_back("start" + std::to_string(k));
            return [&, k] { events.push_back("stop" + std::to_string(k)); };
        });
    });
    c.Recompose();
    revision.Set(1);
    c.Recompose();
    key.Set(2);
    c.Recompose();
    CHECK_EQ(events, (std::vector<std::string>{"start0", "side0", "key0", "side1", "stop0", "start2", "side1", "key2"}));
}

// A DisposableEffect restarted with a key that also replaces a value remembered before it: its
// old disposal still sees the old value (Compose forgets the effect before anything goes).
TEST(RestartedEffectDisposesBeforeTheValuesReplacedWithIt) {
    std::vector<std::string> log;   // outlives the composition (its last disposal logs)
    bool alive1 = false, alive2 = false;
    Node root("root");
    Composition c(root);
    State<int> key(1);
    struct Resource {
        bool* alive;
        int id;
        Resource(bool* a, int i) : alive(a), id(i) { *alive = true; }
        ~Resource() { *alive = false; }
    };
    c.SetContent([&] {
        const int k = key.Get();
        Resource& r = c.RememberNew<Resource>(Keys(k), {}, k == 1 ? &alive1 : &alive2, k);
        c.DisposableEffect(Keys(&r), [&log, &r] {
            log.push_back("start" + std::to_string(r.id));
            return [&log, &r] { log.push_back("stop" + std::to_string(r.id) + (*r.alive ? " alive" : " dead")); };
        });
    });
    c.Recompose();
    key.Set(2);
    c.Recompose();
    CHECK((log == std::vector<std::string>{ "start1", "stop1 alive", "start2" }) && !alive1 && alive2);
}

TEST(LocalsRecomposeOnlyReaders) {
    Node root("root");
    Composition c(root);
    Local<int> theme(0);
    State<int> value(1);
    int readerRuns = 0, bystanderRuns = 0;
    int seen = -1;
    c.SetContent([&] {
        c.Provide(theme, value.Get(), [&] {
            c.Child([&] { ++bystanderRuns; }, Key(), nullptr);
            c.Child([&] { ++readerRuns; seen = c.Read(theme); });
        });
    });
    c.Recompose();
    CHECK_EQ(seen, 1);
    // The root re-runs (it read value) and so do its children; with memo keys the bystander skips.
    value.Set(5);
    c.Recompose();
    CHECK_EQ(seen, 5);
    Local<int> unprovided(7);
    int fallback = 0;
    c.SetContent([&] { fallback = c.Read(unprovided); });
    c.Recompose();
    CHECK_EQ(fallback, 7);
}

TEST(MemoKeysSkipChildren) {
    Node root("root");
    Composition c(root);
    State<int> unrelated(0), inner(0);
    int runs = 0;
    c.SetContent([&] {
        unrelated.Get();
        Keys memo(1);
        c.Child([&] { ++runs; inner.Get(); }, Key(), &memo);
    });
    c.Recompose();
    unrelated.Set(1);
    c.Recompose();
    CHECK_EQ(runs, 1);    // parent re-ran, child skipped: same memo, nothing it read changed
    inner.Set(1);
    c.Recompose();
    CHECK_EQ(runs, 2);    // its own read still invalidates it
}

TEST(StateChangeOnlyInvalidatesReadersOfOlderVersions) {
    State<int> value(0);
    Node root("root");
    Composition c(root);
    int before = 0, after = 0;
    c.SetContent([&] {
        c.Child([&] {
            ++before;
            const int old = value.Get();
            value.Set(1);
            Emit(c, std::to_string(old) + std::to_string(value.Get()));
        });
        c.Child([&] { ++after; Emit(c, std::to_string(value.Get())); });
    });
    c.Recompose();
    CHECK_EQ(root.Dump(), std::string("root(11,1)"));
    CHECK_EQ(before, 2);
    CHECK_EQ(after, 1);
}

TEST(DerivedRefreshBeforeApplyNotifiesExistingReaders) {
    State<int> value(0);
    Derived<int> doubled([&] { return value.Get() * 2; });
    Node root("root");
    Composition c(root);
    int rendered = -1;
    c.SetContent([&] { rendered = doubled.Get(); });
    c.Recompose();
    value.Set(5);
    CHECK_EQ(doubled.Get(), 10);
    c.Recompose();
    CHECK_EQ(rendered, 10);
}

TEST(DerivedValuesAreFreshAndNotify) {
    Node root("root");
    Composition c(root);
    State<int> a(2), b(3);
    Derived<int> sum([&] { return a.Get() + b.Get(); });
    Derived<bool> big([&] { return sum.Get() > 10; });
    int runs = 0;
    bool seenBig = false;
    c.SetContent([&] { ++runs; seenBig = big.Get(); });
    c.Recompose();
    a.Set(4);
    CHECK_EQ(sum.Get(), 7);       // fresh before any apply
    c.Recompose();
    CHECK_EQ(runs, 1);            // big stayed false: reader not re-run
    a.Set(9);
    c.Recompose();
    CHECK(seenBig);
    CHECK_EQ(runs, 2);
}

namespace {
    Task<> Ticker(State<int>& ticks, int n) {
        for (int i = 0; i < n; ++i) {
            co_await NextFrame{};
            ticks.Set(ticks.Peek() + 1);
        }
    }
    Task<int> Twice(int v) { co_await Yield{}; co_return v * 2; }
    Task<> UsesChild(int& out) { out = co_await Twice(21); }
}

TEST(TasksFramesAndCancellation) {
    Dispatcher d;
    State<int> ticks(0);
    Job job = Launch(d, Ticker(ticks, 5));
    d.RunFrame(1);
    d.RunFrame(2);
    CHECK_EQ(ticks.Peek(), 2);
    job.Cancel();
    d.RunFrame(3);
    CHECK_EQ(ticks.Peek(), 2);
    CHECK(!d.HasFrameWaiters());

    int out = 0;
    Job child = Launch(d, UsesChild(out));
    d.RunPending();
    CHECK_EQ(out, 42);
    CHECK(child.Done());
}

namespace {
    Task<> ThrowsNow() { throw std::runtime_error("now"); co_return; }
    Task<> ThrowsOnFrame(int& reached) {
        co_await NextFrame{};
        ++reached;
        throw std::runtime_error("frame");
    }
    Task<> CatchesChild(bool& caught) {
        int reached = 0;
        try { co_await ThrowsOnFrame(reached); } catch (const std::runtime_error&) { caught = true; }
    }
}

TEST(UncaughtTaskExceptionsReachTheResumer) {
    // A launch's uncaught exception goes to the thread (kotlinx's handler, a crash on Android):
    // from Launch when it throws before suspending, else from the frame or queue that resumed it.
    Dispatcher d;
    bool threw = false;
    try { Job j = Launch(d, ThrowsNow()); } catch (const std::runtime_error& e) { threw = std::string(e.what()) == "now"; }
    CHECK(threw);

    int reached = 0;
    Job job = Launch(d, ThrowsOnFrame(reached));
    threw = false;
    try { d.RunFrame(1); } catch (const std::runtime_error& e) { threw = std::string(e.what()) == "frame"; }
    CHECK(threw && reached == 1 && job.Done());
    d.RunFrame(2);   // nothing left to resume

    // An exception the task catches from a child stays inside it.
    bool caught = false;
    Job catching = Launch(d, CatchesChild(caught));
    d.RunFrame(3);
    CHECK(caught && catching.Done());
}

TEST(LaunchedEffectRestartsOnKeyChange) {
    Node root("root");
    Dispatcher d;
    Composition c(root, d);
    State<int> key(1);
    State<int> ticks(0);
    c.SetContent([&] {
        int k = key.Get();
        c.LaunchedEffect(Keys(k), [&] { return Ticker(ticks, 100); });
    });
    c.Recompose();
    d.RunFrame(1);
    CHECK_EQ(ticks.Peek(), 1);
    key.Set(2);
    c.Recompose();
    d.RunFrame(2);
    CHECK_EQ(ticks.Peek(), 2);   // exactly one ticker: the old one was cancelled
    c.SetContent([] {});
    c.Recompose();
    d.RunFrame(3);
    CHECK_EQ(ticks.Peek(), 2);   // removed with its group
}

TEST(RememberUpdatedStateKeepsALaunchedEffectOnTheLatestValue) {
    Node root("root");
    Dispatcher d;
    State<int> input(1);
    int started = 0;
    std::vector<int> seen;
    const State<int>* cell = nullptr;
    Composition c(root, d);
    c.SetContent([&] {
        const auto& latest = RememberUpdatedState(input.Get());
        if (cell) CHECK_EQ(cell, &latest);
        cell = &latest;
        c.LaunchedEffect({}, [&, value = cell]() -> Task<> {
            ++started;
            for (;;) {
                co_await NextFrame{};
                seen.push_back(value->Get());
            }
        });
    });
    c.Recompose();
    d.RunFrame(1);
    input.Set(2);
    c.Recompose();
    d.RunFrame(2);
    CHECK_EQ(started, 1);
    CHECK_EQ(seen, (std::vector<int>{1, 2}));
}

TEST(SnapshotFlowFirstCollectorCanReadNoState) {
    State<bool> state(false);
    auto& d = Dispatcher::Main();
    std::vector<bool> seen;
    int constantRuns = 0;
    auto first = Launch(d, SnapshotFlow<int>([&] { ++constantRuns; return 1; }).Collect([](int v) { CHECK_EQ(v, 1); }));
    d.RunPending();
    auto second = Launch(d, SnapshotFlow<bool>([&] { return state.Get(); }).Collect([&](bool value) { seen.push_back(value); }));
    d.RunPending();
    state.Set(true);
    Observation::ApplyChanges();
    d.RunPending();
    CHECK_EQ(constantRuns, 1);
    CHECK((seen == std::vector<bool>{ false, true }));
}

TEST(SnapshotFlowEmitsDistinctValuesAfterChangesApply) {
    Dispatcher& d = Dispatcher::Main();
    State<int> a(1), b(10);
    std::vector<int> seen;
    // The flow object is gone before the task first runs (as when an effect returns it).
    Task<> task = SnapshotFlow<int>([&] { return a.Get() + b.Get(); }).Collect([&](const int& v) { seen.push_back(v); });
    Job job = Launch(d, std::move(task));
    d.RunPending();
    CHECK(seen == std::vector<int>{ 11 });
    a.Set(2);
    d.RunPending();
    CHECK(seen.size() == 1u);   // nothing until the change applies
    Observation::ApplyChanges();
    d.RunPending();
    CHECK(seen == (std::vector<int>{ 11, 12 }));
    a.Set(1);
    b.Set(11);   // the same sum: not emitted again
    Observation::ApplyChanges();
    d.RunPending();
    CHECK(seen == (std::vector<int>{ 11, 12 }));
    job.Cancel();
    a.Set(5);
    Observation::ApplyChanges();
    d.RunPending();
    CHECK(seen.size() == 2u);
}

TEST(SnapshotFlowReadBlockRejectsStateMutationButCollectorCanWrite) {
    Dispatcher& d = Dispatcher::Main();
    State<int> value(7), collected(0);
    StateList<int> list;
    list.Add(1);
    auto rejects = [&](kiln::Function<int()> read) {
        bool rejected = false;
        auto job = Launch(d, [](kiln::Function<int()> block, bool* failed) -> Task<> {
            try { co_await SnapshotFlow<int>(std::move(block)).Collect([](const int&) {}); }
            catch (const std::logic_error&) { *failed = true; }
        }(std::move(read), &rejected));
        d.RunPending();
        CHECK(rejected && job.Done());
    };
    rejects([&] { value.Set(8); return value.Get(); });
    rejects([&] { list.Clear(); return int(list.Size()); });
    CHECK_EQ(value.Peek(), 7);
    CHECK_EQ(list.Size(), 1u);
    auto success = Launch(d, SnapshotFlow<int>([&] { value.Set(value.Get()); return value.Get(); })
        .Collect([&](const int& v) { collected.Set(v); }));
    d.RunPending();
    CHECK_EQ(collected.Peek(), 7);
    success.Cancel();
}

TEST(SnapshotFlowReplacesSubscriptionsWhenTheReadSetChanges) {
    Dispatcher& d = Dispatcher::Main();
    State<int> a(1), b(2);
    State<bool> useA(true);
    std::vector<int> seen;
    int readCount = 0;
    auto job = Launch(d, SnapshotFlow<int>([&] { ++readCount; return useA.Get() ? a.Get() : b.Get(); })
        .Collect([&](const int& v) { seen.push_back(v); }));
    d.RunPending();
    useA.Set(false);
    Observation::ApplyChanges();
    d.RunPending();
    a.Set(3);
    Observation::ApplyChanges();
    d.RunPending();
    CHECK_EQ(readCount, 2);
    b.Set(4);
    Observation::ApplyChanges();
    d.RunPending();
    CHECK_EQ(seen, (std::vector<int>{1, 2, 4}));
    job.Cancel();
}

TEST(ConflatedChannelKeepsOnlyTheLatestValue) {   // Channel(CONFLATED)
    Dispatcher& d = Dispatcher::Main();
    auto channel = Channel<int>::Conflated();
    CHECK(channel->TrySend(1));
    CHECK(channel->TrySend(2));   // replaces 1
    std::vector<int> got;
    Job job = Launch(d, [](Channel<int>* c, std::vector<int>* out) -> Task<> {
        while (auto v = co_await c->Next()) out->push_back(*v);
    }(channel.get(), &got));
    d.RunPending();
    CHECK(got == std::vector<int>{ 2 });
    CHECK(channel->TrySend(3));
    d.RunPending();
    CHECK(got == (std::vector<int>{ 2, 3 }));
    Channel<int> bounded(1);
    CHECK(bounded.TrySend(1));
    CHECK(!bounded.TrySend(2));   // the default fails when full
    job.Cancel();
}

// movableContentOf: content that moves from one parent to another keeps its state and nodes;
// content no site calls any more is disposed.
TEST(MovableContentMovesItsStateAndNodes) {
    Node root("root");
    Composition c(root);
    State<bool> left(true), shown(true);
    int* slot = nullptr;
    int disposed = 0;
    std::optional<MovableContent<>> movable;
    c.SetContent([&] {
        if (!movable) movable.emplace(kiln::Function<void()>([&] {
            slot = &c.Remember<int>([] { return 7; });
            c.DisposableEffect(Keys(0), [&] { return kiln::Function<void()>([&] { ++disposed; }); });
            Emit(c, "content");
        }));
        Emit(c, "a", [&] { if (shown.Get() && left.Get()) (*movable)(); });
        Emit(c, "b", [&] { if (shown.Get() && !left.Get()) (*movable)(); });
    });
    c.Recompose();
    CHECK_EQ(root.Dump(), std::string("root(a(content),b)"));
    int* before = slot;
    *slot = 8;
    TreeNode* node = static_cast<Node*>(root.children[0])->children[0];
    left.Set(false);
    c.Recompose();
    CHECK_EQ(root.Dump(), std::string("root(a,b(content))"));
    CHECK(slot == before);
    CHECK_EQ(*slot, 8);
    CHECK(static_cast<Node*>(root.children[1])->children[0] == node);
    CHECK_EQ(disposed, 0);
    shown.Set(false);
    c.Recompose();
    CHECK_EQ(root.Dump(), std::string("root(a,b)"));
    CHECK_EQ(disposed, 1);
}

TEST(MovableContentDisposesBeforeTheEnclosingRemembersAreReleased) {
    Node root("root");
    std::weak_ptr<int> enclosing;
    bool disposedWhileLive = false;
    Composition c(root);
    MovableContent<> movable([&] {
        c.DisposableEffect({}, [&] { return [&] { disposedWhileLive = !enclosing.expired(); }; });
    });
    c.SetContent([&] {
        enclosing = c.Remember<std::shared_ptr<int>>([] { return std::make_shared<int>(1); });
        movable();
    });
    Composition::RecomposeAll();
    c.SetContent([] {});
    Composition::RecomposeAll();
    CHECK(disposedWhileLive);
    CHECK(enclosing.expired());
}

// The new call can be visited while the old group still belongs to the parent's old groups.
TEST(MovableContentWaitsForItsOldSiteToLeave) {
    Node root("root");
    State<bool> nested(false);
    int initialized = 0;
    Composition c(root);
    MovableContent<> movable([&] {
        int& value = c.Remember<int>([&] { return ++initialized; });
        Emit(c, std::to_string(value));
    });
    c.SetContent([&] {
        if (nested.Get()) Emit(c, "parent", movable);
        else movable();
    });
    c.Recompose();
    CHECK_EQ(root.Dump(), std::string("root(1)"));
    if (root.children.empty()) return;
    TreeNode* child = root.children.front();
    nested.Set(true);
    c.Recompose();
    CHECK_EQ(root.Dump(), std::string("root(parent(1))"));
    if (root.children.size() == 1 && static_cast<Node*>(root.children.front())->children.size() == 1)
        CHECK_EQ(static_cast<Node*>(root.children.front())->children.front(), child);
    nested.Set(false);
    c.Recompose();
    CHECK_EQ(root.Dump(), std::string("root(1)"));
    CHECK_EQ(initialized, 1);
}

// Between compositions (the Recomposer's moves): content one composition drops in a frame is
// adopted by another that starts calling it, whichever of them recomposes first; a second site
// while the first still calls it gets state of its own.
TEST(MovableContentMovesBetweenCompositions) {
    Node rootA("a"), rootB("b");
    Composition a(rootA), b(rootB);
    State<int> where(0);   // 0: in a, 1: in b, 2: both, 3: neither
    State<int> tick(0);
    std::map<Composition*, int*> slots;
    std::vector<Composition*> runs;
    int disposed = 0;
    MovableContent<> movable(kiln::Function<void()>([&] {
        Composition& c = *Composition::Current();
        tick.Get();
        runs.push_back(&c);
        slots[&c] = &c.Remember<int>([] { return 7; });
        c.DisposableEffect(Keys(0), [&] { return kiln::Function<void()>([&] { ++disposed; }); });
        Emit(c, "content");
    }));
    a.SetContent([&] { const int w = where.Get(); if (w == 0 || w == 2) movable(); });
    b.SetContent([&] { const int w = where.Get(); if (w == 1 || w == 2) movable(); });
    Composition::RecomposeAll();
    CHECK_EQ(rootA.Dump() + rootB.Dump(), std::string("a(content)b"));
    int* slot = slots[&a];
    *slot = 8;
    TreeNode* node = rootA.children[0];

    // a recomposes first and drops it; b adopts it.
    where.Set(1);
    Composition::RecomposeAll();
    CHECK_EQ(rootA.Dump() + rootB.Dump(), std::string("ab(content)"));
    CHECK(slots[&b] == slot && *slot == 8 && rootB.children[0] == node && disposed == 0);
    // Its reads now recompose it in b.
    runs.clear();
    tick.Set(1);
    Composition::RecomposeAll();
    CHECK(runs == std::vector<Composition*>{ &b });

    // Back: a asks for it before b has dropped it; the insert waits for the end of the batch.
    where.Set(0);
    Composition::RecomposeAll();
    CHECK_EQ(rootA.Dump() + rootB.Dump(), std::string("a(content)b"));
    CHECK(slots[&a] == slot && *slot == 8 && rootA.children[0] == node && disposed == 0);

    // Both: the second site composes anew, the first keeps its state.
    slots.clear();
    where.Set(2);
    Composition::RecomposeAll();
    CHECK_EQ(rootA.Dump() + rootB.Dump(), std::string("a(content)b(content)"));
    CHECK(slots[&b] && slots[&b] != slot && *slots[&b] == 7 && rootA.children[0] == node);

    where.Set(3);
    Composition::RecomposeAll();
    CHECK_EQ(rootA.Dump() + rootB.Dump(), std::string("ab"));
    CHECK_EQ(disposed, 2);
}

// A section keeps its own identity but its reads recompose the enclosing scope.
TEST(SectionReadsRecomposeTheParent) {
    Node root("root");
    Composition c(root);
    State<int> n(1);
    int parentRuns = 0;
    int* slot = nullptr;
    c.SetContent([&] {
        ++parentRuns;
        int seen = 0;
        c.Section([&] {
            slot = &c.Remember<int>([] { return 9; });
            seen = n.Get();
        }, Key("section"));
        Emit(c, "n" + std::to_string(seen));
    });
    c.Recompose();
    int* before = slot;
    n.Set(2);
    c.Recompose();
    CHECK_EQ(root.Dump(), std::string("root(n2)"));
    CHECK_EQ(parentRuns, 2);
    CHECK(slot == before);
}

// A tracked run nested in one of the same subscriber keeps the reads made before it.
TEST(NestedObservationOfTheSameSubscriberKeepsItsReads) {
    struct Counter : Subscriber { int changes = 0; void OnStateChanged() override { ++changes; } };
    Counter s;
    State<int> before(1), inside(1);
    Observation::Track(s, [&] {
        (void)before.Get();
        Observation::Track(s, [&] { (void)inside.Get(); });
    });
    before.Set(2);
    Observation::ApplyChanges();
    CHECK_EQ(s.changes, 1);
    inside.Set(2);
    Observation::ApplyChanges();
    CHECK_EQ(s.changes, 2);
}

namespace {
    struct RememberEvent final : RememberObserver {
        std::vector<int>& events;
        int id;
        RememberEvent(std::vector<int>& log, int key) : events(log), id(key) {}
        void OnRemembered() override { events.push_back(id); }
        void OnForgotten() override { events.push_back(-id); }
    };
}

TEST(RememberObserverTailSlotsForgottenAfterKeyedGroups) {
    for (bool multiple : { false, true }) {
        std::vector<int> log;
        State<int> key(1);
        State<bool> includeTail(true);
        Node root("root");
        Composition c(root);
        c.SetContent([&] {
            auto keyed = [&](int k) {
                c.Child([&, k] {
                    c.RememberNew<RememberEvent>({}, {}, log, k);
                    Emit(c, "item" + std::to_string(k));
                }, Key(k));
            };
            keyed(key.Get());
            if (multiple) keyed(2);
            if (!includeTail.Get()) return;
            c.RememberNew<RememberEvent>({}, {}, log, 3);
            if (multiple) {
                Emit(c, "trailing");
                c.RememberNew<RememberEvent>({}, {}, log, 4);
            }
        });
        c.Recompose();
        CHECK(log == (multiple ? std::vector<int>{ 1, 2, 3, 4 } : std::vector<int>{ 1, 3 }));
        log.clear();
        key.Set(100);
        includeTail.Set(false);
        c.Recompose();
        CHECK(log == (multiple ? std::vector<int>{ -4, -3, -1, 100 } : std::vector<int>{ -3, -1, 100 }));
    }
}

TEST(MovableContentMovesWhileRemovingTailGroups) {
    std::vector<int> log;
    State<bool> inMain(true);
    State<int> count(2);
    Node main("main"), sub("sub");
    Composition a(main), b(sub);
    MovableContent<> content(kiln::Function<void()>([&] {
        auto& c = *Composition::Current();
        c.RememberNew<RememberEvent>({}, {}, log, 1);
        for (int i = 0; i < count.Get(); ++i) {
            c.RememberNew<RememberEvent>({}, {}, log, i + 2);
            Emit(c, "item" + std::to_string(i));
        }
    }));
    a.SetContent([&] { if (inMain.Get()) { Emit(a, "padding"); content(); } });
    b.SetContent([&] { if (!inMain.Get()) content(); });
    Composition::RecomposeAll();
    CHECK_EQ(main.Dump(), "main(padding,item0,item1)");
    CHECK((log == std::vector<int>{ 1, 2, 3 }));
    inMain.Set(false);
    count.Set(1);
    Composition::RecomposeAll();
    CHECK_EQ(main.Dump() + sub.Dump(), "mainsub(item0)");
    CHECK((log == std::vector<int>{ 1, 2, 3, -3 }));
}

TEST(RememberObserverHearsRememberedAndForgotten) {
    Node root("root");
    Composition c(root);
    std::vector<std::string> log;
    struct Watch final : RememberObserver {
        std::vector<std::string>* log;
        int id;
        Watch(std::vector<std::string>* l, int i) : log(l), id(i) {}
        void OnRemembered() override { log->push_back("+" + std::to_string(id)); }
        void OnForgotten() override { log->push_back("-" + std::to_string(id)); }
    };
    State<bool> shown(true);
    State<int> k(1);
    c.SetContent([&] {
        if (shown.Get()) c.Remember<Watch>([&] { return Watch(&log, k.Get()); }, Keys(k.Get()));
    });
    c.Recompose();
    CHECK(log == std::vector<std::string>{ "+1" });
    k.Set(2);   // new keys: the old value is forgotten, the new one remembered
    c.Recompose();
    CHECK(log == (std::vector<std::string>{ "+1", "-1", "+2" }));
    shown.Set(false);
    c.Recompose();
    CHECK(log.back() == "-2");
}

TEST(RecomposeScopeAndComputedLocalsAndLocalContext) {
    Node root("root");
    Composition c(root);
    static Local<int> base(1);
    static Local<int> twice = LocalWithComputedDefault<int>([](const LocalAccessorScope& s) { return s.CurrentValue(base) * 2; });
    int runs = 0, seenTwice = 0, seenCaptured = 0;
    RecomposeScope scope;
    CompositionLocalContext captured;
    State<int> provided(5);
    c.SetContent([&] {
        c.Provide(base, provided.Get(), [&] {
            c.Child([&] {
                ++runs;
                scope = c.CurrentRecomposeScope();
                seenTwice = c.Read(twice);
                captured = c.CurrentLocalContext();
            });
        });
        // Elsewhere, outside the provider, the captured context brings the value along.
        c.Provide(captured, [&] { c.Child([&] { seenCaptured = c.Read(base); }); });
    });
    c.Recompose();
    c.Recompose();   // the captured context was taken after its first use
    CHECK_EQ(seenTwice, 10);
    CHECK_EQ(seenCaptured, 5);
    const int before = runs;
    scope.Invalidate();
    c.Recompose();
    CHECK_EQ(runs, before + 1);
}

TEST(ProduceStateSetsFromItsTask) {
    Dispatcher& d = Dispatcher::Main();
    Node root("root");
    Composition c(root);
    std::shared_ptr<Channel<int>> channel = Channel<int>::Conflated();
    int shown = -1;
    c.SetContent([&] {
        State<int>& s = ProduceState<int>(0, Keys(), [channel](ProduceStateScope<int> p) -> Task<> {
            for (;;) {
                auto v = co_await channel->Next();
                if (!v) co_return;
                p.Set(*v);
            }
        });
        shown = s.Get();
    });
    c.Recompose();
    d.RunPending();
    channel->TrySend(7);
    d.RunPending();
    c.Recompose();
    CHECK_EQ(shown, 7);
    StateMap<std::string, int> m;
    StateSet<int> set;
    m.Put("a", 1);
    CHECK(set.Add(3) && !set.Add(3) && set.Contains(3) && *m.Find("a") == 1);
}

TEST(WithContextRunsOffTheMainThreadAndResumesOnIt) {
    Dispatcher& d = Dispatcher::Main();
    BackgroundDispatcher pool(2, "test");
    const auto mainThread = std::this_thread::get_id();
    std::thread::id workThread, resumedThread;
    int result = 0;
    Job job = Launch(d, [](BackgroundDispatcher* pool, std::thread::id* work, std::thread::id* resumed, int* out) -> Task<> {
        *out = co_await WithContext(*pool, [work] { *work = std::this_thread::get_id(); return 42; });
        *resumed = std::this_thread::get_id();
    }(&pool, &workThread, &resumedThread, &result));
    for (int i = 0; i < 2000 && result == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        d.RunPending();
    }
    CHECK_EQ(result, 42);
    CHECK(workThread != mainThread && resumedThread == mainThread);
    // A task cancelled while its work runs is not resumed.
    std::atomic<bool> release{ false }, ran{ false };
    bool resumedAfterCancel = false;
    Job cancelled = Launch(d, [](BackgroundDispatcher* pool, std::atomic<bool>* release, std::atomic<bool>* ran, bool* resumed) -> Task<> {
        co_await WithContext(*pool, [release, ran] { while (!*release) std::this_thread::yield(); *ran = true; });
        *resumed = true;
    }(&pool, &release, &ran, &resumedAfterCancel));
    cancelled.Cancel();
    release = true;
    for (int i = 0; i < 2000 && !ran; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    d.RunPending();
    CHECK(ran && !resumedAfterCancel);
}

// ReusableComposition: deactivate forgets remembered state and stops observing, keeps the nodes;
// new content takes them over (CompositionReusingTests).
TEST(DeactivatedCompositionForgetsStateAndReusesNodes) {
    struct Reusable : Node {
        using Node::Node;
        int deactivated = 0, reused = 0;
        void OnDeactivate() override { ++deactivated; }
        void OnReuse() override { ++reused; }
    };
    // Declared before the composition: its destructor forgets into them.
    std::vector<std::string> log;
    struct Watch final : RememberObserver {
        std::vector<std::string>* log;
        explicit Watch(std::vector<std::string>* l) : log(l) {}
        void OnForgotten() override { log->push_back("forgotten"); }
    };
    State<int> read(0);
    int runs = 0, disposed = 0;
    Reusable* made = nullptr;
    Node root("root");
    Composition c(root);
    auto content = [&](std::string name) {
        return [&, name] {
            ++runs;
            (void)read.Get();
            c.Remember<Watch>([&] { return Watch(&log); });
            c.DisposableEffect(Keys(), [&] { return kiln::Function<void()>([&] { ++disposed; }); });
            auto& n = c.Node<Reusable>([&, name] { auto p = std::make_unique<Reusable>(name); made = p.get(); return p; },
                                       [name](Reusable& r) { r.name = name; });
            (void)n;
        };
    };
    c.SetContent(content("a"));
    c.Recompose();
    Reusable* first = made;
    CHECK(root.Dump() == "root(a)");
    c.Deactivate();
    CHECK(c.IsDeactivated());
    CHECK(log == std::vector<std::string>{ "forgotten" });
    CHECK_EQ(disposed, 1);
    CHECK_EQ(first->deactivated, 1);
    read.Set(1);            // no longer observed
    c.Recompose();
    CHECK_EQ(runs, 1);
    c.SetContent(content("b"));
    c.Recompose();
    CHECK_EQ(runs, 2);
    CHECK(made == first);   // the same node, updated
    CHECK_EQ(first->reused, 1);
    CHECK(root.Dump() == "root(b)");
    read.Set(2);            // observed again
    c.Recompose();
    CHECK_EQ(runs, 3);
}

namespace {
    Task<> FirstFrame(std::int64_t& seen) { seen = co_await NextFrame{}; }
}

TEST(AGatedCompositionsEffectsWaitForTheGate) {
    // A dialog's content until its window shows: its LaunchedEffect gets no frames, and does
    // not keep the host drawing; released, it starts on the next frame.
    Node root("root");
    Dispatcher d;
    Composition c(root, d);
    auto gate = std::make_shared<FrameGate>();
    gate->held = true;
    c.SetFrameGate(gate);
    std::int64_t seen = 0;
    c.SetContent([&] { c.LaunchedEffect({}, [&] { return FirstFrame(seen); }); });
    c.Recompose();
    d.RunFrame(10);
    d.RunFrame(20);
    CHECK_EQ(seen, std::int64_t(0));
    CHECK(!d.HasFrameWaiters());
    gate->held = false;
    CHECK(d.HasFrameWaiters());
    d.RunFrame(30);
    CHECK_EQ(seen, std::int64_t(30));
    c.SetContent([] {});
    c.Recompose();
}

// ProduceStateTest.awaitDispose, CompositionLocalTests' providesDefault / providesComputed,
// CompositionTests' hasInvalidations, and the state collections' bulk operations.
TEST(ProduceStateAwaitDisposeRunsWhenTheCallLeaves) {
    Dispatcher& d = Dispatcher::Main();
    Node root("root");
    Composition c(root);
    State<bool> show(true);
    int disposed = 0;
    c.SetContent([&] {
        if (show.Get()) c.Child([&] {
            ProduceState<int>(0, Keys(), [&disposed](ProduceStateScope<int> p) -> Task<> {
                p.Set(1);
                co_await p.AwaitDispose([&disposed] { ++disposed; });
            });
        });
    });
    c.Recompose();
    d.RunPending();
    CHECK_EQ(disposed, 0);
    show.Set(false);
    Observation::ApplyChanges();   // as Compose: invalidations arrive with the applied change
    CHECK(c.HasInvalidations());
    c.Recompose();
    d.RunPending();
    CHECK(!c.HasInvalidations());
    CHECK_EQ(disposed, 1);
}

TEST(ProvidesDefaultAndComputed) {
    Node root("root");
    Composition c(root);
    static const Local<int> size(1);
    static const Local<int> doubled(0);
    int inner = 0, outerDefault = 0, computed = 0;
    c.SetContent([&] {
        c.ProvideDefault(size, 5, [&] { c.Child([&] { outerDefault = c.Read(size); }); });
        c.Provide(size, 3, [&] {
            c.ProvideDefault(size, 5, [&] { c.Child([&] { inner = c.Read(size); }); });   // keeps 3
            c.ProvideComputed<int>(doubled, [](const LocalAccessorScope& s) { return s.CurrentValue(size) * 2; },
                                   [&] { c.Child([&] { computed = c.Read(doubled); }); });
        });
    });
    c.Recompose();
    CHECK_EQ(outerDefault, 5);
    CHECK_EQ(inner, 3);
    CHECK_EQ(computed, 6);
}

TEST(ComputedLocalsFollowOverridesAtEachRead) {
    static const Local<int> size(2), doubled(0);
    Node root("root");
    State<int> requested(5);
    Composition c(root);
    int outer = 0, inner = 0, calls = 0, outerReads = 0;
    CompositionLocalContext context;
    c.SetContent([&] {
        c.ProvideComputed<int>(doubled, [&](const LocalAccessorScope& a) { ++calls; return 2 * a.CurrentValue(size); }, [&] {
            CHECK_EQ(calls, 0); // not evaluated at the provider
            ++outerReads;
            outer = c.Read(doubled);
            context = c.CurrentLocalContext();
            c.ProvideDefault(doubled, -1, [&] {
                c.Provide(size, requested.Get(), [&] { inner = c.Read(doubled); });
            });
        });
    });
    c.Recompose();
    CHECK_EQ(outer, 4);
    CHECK_EQ(inner, 10);
    CHECK_EQ(calls, 2);
    requested.Set(7);
    c.Recompose();
    CHECK_EQ(inner, 14);
    CHECK_EQ(outerReads, 1); // the inner override doesn't invalidate the outer reader

    Node otherRoot("other");
    Composition other(otherRoot);
    int restored = 0;
    other.SetContent([&] {
        other.Provide(context, [&] { other.Provide(size, 9, [&] { restored = other.Read(doubled); }); });
    });
    other.Recompose();
    CHECK_EQ(restored, 18);
}

TEST(StateCollectionsBulkOperationsAreOneChange) {
    StateList<int> l;
    for (int i = 0; i < 6; ++i) l.Add(i);
    const auto v0 = l.Version();
    l.RemoveRange(1, 4);
    CHECK_EQ(l.Version(), v0 + 1);
    CHECK(l.Get() == (std::vector<int>{ 0, 4, 5 }));
    StateMap<std::string, int> m;
    const auto m0 = m.Version();
    m.PutAll(std::map<std::string, int>{ { "a", 1 }, { "b", 2 } });
    CHECK_EQ(m.Version(), m0 + 1);
    CHECK(m.ContainsValue(2) && !m.ContainsValue(3) && m.Keys().size() == 2);
    StateSet<int> s;
    CHECK(s.AddAll(std::vector<int>{ 1, 2, 3, 4 }));
    const auto s0 = s.Version();
    CHECK(!s.AddAll(std::vector<int>{ 1, 2 }));
    CHECK_EQ(s.Version(), s0);
    CHECK(s.ContainsAll(std::vector<int>{ 1, 4 }) && !s.ContainsAll(std::vector<int>{ 1, 9 }));
    CHECK(s.RetainAll(std::vector<int>{ 1, 2, 3 }));
    CHECK(s.RemoveAll(std::vector<int>{ 3, 9 }));
    CHECK(s.Get() == (std::unordered_set<int>{ 1, 2 }));
}

TEST(PostingToTheDispatcherOfAThreadThatEnded) {
    // As a pool's worker does whose caller's thread has ended, the main one's at exit among them.
    Dispatcher* ended = nullptr;
    auto token = std::make_shared<int>(1);
    int runs = 0;
    std::thread([&] {
        ended = &Dispatcher::Main();
        ended->SetRemoteWake([&] { ++runs; });
        ended->Post([&runs, token] { ++runs; });
        CHECK_EQ(token.use_count(), 2);
    }).join();
    CHECK_EQ(token.use_count(), 1);   // what it had not run went with it
    ended->PostFromAnyThread([&runs] { ++runs; });
    CHECK_EQ(runs, 0);
    CHECK(ended != &Dispatcher::Main());
}
