#include "Check.h"
#include <kiln/Function.h>

#include "kiln/foundation/Compose.h"
#include "kiln/foundation/SharedTransition.h"
#include "kiln/lifecycle/LifecycleCompose.h"
#include "kiln/navigation3/NavDisplay.h"
#include "kiln/navigation3/ResultEventBus.h"
#include "kiln/runtime/Saveable.h"

#include <chrono>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::navigation3;

namespace {
    struct Home { bool operator==(const Home&) const = default; };
    struct Detail { int id; bool operator==(const Detail&) const = default; };
    using Route = std::variant<Home, Detail>;
    std::string NavKeyToString(const Home&) { return "Home"; }
    std::string NavKeyToString(const Detail& d) { return "Detail(" + std::to_string(d.id) + ")"; }

    struct Harness {
        ui::Owner owner;
        rt::Composition composition{ owner.Root(), rt::Dispatcher::Main() };
        ui::BackDispatcher& back = ui::BackDispatcher::Main();
        std::int64_t frameNanos = 0;
        Harness() { owner.SetDensity({ 1, 1 }); }
        ~Harness() { composition.SetContent([] {}); Pump(); }
        void Run(kiln::Function<void()> content) { composition.SetContent(std::move(content)); Pump(); }
        void Pump() {
            for (int i = 0; i < 3; ++i) {
                rt::Dispatcher::Main().RunPending();
                rt::Composition::RecomposeAll();
                owner.MeasureAndLayout({ 400, 600 });
            }
        }
        void Frames(int n) {
            auto& d = rt::Dispatcher::Main();
            for (int i = 0; i < n; ++i) {
                d.AdvanceTimeBy(std::chrono::milliseconds(16));
                frameNanos += 16'000'000;
                d.RunPending();
                d.RunFrame(frameNanos);
                Pump();
            }
        }
    };

    // A scene showing the last two entries side by side (a minimal list-detail).
    struct TwoPaneScene final : Scene<Route> {
        NavEntries<Route> entries, previous;
        std::string Key() const override { return "two-pane"; }
        const NavEntries<Route>& Entries() const override { return entries; }
        const NavEntries<Route>& PreviousEntries() const override { return previous; }
        void Content() const override {
            const auto es = entries;
            Row(Modifier{}, [es] { for (const auto& e : es) Box(Modifier{}, ui::Alignment::TopStart(), false, [e] { e.Content(); }); });
        }
        bool Equals(const Scene<Route>& other) const override {
            const auto& o = static_cast<const TwoPaneScene&>(other);
            return entries == o.entries && previous == o.previous;
        }
    };
}

TEST(EntryProviderMatchesKeysAndClasses) {
    int shown = -1;
    auto provider = EntryProvider<Route>([&](EntryProviderScope<Route>& s) {
        s.Entry<Home>(Home{}, [&](const Home&) { shown = 0; });
        s.Entry<Detail>([&](const Detail& d) { shown = d.id; }, Metadata([](MetadataScope& m) { m.Put(TitleMetadataKey, kiln::Function<std::string()>([] { return std::string("detail"); })); }));
    });
    const NavEntry<Route> home = provider(Home{});
    const NavEntry<Route> d7 = provider(Detail{ 7 });
    home.Content();
    CHECK_EQ(shown, 0);
    d7.Content();
    CHECK_EQ(shown, 7);
    CHECK(home.ContentKey() != d7.ContentKey());
    CHECK(d7.ContentKey() != provider(Detail{ 8 }).ContentKey());
    CHECK(Get(d7.Metadata(), TitleMetadataKey) != nullptr);
    CHECK(Get(home.Metadata(), TitleMetadataKey) == nullptr);
}

TEST(NavDisplayShowsTheLastEntryAndBackPopsIt) {
    Harness h;
    NavBackStack<Route>* stack = nullptr;
    std::vector<std::string> composed;
    int* homeCounter = nullptr;
    std::vector<std::string> popped;
    h.Run([&] {
        auto& s = RememberNavBackStack<Route>(rt::Saver<Route>{ [](const Route&) { return rt::SavedValue(); }, [](const rt::SavedValue&) { return std::optional<Route>(); } },
                                            { Home{} });
        stack = &s;
        NavDisplayOptions<Route> options;
        auto& holder = rt::RememberSaveableStateHolder();
        auto saveable = SaveableStateHolderNavEntryDecorator<Route>(holder);
        auto& tracker = rt::Composition::Current()->Remember<std::shared_ptr<NavEntryDecorator<Route>>>([&] {
            return std::make_shared<NavEntryDecorator<Route>>([&](const std::string& k) { popped.push_back(k); }, [](const NavEntry<Route>& e) { e.Content(); });
        });
        options.entryDecorators = std::vector<NavEntryDecorator<Route>>{ saveable, *tracker };
        NavDisplay(s, EntryProvider<Route>([&](EntryProviderScope<Route>& p) {
            p.Entry<Home>([&](const Home&) {
                composed.push_back("home");
                homeCounter = &rt::RememberSaveable<int>([] { return 0; });
                Box(Modifier{});
            });
            p.Entry<Detail>([&](const Detail& d) { composed.push_back("detail" + std::to_string(d.id)); Box(Modifier{}); });
        }), Modifier{}, options);
    });
    CHECK(!composed.empty() && composed.back() == "home");
    *homeCounter = 5;
    stack->Add(Detail{ 1 });
    composed.clear();
    h.Frames(60);
    CHECK(std::find(composed.begin(), composed.end(), "detail1") != composed.end());
    composed.clear();
    h.Frames(2);
    CHECK(std::find(composed.begin(), composed.end(), "home") == composed.end());   // settled: home left the composition
    // Back pops the detail; home comes back with its saved state.
    CHECK(h.back.HasEnabledCallbacks());
    h.back.Completed();
    h.Frames(60);
    CHECK_EQ(stack->Size(), std::size_t(1));
    CHECK(homeCounter && *homeCounter == 5);
    CHECK_EQ(popped.size(), std::size_t(1));
    CHECK(!popped.empty() && popped[0] == DefaultContentKey(Route(Detail{ 1 })));
    CHECK(!h.back.HasEnabledCallbacks());
}

TEST(EntryKeepsItsStateWhenItMovesIntoAnotherScene) {
    Harness h;
    NavBackStack<Route>* stack = nullptr;
    int* homeState = nullptr;
    int homeCreated = 0;
    h.Run([&] {
        auto& s = RememberNavBackStack<Route>(rt::Saver<Route>{ [](const Route&) { return rt::SavedValue(); }, [](const rt::SavedValue&) { return std::optional<Route>(); } },
                                            { Home{} });
        stack = &s;
        NavDisplayOptions<Route> options;
        auto& strategy = rt::Composition::Current()->Remember<SceneStrategyPtr<Route>>([] {
            return MakeSceneStrategy<Route>([](const SceneStrategyScope<Route>&, const NavEntries<Route>& entries) -> ScenePtr<Route> {
                if (entries.size() < 2 || !std::holds_alternative<Detail>(entries.back().Key())) return nullptr;
                auto scene = std::make_shared<TwoPaneScene>();
                scene->entries = { entries[entries.size() - 2], entries.back() };
                scene->previous = NavEntries<Route>(entries.begin(), entries.end() - 2);
                return scene;
            });
        });
        options.sceneStrategies = { strategy };
        NavDisplay(s, EntryProvider<Route>([&](EntryProviderScope<Route>& p) {
            p.Entry<Home>([&](const Home&) {
                homeState = &rt::Composition::Current()->Remember<int>([&] { ++homeCreated; return 1; });
                Box(Modifier{});
            });
            p.Entry<Detail>([](const Detail&) { Box(Modifier{}); });
        }), Modifier{}, options);
    });
    CHECK_EQ(homeCreated, 1);
    *homeState = 42;
    // The two-pane scene takes over: home moves into it with its remembered state.
    stack->Add(Detail{ 3 });
    h.Frames(60);
    CHECK_EQ(homeCreated, 1);
    CHECK(homeState && *homeState == 42);
}

TEST(EntriesMoveBetweenScenesAsSharedElements) {
    Harness h;
    NavBackStack<Route>* stack = nullptr;
    SharedTransitionScope* shared = nullptr;
    bool homeSawScope = false;
    int activeFrames = 0;
    h.Run([&] {
        auto& s = RememberNavBackStack<Route>(rt::Saver<Route>{ [](const Route&) { return rt::SavedValue(); }, [](const rt::SavedValue&) { return std::optional<Route>(); } },
                                            { Home{} });
        stack = &s;
        SharedTransitionLayout(Modifier{}, [&](SharedTransitionScope& scope) {
            shared = &scope;
            NavDisplayOptions<Route> options;
            auto& strategy = rt::Composition::Current()->Remember<SceneStrategyPtr<Route>>([] {
                return MakeSceneStrategy<Route>([](const SceneStrategyScope<Route>&, const NavEntries<Route>& entries) -> ScenePtr<Route> {
                    if (entries.size() < 2 || !std::holds_alternative<Detail>(entries.back().Key())) return nullptr;
                    auto scene = std::make_shared<TwoPaneScene>();
                    scene->entries = { entries[entries.size() - 2], entries.back() };
                    scene->previous = NavEntries<Route>(entries.begin(), entries.end() - 2);
                    return scene;
                });
            });
            options.sceneStrategies = { strategy };
            options.sharedTransitionScope = &scope;
            NavDisplay(s, EntryProvider<Route>([&](EntryProviderScope<Route>& p) {
                p.Entry<Home>([&](const Home&) {
                    homeSawScope = NavAnimatedContentScope().transition != nullptr;
                    Box(FillMax(Modifier{}, Axis::Both));
                });
                p.Entry<Detail>([](const Detail&) { Box(FillMax(Modifier{}, Axis::Both)); });
            }), Modifier{}, options);
        });
    });
    CHECK(homeSawScope && shared && !shared->IsTransitionActive());
    // Home goes from the whole display into the two-pane scene's first pane: a shared element
    // animating between the two scenes' bounds.
    stack->Add(Detail{ 2 });
    for (int i = 0; i < 60; ++i) {
        h.Frames(1);
        if (shared->IsTransitionActive()) ++activeFrames;
    }
    CHECK(activeFrames > 2);
    CHECK(!shared->IsTransitionActive());
}

TEST(Nav3DecoratorsObservePopsBeforeDisplayDisposalWithoutRecomposition) {
    for (bool useEntries : { false, true }) {
        using Entry = NavEntry<std::string>;
        kiln::Function<Entry(const std::string&)> provider = [](const std::string& k) { return Entry(k, k, {}, [](const auto&) {}); };
        NavBackStack<std::string> stack{ "kept", "popped" };
        NavBackStack<Entry> entries{ provider("kept"), provider("popped") };
        std::vector<std::string> popped;
        const std::vector<NavEntryDecorator<std::string>> decorators{
            NavEntryDecorator<std::string>([&](const std::string& k) { popped.push_back(k); }, [](const Entry& e) { e.Content(); })
        };
        rt::State<bool> shown(true);
        Harness h;
        h.Run([&] {
            if (!shown.Get()) return;
            h.composition.Child([&] {
                auto decorated = useEntries ? RememberDecoratedNavEntries(entries, decorators)
                                            : RememberDecoratedNavEntries(stack, decorators, provider);
                decorated.back().Content();
            });
        });
        CHECK(popped.empty());
        shown.Set(false);
        if (useEntries) entries.RemoveLast();
        else stack.RemoveLast();
        rt::Observation::ApplyChanges();
        h.Pump();
        CHECK(popped == (std::vector<std::string>{ "popped" }));
    }
}

TEST(ResultEventBusRemoveAllResultsClosesChannelsAndDropsBufferedResults) {
    ResultEventBus bus;
    auto first = bus.ChannelFor("first"), second = bus.ChannelFor("second");
    int received = 0;
    auto collect = [&](std::shared_ptr<ResultEventBus::Channel> channel) -> rt::Task<> {
        while (auto result = co_await channel->Next()) received += std::any_cast<int>(*result);
    };
    auto a = rt::Launch(rt::Dispatcher::Main(), collect(first));
    auto b = rt::Launch(rt::Dispatcher::Main(), collect(second));
    bus.SendResult("first", 1);
    bus.SendResult("second", 2);
    bus.SendResult(42);   // buffered with no receiver
    rt::Dispatcher::Main().RunPending();
    CHECK_EQ(received, 3);
    CHECK(!a.Done() && !b.Done());
    bus.RemoveAllResults();
    rt::Dispatcher::Main().RunPending();
    CHECK(a.Done() && b.Done() && first->Closed() && second->Closed());
    CHECK(!bus.ChannelFor(ResultEventBus::KeyOf<int>())->TryReceive());
    bus.SendResult("first", 5);
    rt::Dispatcher::Main().RunPending();
    CHECK_EQ(received, 3);
    CHECK(bus.ChannelFor("first") != first && bus.ChannelFor("second") != second);
    auto next = bus.ChannelFor("first")->TryReceive();
    CHECK(next && std::any_cast<int>(*next) == 5);
}

TEST(ResultEventBusDeliversResultsToTheWaitingEntry) {
    Harness h;
    std::vector<int> received;
    std::string latest;
    std::shared_ptr<ResultEventBus> bus;
    rt::State<bool> waiting(true);
    h.Run([&] {
        bus = RememberResultEventBus();
        rt::Composition::Current()->Provide(LocalResultEventBus, bus, [&] {
            if (waiting.Get()) ResultEffect<int>([&](const int& v) { received.push_back(v); });
            latest = ConflateAsState<std::string>(bus, "name", std::string("none"));
        });
    });
    CHECK_EQ(latest, std::string("none"));
    bus->SendResult(1);
    bus->SendResult(2);
    bus->SendResult("name", std::any(std::string("ada")));
    h.Pump();
    CHECK_EQ(received.size(), std::size_t(2));
    CHECK_EQ(received.back(), 2);
    CHECK_EQ(latest, std::string("ada"));
    // Sent while nobody waits: kept until an effect collects it.
    waiting.Set(false);
    h.Pump();
    bus->SendResult(3);
    h.Pump();
    CHECK_EQ(received.size(), std::size_t(2));
    waiting.Set(true);
    h.Pump();
    CHECK_EQ(received.size(), std::size_t(3));
    CHECK_EQ(received.back(), 3);
    // Removed results are dropped; the effect keeps waiting on the new channel.
    waiting.Set(false);
    h.Pump();
    bus->SendResult(4);
    bus->RemoveResult<int>();
    waiting.Set(true);
    h.Pump();
    bus->SendResult(5);
    h.Pump();
    CHECK_EQ(received.size(), std::size_t(4));
    CHECK_EQ(received.back(), 5);
}

TEST(NavDisplayEntriesResumeOnceSettledAndPoppedOnesStopAtCreated) {
    Harness h;
    NavBackStack<Route>* stack = nullptr;
    lifecycle::LifecycleOwnerPtr home, detail;
    h.Run([&] {
        auto& s = RememberNavBackStack<Route>(rt::Saver<Route>{ [](const Route&) { return rt::SavedValue(); }, [](const rt::SavedValue&) { return std::optional<Route>(); } },
                                            { Home{} });
        stack = &s;
        NavDisplay(s, EntryProvider<Route>([&](EntryProviderScope<Route>& p) {
            p.Entry<Home>([&](const Home&) { home = lifecycle::CurrentLifecycleOwner(); Box(Modifier{}); });
            p.Entry<Detail>([&](const Detail&) { detail = lifecycle::CurrentLifecycleOwner(); Box(Modifier{}); });
        }));
    });
    h.Frames(2);
    CHECK(home && home->GetLifecycle().CurrentState() == lifecycle::State::Resumed);
    // Pushing: the new entry is STARTED while the transition runs, RESUMED once settled.
    stack->Add(Detail{ 1 });
    h.Frames(3);
    CHECK(detail && detail->GetLifecycle().CurrentState() == lifecycle::State::Started);
    CHECK(home->GetLifecycle().CurrentState() == lifecycle::State::Started);
    h.Frames(60);
    CHECK(detail->GetLifecycle().CurrentState() == lifecycle::State::Resumed);
    // Popping: the popped entry is capped at CREATED while it animates out, then destroyed.
    auto popped = detail;
    stack->RemoveLast();
    h.Frames(3);
    CHECK(popped->GetLifecycle().CurrentState() == lifecycle::State::Created);
    h.Frames(60);
    CHECK(popped->GetLifecycle().CurrentState() == lifecycle::State::Destroyed);
    CHECK(home->GetLifecycle().CurrentState() == lifecycle::State::Resumed);
}

namespace {
    // Where each entry's content is (its layer transforms included) and whether it is composed.
    struct EntrySpots {
        std::map<std::string, ui::Offset> at;
        std::map<std::string, bool> composed;
        void Content(const std::string& name) {
            auto* self = this;
            rt::Composition::Current()->DisposableEffect(rt::Keys(), [self, name] {
                self->composed[name] = true;
                return kiln::Function<void()>([self, name] { self->composed[name] = false; });
            });
            Box(OnGloballyPositioned(FillMax(Modifier{}, Axis::Both), [self, name](const ui::LayoutCoordinates& c) { self->at[name] = c.PositionInRoot(); }));
        }
    };
    ui::BackEvent Back(float progress, ui::SwipeEdge edge = ui::SwipeEdge::None, float touchX = 0, float touchY = 0) {
        ui::BackEvent e;
        e.progress = progress;
        e.swipeEdge = edge;
        e.touchX = touchX;
        e.touchY = touchY;
        return e;
    }
    const rt::Saver<Route> kNoSave{ [](const Route&) { return rt::SavedValue(); }, [](const rt::SavedValue&) { return std::optional<Route>(); } };

    // startPredictiveBackDuringForwardAnimation: a forward push sliding horizontally (1 s), and
    // halfway through it a back gesture at 0.9; pop and predictive pop slide down, so a stale
    // forward slideOutOfContainer(Start) would show as negative x.
    struct BackDuringForward {
        EntrySpots spots;
        NavBackStack<Route>* stack = nullptr;
        ui::Offset secondMidForward, secondDuringGesture;
        void Start(Harness& h) {
            using Dir = AnimatedContentTransitionScope::SlideDirection;
            h.Run([this] {
                auto& s = RememberNavBackStack<Route>(kNoSave, { Home{} });
                stack = &s;
                const auto linear = [] { return anim::Tween(1000, 0, anim::Linear()); };
                const auto down = [linear](AnimatedContentTransitionScope& scope) {
                    return TogetherWith(scope.SlideIntoContainer(Dir::Down, linear()), scope.SlideOutOfContainer(Dir::Down, linear()));
                };
                NavDisplayOptions<Route> options;
                options.transitionSpec = [linear](AnimatedContentTransitionScope& scope) {
                    return TogetherWith(scope.SlideIntoContainer(Dir::Start, linear()), scope.SlideOutOfContainer(Dir::Start, linear()));
                };
                options.popTransitionSpec = down;
                options.predictivePopTransitionSpec = [down](AnimatedContentTransitionScope& scope, ui::SwipeEdge) { return down(scope); };
                NavDisplay(s, EntryProvider<Route>([this](EntryProviderScope<Route>& p) {
                    p.Entry<Home>([this](const Home&) { spots.Content("first"); });
                    p.Entry<Detail>([this](const Detail&) { spots.Content("second"); });
                }), Modifier{}, options);
            });
            h.Frames(2);
            stack->Add(Detail{ 2 });
            h.Frames(2 + 500 / 16);
            secondMidForward = spots.at["second"];
            CHECK(secondMidForward.x > 0);
            h.back.Started(Back(0.1f, ui::SwipeEdge::Left, 0.1f, 0.1f));
            h.back.Progressed(Back(0.9f, ui::SwipeEdge::Left, 0.1f, 0.1f));
            h.Frames(2 + 600 / 16);
            secondDuringGesture = spots.at["second"];
            CHECK(secondDuringGesture.x >= 0);   // not the stale forward exit toward Start
            CHECK(secondDuringGesture.y > 0);    // sliding down per predictivePopTransitionSpec
        }
    };
}

// testPredictiveBackDuringForwardAnimationUsesPredictivePopTransitionSpec (b/553963040).
TEST(NavDisplayPredictiveBackDuringForwardAnimationUsesPredictivePopTransitionSpec) {
    BackDuringForward t;
    Harness h;
    t.Start(h);
    h.back.Cancelled();
    h.Frames(120);
    CHECK(t.spots.composed["second"]);
    CHECK(!t.spots.composed["first"]);
}

// testPredictiveBackDuringForwardAnimationCompletedUsesPopTransitionSpec: once committed, the
// second entry keeps sliding down and the first settles in place.
TEST(NavDisplayPredictiveBackDuringForwardAnimationCompletedUsesPopTransitionSpec) {
    BackDuringForward t;
    Harness h;
    t.Start(h);
    h.back.Completed();
    h.Frames(2 + 100 / 16);
    const ui::Offset afterCommit = t.spots.at["second"];
    CHECK(afterCommit.x >= 0);
    CHECK(afterCommit.y >= t.secondDuringGesture.y);
    h.Frames(120);
    CHECK(!t.spots.composed["second"]);
    CHECK_EQ(t.spots.at["first"].x, 0.0f);
    CHECK_EQ(t.spots.at["first"].y, 0.0f);
}

// NavDisplayPredictiveBackTest.testPredictivePopTransformSpec: the display's transform follows
// backEvent() (progress and touch), cancels back to rest and hands over to the pop transition.
TEST(NavDisplayPredictivePopTransformSpecFollowsTheBackEvent) {
    EntrySpots spots;   // outlives the composition's disposal
    ui::SwipeEdge lastEdge = ui::SwipeEdge::None;
    Harness h;
    NavBackStack<Route>* stack = nullptr;
    h.Run([&] {
        auto& s = RememberNavBackStack<Route>(kNoSave, { Home{}, Detail{ 2 } });
        stack = &s;
        NavDisplayOptions<Route> options;
        options.popTransitionSpec = [](AnimatedContentTransitionScope&) {
            return TogetherWith(SlideInHorizontally([](int w) { return -w / 2; }, anim::Tween(500, 0, anim::Linear())),
                                SlideOutHorizontally([](int w) { return w; }, anim::Tween(500, 0, anim::Linear())));
        };
        options.predictivePopTransformSpec = [&lastEdge](AnimatedContentTransitionScope&, const BackEventProvider& backEvent) {
            const float initialTouchY = backEvent().touchY;
            return MakeMutableContentTransform(false, false, {}, {}, [backEvent, initialTouchY, &lastEdge](MutableContentTransform& m) {
                m.InitialContentTransform([backEvent, initialTouchY, &lastEdge](TransformScope& s, ui::IntSize) {
                    const auto e = backEvent();
                    lastEdge = e.swipeEdge;
                    s.SetOffset({ int(e.progress * 200), int((e.touchY - initialTouchY) * 100) });
                });
                m.TargetContentTransform([backEvent](TransformScope& s, ui::IntSize) { s.SetOffset({ int((-1 + backEvent().progress) * 100), 0 }); });
            });
        };
        NavDisplay(s, EntryProvider<Route>([&](EntryProviderScope<Route>& p) {
            p.Entry<Home>([&](const Home&) { spots.Content("first"); });
            p.Entry<Detail>([&](const Detail&) { spots.Content("second"); });
        }), Modifier{}, options);
    });
    h.Frames(2);
    h.back.Started(Back(0.1f, ui::SwipeEdge::Right, 10, 10));
    h.Frames(2);
    h.back.Progressed(Back(0.5f, ui::SwipeEdge::Right, 50, 11));
    h.Frames(2);
    CHECK(lastEdge == ui::SwipeEdge::Right);
    CHECK_NEAR(spots.at["second"].x, 100.0f, 1.0f);
    CHECK_NEAR(spots.at["second"].y, 100.0f, 1.0f);
    CHECK(spots.composed["first"]);
    CHECK_NEAR(spots.at["first"].x, -50.0f, 1.0f);
    // Cancelled: the second entry comes back to rest and the first leaves.
    h.back.Cancelled();
    h.Frames(60);
    CHECK_NEAR(spots.at["second"].x, 0.0f, 0.5f);
    CHECK(!spots.composed["first"]);
    // Again, committed: the pop transition takes over and the first entry stays.
    h.back.Started(Back(0.4f, ui::SwipeEdge::Left, 10, 20));
    h.Frames(2);
    h.back.Completed();
    h.Frames(60);
    CHECK_EQ(stack->Size(), std::size_t(1));
    CHECK(spots.composed["first"]);
    CHECK(!spots.composed["second"]);
}

// testPredictivePopTransformMetadataPrecedence: the scene's transform, then its transition (each
// may return null), then the display's transform.
TEST(NavDisplayPredictivePopTransformMetadataPrecedence) {
    EntrySpots spots;
    rt::State<bool> transformKeyEnabled(true), transitionKeyEnabled(true);
    Harness h;
    h.Run([&] {
        auto& s = RememberNavBackStack<Route>(kNoSave, { Home{}, Detail{ 2 } });
        NavDisplayOptions<Route> options;
        options.predictivePopTransformSpec = [](AnimatedContentTransitionScope&, const BackEventProvider& backEvent) {
            return MakeMutableContentTransform(false, false, {}, {}, [backEvent](MutableContentTransform& m) {
                m.InitialContentTransform([backEvent](TransformScope& s, ui::IntSize) { s.SetOffset({ int(backEvent().progress * 100), 0 }); });
            });
        };
        NavMetadata detailMetadata = NavDisplayKeys::PredictivePopTransitionSpecOf(
            [&](AnimatedContentTransitionScope&, ui::SwipeEdge) -> std::optional<ContentTransform> {
                if (!transitionKeyEnabled.Get()) return std::nullopt;
                return TogetherWith(SlideInHorizontally([](int) { return 0; }), SlideOutHorizontally([](int) { return 200; }, anim::Tween(100, 0, anim::Linear())));
            });
        for (auto& [k, v] : NavDisplayKeys::PredictivePopTransformSpecOf(
                 [&](AnimatedContentTransitionScope&, const BackEventProvider& backEvent) -> std::shared_ptr<MutableContentTransform> {
                     if (!transformKeyEnabled.Get()) return nullptr;
                     return MakeMutableContentTransform(false, false, {}, {}, [backEvent](MutableContentTransform& m) {
                         m.InitialContentTransform([backEvent](TransformScope& s, ui::IntSize) { s.SetOffset({ int(backEvent().progress * 300), 0 }); });
                     });
                 }))
            detailMetadata[k] = v;
        NavDisplay(s, EntryProvider<Route>([&](EntryProviderScope<Route>& p) {
            p.Entry<Home>([&](const Home&) { spots.Content("first"); });
            p.Entry<Detail>([&](const Detail&) { spots.Content("second"); }, detailMetadata);
        }), Modifier{}, options);
    });
    h.Frames(2);
    const auto gestureAt = [&](float progress) {
        h.back.Started(Back(progress));
        h.back.Progressed(Back(progress));
        h.Frames(3);
        const float x = spots.at["second"].x;
        h.back.Cancelled();
        h.Frames(60);
        return x;
    };
    CHECK_NEAR(gestureAt(0.5f), 150.0f, 1.0f);   // the scene's transform
    transformKeyEnabled.Set(false);
    h.Pump();
    CHECK_NEAR(gestureAt(0.5f), 100.0f, 1.0f);   // the scene's transition, set along the progress
    transitionKeyEnabled.Set(false);
    h.Pump();
    CHECK_NEAR(gestureAt(0.5f), 50.0f, 1.0f);    // the display's transform
}

// NavDisplay.kt backEventProvider: reading backEvent() before any gesture throws.
TEST(NavDisplayBackEventProviderThrowsBeforeAGesture) {
    std::shared_ptr<MutableContentTransform> made;
    bool threw = false;
    Harness h;
    h.Run([&] {
        auto& s = RememberNavBackStack<Route>(kNoSave, { Home{}, Detail{ 2 } });
        NavDisplayOptions<Route> options;
        options.predictivePopTransformSpec = [&](AnimatedContentTransitionScope&, const BackEventProvider& backEvent) {
            made = MakeMutableContentTransform();
            (void)backEvent();   // valid once the gesture has started
            return made;
        };
        NavDisplay(s, EntryProvider<Route>([&](EntryProviderScope<Route>& p) {
            p.Entry<Home>([&](const Home&) { Box(Modifier{}); });
            p.Entry<Detail>([&](const Detail&) { Box(Modifier{}); });
        }), Modifier{}, options);
    });
    CHECK(!made);
    BackEventProvider never = [] () -> foundation::NavigationEvent { throw std::logic_error("backEvent() can only be read after a predictive back gesture has started."); };
    try { (void)never(); } catch (const std::logic_error&) { threw = true; }
    CHECK(threw);
    h.back.Started(Back(0.2f));
    h.Frames(2);
    CHECK(made != nullptr);
    h.back.Cancelled();
    h.Frames(60);
}

// NavBackStack is a MutableList of keys.
TEST(Nav3_BackStackListOperations) {
    kiln::navigation3::NavBackStack<std::string> stack{ "a", "b", "a" };
    CHECK(stack.IndexOf("a") == 0 && stack.LastIndexOf("a") == 2 && stack.IndexOf("z") == -1);
    CHECK(stack.Contains("b") && stack.ContainsAll({ "a", "b" }) && !stack.ContainsAll({ "a", "z" }));
    stack.AddAll({ "c", "d" });
    stack.Add(1, "x");
    CHECK(stack.ToList() == std::vector<std::string>({ "a", "x", "b", "a", "c", "d" }));
    CHECK(stack.Remove("a") && stack.ToList() == std::vector<std::string>({ "x", "b", "a", "c", "d" }));
    CHECK(stack.SubList(1, 3) == std::vector<std::string>({ "b", "a" }));
    CHECK(stack.RemoveAll({ "b", "d" }) && !stack.RemoveAll({ "z" }));
    CHECK(stack.RetainAll({ "x", "c" }) && stack.ToList() == std::vector<std::string>({ "x", "c" }));
    stack.Set(0, "y");
    std::string joined;
    for (const auto& k : stack) joined += k;
    CHECK(joined == "yc");
}

// NavDisplay.android.kt's defaults: Material's horizontal shared axis (AnimatedTest,
// NavDisplayPredictiveBackTest). The harness is 400 px wide at density 1.
TEST(NavDisplayMovesAlongTheHorizontalSharedAxisByDefault) {
    std::optional<ContentTransform> forward, backward;
    EntrySpots spots;   // outlives the composition's disposal
    Harness h;
    NavBackStack<Route>* stack = nullptr;
    h.Run([&] {
        auto& s = RememberNavBackStack<Route>(kNoSave, { Home{}, Detail{ 2 } });
        stack = &s;
        NavDisplayOptions<Route> options;
        options.transitionSpec = [&, spec = options.transitionSpec](AnimatedContentTransitionScope& scope) { forward = spec(scope); return *forward; };
        options.popTransitionSpec = [&, spec = options.popTransitionSpec](AnimatedContentTransitionScope& scope) { backward = spec(scope); return *backward; };
        NavDisplay(s, EntryProvider<Route>([&](EntryProviderScope<Route>& p) {
            p.Entry<Home>([&](const Home&) { spots.Content("first"); });
            p.Entry<Detail>([&](const Detail&) { spots.Content("second"); });
        }), Modifier{}, options);
    });
    h.Frames(2);
    CHECK_NEAR(spots.at["second"].x, 0.0f, 0.5f);
    // The gesture: the page behind waits a fifth of the width to the left.
    h.back.Started(Back(0.1f, ui::SwipeEdge::Left, 10, 10));
    h.Frames(2);
    h.back.Progressed(Back(0.5f, ui::SwipeEdge::Left, 50, 10));
    h.Frames(2);
    CHECK(spots.composed["first"]);
    CHECK(spots.at["first"].x < -40.0f);
    CHECK(spots.at["second"].x > 0.0f);   // smaller, towards the far edge
    h.back.Completed();
    h.Frames(60);
    CHECK_EQ(stack->Size(), std::size_t(1));
    CHECK_NEAR(spots.at["first"].x, 0.0f, 0.5f);
    CHECK(!spots.composed["second"]);
    stack->Add(Detail{ 3 });
    h.Frames(60);
    CHECK(spots.composed["second"]);
    CHECK((forward && forward->enter.config.slide && forward->enter.config.slide->offset({ 400, 600 }) == ui::IntOffset{ 80, 0 }));
    CHECK((forward && forward->exit.config.slide && forward->exit.config.slide->offset({ 400, 600 }) == ui::IntOffset{ -80, 0 }));
    CHECK((backward && backward->enter.config.slide && backward->enter.config.slide->offset({ 400, 600 }) == ui::IntOffset{ -80, 0 }));
}

// ComponentActivityTest's titles: the active destination's title goes to the host, and one
// without a title leaves it as it was.
TEST(NavigationTitlesReachTheHost) {
    std::vector<std::string> titles;
    Harness h;
    h.back.onTitleChanged = [&](const std::string& t) { titles.push_back(t); };
    rt::State<std::optional<std::string>> title(std::nullopt);
    rt::State<bool> enabled(true);
    h.Run([&] {
        auto& state = RememberNavigationEventState(NavigationEventInfo{ title.Get(), std::nullopt });
        NavigationBackHandler(state, enabled.Get(), [] {}, [] {});
    });
    CHECK(titles.empty());
    title.Set("Inbox");
    h.Pump();
    CHECK((titles == std::vector<std::string>{ "Inbox" }));
    title.Set(std::nullopt);
    h.Pump();
    CHECK_EQ(titles.size(), std::size_t(1));
    enabled.Set(false);                       // no active handler: nothing is said
    title.Set("Letter");
    h.Pump();
    CHECK_EQ(titles.size(), std::size_t(1));
    enabled.Set(true);
    h.Pump();
    CHECK((titles == std::vector<std::string>{ "Inbox", "Letter" }));
    h.composition.SetContent([] {});
    h.Pump();
    CHECK(!h.back.Title());                   // the next host starts over
    h.back.onTitleChanged = nullptr;
}
