#include "Check.h"
#include <kiln/Function.h>

#include "kiln/foundation/Snapping.h"
#include "kiln/foundation/BringIntoView.h"
#include "kiln/foundation/Focus.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Lazy.h"
#include "kiln/foundation/LazyLayout.h"
#include "kiln/foundation/Pager.h"
#include "kiln/runtime/Saveable.h"
#include "kiln/runtime/SnapshotFlow.h"
#include "kiln/ui/PrefetchScheduler.h"
#include <set>
#include <chrono>
#include <climits>
#include <cstdio>
#include <map>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::ui;

namespace {
    struct Harness {
        Owner owner;
        rt::Composition composition{ owner.Root(), rt::Dispatcher::Main() };
        Harness() { owner.SetDensity({ 1, 1 }); }
        void Run(kiln::Function<void()> content) { composition.SetContent(std::move(content)); Pump(); }
        int rootW = 100, rootH = 100;
        void Pump() { rt::Composition::RecomposeAll(); owner.MeasureAndLayout({ rootW, rootH }); }
        std::int64_t frameNs = 0;
        void Frames(int n) { for (int i = 0; i < n; ++i) { frameNs += 16'000'000; rt::Dispatcher::Main().RunFrame(frameNs); Pump(); } }
        void Touch(PointerEventType type, float x, float y, bool down, std::int64_t t) {
            RawPointerEvent e;
            e.type = type;
            e.uptimeMillis = t;
            e.pointers.push_back({ 1, { x, y }, down, PointerType::Touch, {} });
            owner.ProcessPointer(e);
            rt::Dispatcher::Main().RunPending();
            Pump();
        }
    };
}

TEST(LazyColumnComposesOnlyVisibleItems) {
    Harness h;
    LazyListState state;
    int composed = 0;
    h.Run([&] {
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
            s.Items(1000, [&](int) { ++composed; Box(SizeMod(Modifier{}, Dp(100), Dp(30))); });
        });
    });
    // 100 px viewport, 30 px items: 4 items (0..3) cover it.
    CHECK(composed >= 4 && composed <= 6);
    CHECK_EQ(state.FirstVisibleItemIndex(), 0);
    composed = 0;
    const float consumed = state.ConsumeScrollDelta(95);
    CHECK_EQ(consumed, 95.0f);
    h.Pump();
    CHECK_EQ(state.FirstVisibleItemIndex(), 3);        // 95 = 3 * 30 + 5
    CHECK_EQ(state.FirstVisibleItemScrollOffset(), 5);
    CHECK(composed < 10);
}

TEST(LazyColumnStopsAtBothEnds) {
    Harness h;
    LazyListState state;
    h.Run([&] {
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
            s.Items(5, [&](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(30))); });
        });
    });
    // 150 content, 100 viewport: at most 50 forward.
    CHECK_EQ(state.ConsumeScrollDelta(80), 50.0f);
    CHECK(!state.CanScrollForward());
    CHECK_EQ(state.ConsumeScrollDelta(-200), -50.0f);
    CHECK_EQ(state.FirstVisibleItemIndex(), 0);
    CHECK_EQ(state.FirstVisibleItemScrollOffset(), 0);
}

TEST(LazyColumnKeepsPositionByKey) {
    Harness h;
    LazyListState state;
    rt::State<std::vector<int>> data(std::vector<int>{ 10, 11, 12, 13, 14, 15, 16, 17 });
    h.Run([&] {
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
            const auto& d = data.Get();
            s.Items(int(d.size()), [&](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(30))); },
                    [&d](int i) { return rt::Key(d[i]); });
        });
    });
    state.ConsumeScrollDelta(65);            // first visible: index 2 (key 12), offset 5
    h.Pump();
    CHECK_EQ(state.FirstVisibleItemIndex(), 2);
    data.Set({ 1, 2, 10, 11, 12, 13, 14, 15, 16, 17 });   // two items inserted at the top
    h.Pump();
    CHECK_EQ(state.FirstVisibleItemIndex(), 4);  // still key 12
    CHECK_EQ(state.FirstVisibleItemScrollOffset(), 5);
}

TEST(LazyListPositionAcrossEmptyLayouts) {
    // LazyListScrollPosition.updateFromMeasureResult: an empty first layout keeps the initial
    // position; once items have been shown, an empty layout starts over at the top and forgets
    // the first item's key.
    Harness h;
    LazyListState state(5, 4);
    rt::State<std::vector<int>> data(std::vector<int>{});
    h.Run([&] {
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
            const auto& d = data.Get();
            s.Items(int(d.size()), [&](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(30))); },
                    [&d](int i) { return rt::Key(d[i]); });
        });
    });
    CHECK_EQ(state.FirstVisibleItemIndex(), 5);
    std::vector<int> items(20);
    for (int i = 0; i < 20; ++i) items[std::size_t(i)] = 100 + i;
    data.Set(items);
    h.Pump();
    CHECK_EQ(state.FirstVisibleItemIndex(), 5);
    CHECK_EQ(state.FirstVisibleItemScrollOffset(), 4);
    data.Set({});
    h.Pump();
    CHECK_EQ(state.FirstVisibleItemIndex(), 0);
    CHECK_EQ(state.FirstVisibleItemScrollOffset(), 0);
    // The old first item (key 105) is back at index 7: not followed, the list stays at the top.
    std::vector<int> shifted{ 1, 2 };
    shifted.insert(shifted.end(), items.begin(), items.end());
    data.Set(shifted);
    h.Pump();
    CHECK_EQ(state.FirstVisibleItemIndex(), 0);
}

TEST(LazyLayoutInfoAndAnimateScrollToItem) {
    Harness h;
    LazyListState state;
    h.Run([&] {
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [](LazyListScope& s) {
            s.Items(1000, [](int i) { Box(SizeMod(Modifier{}, Dp(100), Dp(20)), Alignment::TopStart(), false, {}); },
                    [](int i) { return rt::Key(i + 5000); });
        });
    });
    const auto& info = state.LayoutInfo();
    CHECK_EQ(info.totalItemsCount, 1000);
    CHECK_EQ(int(info.visibleItemsInfo.size()), 5);   // 100 px viewport, 20 px items
    CHECK_EQ(info.visibleItemsInfo[1].offset, 20);
    CHECK_EQ(info.visibleItemsInfo[1].size, 20);
    CHECK(info.visibleItemsInfo[1].key == rt::Key(5001));
    // A visible target: one seek.
    rt::Job job = rt::Launch(rt::Dispatcher::Main(), state.AnimateScrollToItem(3));
    CHECK(state.IsScrollInProgress());
    h.Frames(120);
    CHECK_EQ(state.FirstVisibleItemIndex(), 3);
    CHECK_EQ(state.FirstVisibleItemScrollOffset(), 0);
    CHECK(!state.IsScrollInProgress());
    // Far away: teleports and lands exactly, with an offset.
    job = rt::Launch(rt::Dispatcher::Main(), state.AnimateScrollToItem(700, 7));
    h.Frames(400);
    CHECK_EQ(state.FirstVisibleItemIndex(), 700);
    CHECK_EQ(state.FirstVisibleItemScrollOffset(), 7);
    // Backward.
    job = rt::Launch(rt::Dispatcher::Main(), state.AnimateScrollToItem(10));
    h.Frames(400);
    CHECK_EQ(state.FirstVisibleItemIndex(), 10);
    // Near the end the list stops at its last position.
    job = rt::Launch(rt::Dispatcher::Main(), state.AnimateScrollToItem(999));
    h.Frames(400);
    CHECK_EQ(state.FirstVisibleItemIndex(), 995);
    CHECK(!state.IsScrollInProgress());
}

TEST(PressStopsAProgrammaticScroll) {
    Harness h;
    LazyListState state;
    h.Run([&] {
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [](LazyListScope& s) {
            s.Items(1000, [](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(20)), Alignment::TopStart(), false, {}); });
        });
    });
    rt::Job job = rt::Launch(rt::Dispatcher::Main(), state.AnimateScrollToItem(500));
    h.Frames(3);
    CHECK(state.IsScrollInProgress());
    h.Touch(PointerEventType::Press, 50, 50, true, 0);
    const int at = state.FirstVisibleItemIndex();
    h.Frames(30);
    CHECK_EQ(state.FirstVisibleItemIndex(), at);
    CHECK(state.IsScrollInProgress());   // the press interrupts the animation and starts a drag
    h.Touch(PointerEventType::Release, 50, 50, false, 10);
    CHECK(!state.IsScrollInProgress());
}

TEST(StickyHeadersPinAndArePushedByTheNext) {
    Harness h;
    LazyListState state;
    std::vector<int> headerIndices;
    h.Run([&] {
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
            for (int section = 0; section < 10; ++section) {
                s.StickyHeader([&](int index) {
                    headerIndices.push_back(index);
                    Box(SizeMod(Modifier{}, Dp(100), Dp(20)));
                });
                s.Items(4, [](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(20))); });
            }
        });
    });
    auto offsetOf = [&](int index) {
        for (const auto& it : state.LayoutInfo().visibleItemsInfo) if (it.index == index) return it.offset;
        return -9999;
    };
    CHECK_EQ(offsetOf(0), 0);
    CHECK_EQ(offsetOf(5), -9999);     // section 1's header starts at the viewport end: not composed
    state.ConsumeScrollDelta(30);
    h.Pump();
    CHECK_EQ(state.FirstVisibleItemIndex(), 1);
    CHECK_EQ(offsetOf(0), 0);         // pinned
    CHECK_EQ(offsetOf(1), -10);
    state.ConsumeScrollDelta(60);     // section 1's header at 10: pushes header 0 up
    h.Pump();
    CHECK_EQ(offsetOf(5), 10);
    CHECK_EQ(offsetOf(0), -10);
    state.ConsumeScrollDelta(40);     // header 5 now pinned, header 0 gone
    h.Pump();
    CHECK_EQ(offsetOf(5), 0);
    CHECK_EQ(offsetOf(0), -9999);
    bool sawFive = false;
    for (int i : headerIndices) { CHECK(i % 5 == 0); if (i == 5) sawFive = true; }
    CHECK(sawFive);
}

TEST(ItemSaveableStateSurvivesScrollingAwayAndRecreation) {
    std::vector<std::uint8_t> saved;
    // One content function for both "activities" so the composite keys match.
    auto run = [](Harness& h, rt::SaveableStateRegistry& registry, LazyListState& state, std::map<int, rt::State<int>*>& counters) {
        h.Run([&] { rt::Composition::Current()->Provide(rt::LocalSaveableStateRegistry, &registry, [&] {
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
            s.Items(100, [&](int i) {
                counters[i] = &rt::RememberSaveableState(0);
                Box(SizeMod(Modifier{}, Dp(100), Dp(20)));
            }, [](int i) { return rt::Key(i + 1); });
        });
        }); });
    };
    {
        rt::SaveableStateRegistry registry;   // outlives the composition, which unregisters from it
        LazyListState state;
        Harness h;
        std::map<int, rt::State<int>*> counters;
        run(h, registry, state, counters);
        counters[1]->Set(11);
        state.ScrollToItem(50);
        h.Pump();
        counters.erase(1);
        state.ScrollToItem(0);
        h.Pump();
        CHECK(counters.count(1) == 1);
        CHECK_EQ(counters[1]->Peek(), 11);      // came back with its value
        counters[2]->Set(22);
        state.ScrollToItem(50);                 // items 1 and 2 off-screen when saving
        h.Pump();
        saved = rt::SaveableStateRegistry::Serialize(registry.PerformSave());
    }
    rt::SaveableStateRegistry registry(rt::SaveableStateRegistry::Deserialize(saved));
    LazyListState state;
    Harness h;
    std::map<int, rt::State<int>*> counters;
    run(h, registry, state, counters);
    CHECK_EQ(counters[1]->Peek(), 11);
    CHECK_EQ(counters[2]->Peek(), 22);
    CHECK_EQ(counters[3]->Peek(), 0);
}

TEST(GridCellSizesSplitLikeCompose) {
    Density d{ 1, 1 };
    CHECK(GridCells::Fixed(3).CellSizes(d, 100, 0) == (std::vector<int>{ 34, 33, 33 }));
    CHECK(GridCells::Fixed(3).CellSizes(d, 100, 5) == (std::vector<int>{ 30, 30, 30 }));
    CHECK_EQ(int(GridCells::Adaptive(Dp(30)).CellSizes(d, 100, 0).size()), 3);
    CHECK_EQ(int(GridCells::Adaptive(Dp(200)).CellSizes(d, 100, 0).size()), 1);
    CHECK(GridCells::FixedSize(Dp(40)).CellSizes(d, 100, 10) == (std::vector<int>{ 40, 40 }));
}

TEST(LazyVerticalGridPlacesCellsInLinesWithSpans) {
    Harness h;
    LazyGridState state;
    h.Run([&] {
        LazyGridOptions o;
        o.crossAxisArrangement = Arrangement::SpacedBy(Dp(5));
        o.mainAxisArrangement = Arrangement::SpacedBy(Dp(2));
        LazyVerticalGrid(FillMax(Modifier{}, Axis::Both), GridCells::Fixed(3), state, [](LazyGridScope& s) {
            s.StickyHeader([](int) { Box(SizeMod(Modifier{}, Dp(10), Dp(10))); });   // index 0, full line
            s.Items(100, [](int) { Box(Height(Modifier{}, Dp(20))); }, {},
                    [](const GridItemSpanScope& sc, int i) { return i == 1 ? 3 : i == 4 ? sc.maxLineSpan : 1; });
        }, o);
    });
    const auto& info = state.LayoutInfo();
    auto item = [&](int index) -> const LazyGridItemInfo* {
        for (const auto& it : info.visibleItemsInfo) if (it.index == index) return &it;
        return nullptr;
    };
    // Header line 0 (10 tall, full width), then items: [1 2 _] -> 2's span 3 wraps: [1][2 full]...
    CHECK_EQ(item(0)->size.width, 100);
    CHECK_EQ(item(0)->row, 0);
    CHECK_EQ(item(1)->row, 1);          // local 0: span 1
    CHECK_EQ(item(1)->size.width, 30);
    CHECK_EQ(item(2)->row, 2);          // local 1: span 3, does not fit after one cell
    CHECK_EQ(item(2)->size.width, 100);
    CHECK_EQ(item(3)->row, 3);
    CHECK_EQ(item(4)->offset.x, 35);    // second slot: 30 + 5 spacing
    CHECK_EQ(item(4)->row, 3);
    CHECK_EQ(item(5)->row, 4);          // local 4: full line
    CHECK_EQ(item(1)->offset.y, 12);    // header 10 + spacing 2
    CHECK_EQ(item(3)->offset.y, 12 + 22 + 22);
    // Scrolling moves whole lines; the first visible index is the first item of a line.
    state.ConsumeScrollDelta(60);
    h.Pump();
    CHECK_EQ(state.FirstVisibleItemIndex(), 3);
    CHECK_EQ(item(0)->offset.y, 0);     // header pinned
    // Animated scroll to a far item lands on its line.
    rt::Job job = rt::Launch(rt::Dispatcher::Main(), state.AnimateScrollToItem(60));
    h.Frames(300);
    CHECK(state.FirstVisibleItemIndex() <= 60);
    const auto* far = item(60);
    CHECK(far != nullptr);
    if (far) CHECK_EQ(far->offset.y, 0);
}

TEST(LazyHorizontalGridAdaptiveRows) {
    Harness h;
    LazyGridState state;
    h.Run([&] {
        LazyHorizontalGrid(FillMax(Modifier{}, Axis::Both), GridCells::Adaptive(Dp(45)), state, [](LazyGridScope& s) {
            s.Items(50, [](int) { Box(Width(Modifier{}, Dp(30))); });
        });
    });
    const auto& info = state.LayoutInfo();
    CHECK_EQ(info.visibleItemsInfo[0].size.height, 50);   // two rows of 50
    CHECK_EQ(info.visibleItemsInfo[1].offset.y, 50);
    CHECK_EQ(info.visibleItemsInfo[1].column, 0);
    CHECK_EQ(info.visibleItemsInfo[2].offset.x, 30);
    CHECK_EQ(int(info.visibleItemsInfo.size()), 8);       // 4 columns of 30 cover 100
}

TEST(LazyArrangementForShortContentAndReverseLayout) {
    Harness h;
    LazyListState centered, reversed, longReversed;
    std::vector<LayoutNode*> nodes(3, nullptr);
    h.Run([&] {
        Row(FillMax(Modifier{}, Axis::Both), Arrangement::Start(), AlignmentV::Top(), [&] {
            LazyListOptions c;
            c.arrangement = Arrangement::Center();
            LazyColumn(Width(FillMax(Modifier{}, Axis::Vertical), Dp(30)), centered, [](LazyListScope& s) {
                s.Items(3, [](int) { Box(SizeMod(Modifier{}, Dp(30), Dp(20))); });
            }, c);
            LazyListOptions r;
            r.reverseLayout = true;
            r.arrangement = Arrangement::Bottom();
            LazyColumn(Width(FillMax(Modifier{}, Axis::Vertical), Dp(30)), reversed, [](LazyListScope& s) {
                s.Items(3, [](int) { Box(SizeMod(Modifier{}, Dp(30), Dp(20))); });
            }, r);
            LazyListOptions lr;
            lr.reverseLayout = true;
            LazyColumn(Width(FillMax(Modifier{}, Axis::Vertical), Dp(30)), longReversed, [](LazyListScope& s) {
                s.Items(50, [](int) { Box(SizeMod(Modifier{}, Dp(30), Dp(20))); });
            }, lr);
        });
    });
    // Centered: 60 px of items in 100: 20, 40, 60.
    CHECK_EQ(centered.LayoutInfo().visibleItemsInfo[0].offset, 20);
    CHECK_EQ(centered.LayoutInfo().visibleItemsInfo[2].offset, 60);
    // Reverse + Bottom: item 0 at the bottom, offsets along the reversed axis from 0.
    CHECK_EQ(reversed.LayoutInfo().visibleItemsInfo[0].offset, 0);
    CHECK_EQ(reversed.LayoutInfo().visibleItemsInfo[2].offset, 40);
    // A long reversed list scrolls towards higher indices with a positive delta, as usual.
    longReversed.ConsumeScrollDelta(30);
    h.Pump();
    CHECK_EQ(longReversed.FirstVisibleItemIndex(), 1);
    CHECK_EQ(longReversed.FirstVisibleItemScrollOffset(), 10);
}

namespace { rt::Task<> ScrollBy2000(LazyListState* s) { co_await AnimateScrollBy(*s, 2000); } }

TEST(RequestScrollToItemCancelsAnInterruptibleScroll) {
    Harness h;
    LazyListState state;
    h.Run([&] {
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [](LazyListScope& s) {
            s.Items(500, [](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(20))); });
        });
    });
    rt::Job job = rt::Launch(rt::Dispatcher::Main(), ScrollBy2000(&state));
    h.Frames(2);
    CHECK(state.IsScrollInProgress());
    state.RequestScrollToItem(200);
    CHECK(!state.IsScrollInProgress());
    h.Frames(10);
    CHECK_EQ(state.FirstVisibleItemIndex(), 200);
    CHECK_EQ(state.FirstVisibleItemScrollOffset(), 0);
}

namespace {
    struct NodeSink { std::map<int, LayoutNode*>* map; int key; bool operator==(const NodeSink&) const = default; };
    struct NodeSinkNode final : ModifierNode {
        NodeSink params;
        explicit NodeSinkNode(NodeSink p) : params(p) {}
        void OnParamsChanged() { (*params.map)[params.key] = Owner(); }
        void OnAttach() override { (*params.map)[params.key] = Owner(); }
        void OnDetach() override { params.map->erase(params.key); }
    };
    Modifier Sink(Modifier m, std::map<int, LayoutNode*>& map, int key) { return m.With<NodeSinkNode>(NodeSink{ &map, key }); }
}

// LazyListMovableContentTest: moving a list under another Box preserves its scrolled items.
TEST(LazyListMovableContentKeepsScrollPosition) {
    constexpr int listTag = -1, parentTag = -2;
    std::map<int, LayoutNode*> nodes;
    rt::State<bool> direct(true);
    LazyListState* listState = nullptr;
    Harness h;
    h.Run([&] {
        auto& state = RememberLazyListState();
        listState = &state;
        const auto& movable = rt::Composition::Current()->Remember<rt::MovableContent<>>([&] {
            return rt::MovableContent<>([&, state = &state] {
                LazyColumn(Sink(SizeMod(Modifier{}, Dp(100), Dp(100)), nodes, listTag), *state, [&](LazyListScope& s) {
                    s.Items(21, [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(50), Dp(50)), nodes, i)); },
                            [](int i) { return rt::Key(1000 + i); });
                });
            });
        });
        Box({}, Alignment::TopStart(), false, [&, movable] {
            if (direct.Get()) movable();
            else Box(Sink(SizeMod(Modifier{}, Dp(100), Dp(100)), nodes, parentTag), Alignment::TopStart(), false, movable);
        });
    });
    listState->ScrollToItem(20);
    h.Pump();
    CHECK(nodes.contains(20) && nodes.at(20)->IsPlaced());
    if (!nodes.contains(20) || !nodes.contains(listTag)) return;
    const auto position = nodes.at(20)->PositionInRoot();
    const auto listToken = nodes.at(listTag)->AliveToken();
    const int index = listState->FirstVisibleItemIndex();
    const int offset = listState->FirstVisibleItemScrollOffset();

    direct.Set(false);
    h.Pump();
    CHECK(nodes.contains(parentTag) && nodes.at(parentTag)->IsPlaced());
    CHECK(nodes.contains(listTag) && nodes.at(listTag)->IsPlaced() && !listToken.expired());
    CHECK(nodes.contains(20) && nodes.at(20)->IsPlaced());
    if (nodes.contains(parentTag) && nodes.contains(listTag)) CHECK_EQ(nodes.at(listTag)->Parent(), nodes.at(parentTag));
    if (nodes.contains(20)) CHECK_EQ(nodes.at(20)->PositionInRoot(), position);
    CHECK_EQ(listState->FirstVisibleItemIndex(), index);
    CHECK_EQ(listState->FirstVisibleItemScrollOffset(), offset);
}

// LazyListMovableContentTest: the last item in one list becomes the first item in another.
TEST(LazyListMovableContentMovesAcrossLists) {
    std::map<int, LayoutNode*> nodes;
    rt::State<bool> inFirstList(true);
    LazyListState first, second;
    Harness h;
    h.rootH = 200;
    const auto movable = rt::MovableContent<>([&] { Box(Sink(SizeMod(Modifier{}, Dp(100), Dp(100)), nodes, 0)); });
    h.Run([&] {
        const bool inFirst = inFirstList.Get();
        const auto listSize = SizeMod(Modifier{}, Dp(100), Dp(100));
        const auto item = [](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(100))); };
        const auto key = [](int i) { return rt::Key(1000 + i); };
        Column({}, [&, inFirst, listSize, item, key] {
            LazyColumn(listSize, first, [&, inFirst, item, key](LazyListScope& s) {
                s.Items(21, item, key);
                if (inFirst) s.Item(movable);
            });
            LazyColumn(listSize, second, [&, inFirst, item, key](LazyListScope& s) {
                if (!inFirst) s.Item(movable);
                s.Items(21, item, key);
            });
        });
    });
    first.ScrollToItem(21);
    h.Pump();
    CHECK(nodes.contains(0) && nodes.at(0)->IsPlaced());
    if (!nodes.contains(0)) return;
    CHECK_EQ(nodes.at(0)->PositionInRoot().y, 0.0f);

    inFirstList.Set(false);
    h.Pump();
    second.ScrollToItem(0);
    h.Pump();
    CHECK(nodes.contains(0) && nodes.at(0)->IsPlaced());
    if (nodes.contains(0)) CHECK_EQ(nodes.at(0)->PositionInRoot().y, 100.0f);
}

TEST(AnimateItemMovesAndFadesItems) {
    std::map<int, LayoutNode*> nodes;   // outlives the composition (nodes detach into it)
    Harness h;
    LazyListState state;
    rt::State<std::vector<int>> data{ std::vector<int>{ 0, 1, 2, 3, 4 } };
    h.Run([&] {
        const auto& d = data.Get();
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&, d](LazyListScope& s) {
            s.Items(int(d.size()), [&, d](int i) {
                Box(Sink(AnimateItem(SizeMod(Modifier{}, Dp(100), Dp(20))), nodes, d[size_t(i)]));
            }, [d](int i) { return rt::Key(d[size_t(i)] + 1); });
        });
    });
    CHECK_EQ(nodes[0]->PositionInRoot().y, 0.0f);
    // Move item 4 to the front: everything else shifts down 20, animated from where it was.
    data.Set({ 4, 0, 1, 2, 3 });
    h.Pump();
    CHECK_EQ(nodes[0]->PositionInRoot().y, 0.0f);    // still drawn at its old place
    CHECK_EQ(nodes[4]->PositionInRoot().y, 80.0f);
    h.Frames(5);
    const float mid = nodes[0]->PositionInRoot().y;
    CHECK(mid > 0 && mid < 20);
    h.Frames(80);
    CHECK_EQ(nodes[0]->PositionInRoot().y, 20.0f);
    CHECK_EQ(nodes[4]->PositionInRoot().y, 0.0f);
    // Remove item 1: it stays (fading) where it was while the rest close the gap.
    data.Set({ 4, 0, 2, 3 });
    h.Pump();
    CHECK(nodes.count(1) == 1);
    CHECK_EQ(nodes[1]->PositionInRoot().y, 40.0f);
    h.Frames(120);
    CHECK(nodes.count(1) == 0);                       // gone once faded
    CHECK_EQ(nodes[2]->PositionInRoot().y, 40.0f);
    // Scrolling does not animate.
    data.Set({ 4, 0, 2, 3, 5, 6, 7, 8, 9, 10 });
    h.Pump();
    h.Frames(80);
    state.ConsumeScrollDelta(30);
    h.Pump();
    CHECK_EQ(nodes[3]->PositionInRoot().y, 60.0f - 30.0f);
}

TEST(ScrollToItemAppliesOnTheNextMeasure) {
    // The position reads back at once; the layout follows on the next measure (after any
    // recomposition, so the items are current: see LazyListScrollsToAnItemAddedJustBefore).
    Harness h;
    LazyListState state;
    h.Run([&] {
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [](LazyListScope& s) {
            s.Items(100, [](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(20))); });
        });
    });
    state.ScrollToItem(40, 5);
    CHECK_EQ(state.FirstVisibleItemIndex(), 40);
    CHECK_EQ(state.FirstVisibleItemScrollOffset(), 5);
    h.Pump();
    const auto& info = state.LayoutInfo();
    CHECK(!info.visibleItemsInfo.empty());
    if (!info.visibleItemsInfo.empty()) {
        CHECK_EQ(info.visibleItemsInfo[0].index, 40);
        CHECK_EQ(info.visibleItemsInfo[0].offset, -5);
    }
}

TEST(AnimateItemSnapsWhenTheListJumps) {
    // LazyListState.snapToItemIndexInternal resets the item animator on a position change: a
    // jump is not a move, so items land at once and running animations stop.
    std::map<int, LayoutNode*> nodes;
    Harness h;
    LazyListState state;
    rt::State<std::vector<int>> data{ std::vector<int>{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 } };
    h.Run([&] {
        const auto& d = data.Get();
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&, d](LazyListScope& s) {
            s.Items(int(d.size()), [&, d](int i) {
                Box(Sink(AnimateItem(SizeMod(Modifier{}, Dp(100), Dp(20))), nodes, d[size_t(i)]));
            }, [d](int i) { return rt::Key(d[size_t(i)] + 1); });
        });
    });
    data.Set({ 9, 0, 1, 2, 3, 4, 5, 6, 7, 8 });
    h.Pump();
    h.Frames(3);
    CHECK(nodes[1]->PositionInRoot().y < 40.0f);   // sliding down
    state.RequestScrollToItem(2);                  // key 1 first
    h.Pump();
    CHECK_EQ(nodes[1]->PositionInRoot().y, 0.0f);
    CHECK_EQ(nodes[2]->PositionInRoot().y, 20.0f);
    h.Frames(80);
    CHECK_EQ(nodes[1]->PositionInRoot().y, 0.0f);
    // An item that comes into view through a jump does not fade in either.
    state.RequestScrollToItem(5);
    h.Pump();
    CHECK_EQ(nodes[4]->PositionInRoot().y, 0.0f);
    CHECK_EQ(nodes[8]->PositionInRoot().y, 80.0f);
}

TEST(AnimateItemSlidesItemsInAndOutAcrossTheEdges) {
    std::map<int, LayoutNode*> nodes;
    Harness h;
    LazyListState state;
    rt::State<bool> flipped{ false };
    h.Run([&] {
        const bool f = flipped.Get();
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&, f](LazyListScope& s) {
            // A fixed first item keeps the scroll position put (it is the first visible key).
            s.Item([] { Box(SizeMod(Modifier{}, Dp(100), Dp(20))); }, rt::Key(1000));
            s.Items(20, [&, f](int i) {
                const int id = f ? 19 - i : i;
                Box(Sink(AnimateItem(SizeMod(Modifier{}, Dp(100), Dp(20))), nodes, id));
            }, [f](int i) { return rt::Key((f ? 19 - i : i) + 1); });
        });
    });
    flipped.Set(true);
    h.Pump();
    // Incoming (ids 19..16) start below the viewport, stacked in their old order (Compose's
    // movingInFromEndBound sorts by previous index).
    CHECK_EQ(nodes[16]->PositionInRoot().y, 100.0f);
    CHECK_EQ(nodes[19]->PositionInRoot().y, 160.0f);
    // Outgoing (ids 0..3) are still drawn where they were.
    CHECK(nodes.count(0) == 1);
    CHECK_EQ(nodes[0]->PositionInRoot().y, 20.0f);
    h.Frames(5);
    CHECK(nodes[19]->PositionInRoot().y < 160.0f);
    CHECK(nodes[0]->PositionInRoot().y > 20.0f);
    h.Frames(120);
    CHECK_EQ(nodes[19]->PositionInRoot().y, 20.0f);
    CHECK(nodes.count(0) == 0);   // slid out and dropped
}

TEST(AnimateItemSlidesOutUnderAStickyHeader) {
    std::map<int, LayoutNode*> nodes;
    Harness h;
    LazyListState state;
    rt::State<bool> flipped{ false };
    h.Run([&] {
        const bool f = flipped.Get();
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&, f](LazyListScope& s) {
            s.StickyHeader([](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(20))); }, rt::Key(1000));
            s.Items(20, [&, f](int i) {
                const int id = f ? 19 - i : i;
                Box(Sink(AnimateItem(SizeMod(Modifier{}, Dp(100), Dp(20))), nodes, id));
            }, [f](int i) { return rt::Key((f ? 19 - i : i) + 1); });
        });
    });
    flipped.Set(true);
    h.Pump();
    CHECK(nodes.count(0) == 1);
    if (nodes.count(0)) CHECK_EQ(nodes[0]->PositionInRoot().y, 20.0f);
    h.Frames(5);
    CHECK(nodes.count(0) == 1);
}

TEST(StaggeredGridPlacesItemsInTheShortestLane) {
    Harness h;
    LazyStaggeredGridState state;
    const int heights[] = { 30, 50, 20, 40, 10, 30, 30, 30, 30, 30, 30, 30 };
    h.Run([&] {
        LazyVerticalStaggeredGrid(FillMax(Modifier{}, Axis::Both), GridCells::Fixed(2), state, [&](LazyStaggeredGridScope& s) {
            s.Items(12, [&](int i) { Box(Height(Modifier{}, Dp(float(heights[i])))); }, {}, [](int i) { return i == 4; });
        });
    });
    auto item = [&](int index) -> const LazyGridItemInfo* {
        for (const auto& it : state.LayoutInfo().visibleItemsInfo) if (it.index == index) return &it;
        return nullptr;
    };
    CHECK_EQ(item(0)->column, 0);
    CHECK_EQ(item(1)->column, 1);
    CHECK_EQ(item(1)->offset.x, 50);
    CHECK_EQ(item(2)->offset.y, 30);   // under item 0 (lane 0 was shorter)
    CHECK_EQ(item(3)->column, 0);      // lanes tie at 50: the first one
    CHECK_EQ(item(3)->offset.y, 50);
    CHECK_EQ(item(4)->offset.y, 90);   // full line: below every lane
    CHECK_EQ(item(4)->size.width, 100);
    CHECK(item(5) == nullptr);         // starts at 100: the viewport's end
    state.ConsumeScrollDelta(60);
    h.Pump();
    CHECK_EQ(item(3)->offset.y, -10);
    CHECK(item(0) == nullptr);
    state.ScrollToItem(5);
    h.Pump();
    CHECK_EQ(state.FirstVisibleItemIndex(), 5);
    CHECK_EQ(item(5)->offset.y, 0);
    // The end: 12 items end at 190 (two lanes of 30 from 100); a 100 px viewport stops at 90.
    state.ConsumeScrollDelta(500);
    h.Pump();
    CHECK(!state.CanScrollForward());
    int bottom = 0;
    for (const auto& it : state.LayoutInfo().visibleItemsInfo) bottom = std::max(bottom, it.offset.y + it.size.height);
    CHECK_EQ(bottom, 100);
}

TEST(BringIntoViewKeepsItemsClearOfTheStickyHeader) {
    Harness h;
    LazyListState state;
    BringIntoViewRequester requester;
    h.Run([&] {
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
            s.StickyHeader([](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(20))); });
            s.Items(30, [&](int i) {
                Modifier m = SizeMod(Modifier{}, Dp(100), Dp(30));
                if (i == 2) m = BringIntoViewRequesterMod(std::move(m), requester);
                Box(m);
            });
        });
    });
    state.ScrollToItem(3, 15);   // item 2 (index 3) is under the sticking header, half hidden
    h.Pump();
    requester.BringIntoView();
    h.Frames(60);
    // It ends just below the header (at 20), not at the viewport's top.
    CHECK_EQ(state.FirstVisibleItemIndex(), 2);
    CHECK_EQ(state.FirstVisibleItemScrollOffset(), 10);
}

TEST(FocusedItemStaysComposedWhenScrolledAway) {
    std::map<int, int> composed, disposed;   // before the harness: its teardown disposes items
    FocusRequester focus;
    LazyListState outer;
    LazyListState inner;
    Harness h;
    h.Run([&] {
        LazyColumn(FillMax(Modifier{}, Axis::Both), outer, [&](LazyListScope& s) {
            s.Items(100, [&](int i) {
                rt::Composition::Current()->Remember<std::shared_ptr<int>>([&, i] {
                    ++composed[i];
                    return std::shared_ptr<int>(new int(i), [&disposed](int* p) { ++disposed[*p]; delete p; });
                });
                if (i != 1) { Box(SizeMod(Modifier{}, Dp(100), Dp(30))); return; }
                // Item 1 holds a row whose item 0 is focusable: pinning goes through both lists.
                LazyRow(SizeMod(Modifier{}, Dp(100), Dp(30)), inner, [&](LazyListScope& r) {
                    r.Items(10, [&](int j) {
                        Modifier m = SizeMod(Modifier{}, Dp(30), Dp(30));
                        if (j == 0) m = Focusable(FocusRequesterModifier(std::move(m), focus));
                        Box(m);
                    });
                });
            });
        });
    });
    CHECK(focus.RequestFocus());
    h.Frames(5);
    outer.ScrollToItem(50);
    h.Pump();
    CHECK_EQ(composed[1], 1);
    CHECK_EQ(disposed[1], 0);                 // pinned: still composed far above the viewport
    CHECK_EQ(disposed[2], 1);                 // its neighbours were let go
    CHECK_EQ(outer.LayoutInfo().visibleItemsInfo.front().index, 50);   // not a visible item
    h.owner.ClearFocus(true);
    h.Frames(2);
    CHECK_EQ(disposed[1], 1);                 // released: disposed on the next measure
}

TEST(FocusMovesIntoItemsBeyondTheViewport) {
    int focused = -1;
    FocusRequester first;
    LazyListState state;
    Harness h;
    h.Run([&] {
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
            s.Items(40, [&](int i) {
                Modifier m = SizeMod(Modifier{}, Dp(100), Dp(30));
                if (i == 0) m = FocusRequesterModifier(std::move(m), first);
                Box(Focusable(std::move(m), Focusability::Always, [&, i](FocusState f) { if (IsFocused(f)) focused = i; }));
            });
        });
    });
    CHECK(first.RequestFocus());
    h.Frames(2);
    CHECK_EQ(focused, 0);
    // Items 0..3 are composed; each move down past them lays out the next one to find it.
    for (int k = 1; k <= 6; ++k) {
        CHECK(h.owner.MoveFocus(FocusDirection::Down));
        h.Frames(30);
        CHECK_EQ(focused, k);
    }
    CHECK_EQ(state.FirstVisibleItemIndex(), 3);   // item 6 (180..210) brought in at the bottom edge
    CHECK_EQ(state.FirstVisibleItemScrollOffset(), 20);
    // And with Tab (1D), and back up.
    CHECK(h.owner.MoveFocus(FocusDirection::Next));
    h.Frames(30);
    CHECK_EQ(focused, 7);
    CHECK(h.owner.MoveFocus(FocusDirection::Up));
    h.Frames(30);
    CHECK_EQ(focused, 6);
}

TEST(StickyHeaderSticksToTheStartOfAReversedList) {
    LazyListState state;
    Harness h;
    h.Run([&] {
        LazyListOptions o;
        o.reverseLayout = true;
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
            for (int section = 0; section < 3; ++section) {
                s.StickyHeader([](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(20))); });
                s.Items(5, [](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(30))); });
            }
        }, o);
    });
    // Item 0 (the first header) sits at the bottom of a reversed list.
    auto headerAt = [&](int index) {
        for (const auto& it : state.LayoutInfo().visibleItemsInfo) if (it.index == index) return it.offset;
        return -999;
    };
    CHECK_EQ(headerAt(0), 0);
    // Scrolled 50 into the first section: the header stays at the start (the bottom edge).
    state.ScrollToItem(1, 20);
    h.Pump();
    CHECK_EQ(headerAt(0), 0);
    // The next header (index 6, at 170) pushes it out once it is closer than the header's size.
    state.ScrollToItem(5, 20);   // content start at 160: header 6 is 10 from the start
    h.Pump();
    CHECK_EQ(headerAt(6), 10);
    CHECK_EQ(headerAt(0), -10);  // pushed back: it ends where header 6 begins
}

namespace {
    // LazyListFocusMoveTest: all directions, both reverse layouts and both layout directions.
    struct LazyFocusCase {
        using FD = FocusDirection;
        static constexpr int listFocus = -1, noFocus = -2;
        FD direction;
        bool reverse, rtl;
        int requested = noFocus, focused = noFocus;
        FocusRequester requester;
        LazyListState state;
        Harness h;

        LazyFocusCase(FD d, bool rev, bool rightToLeft) : direction(d), reverse(rev), rtl(rightToLeft) {}
        bool Vertical() const { return direction == FD::Up || direction == FD::Down; }
        bool Forward() const {
            if (direction == FD::Next) return true;
            if (direction == FD::Previous) return false;
            return (direction == FD::Down || (direction == FD::Right && !rtl) ||
                    (direction == FD::Left && rtl)) != reverse;
        }
        bool Spatial() const { return direction == FD::Left || direction == FD::Right || Vertical(); }
        Modifier Track(Modifier m, int tag) {
            return Focusable(std::move(m), Focusability::Always, [this, tag](FocusState s) {
                if (IsFocused(s)) focused = tag;
                else if (focused == tag) focused = noFocus;
            });
        }
        void Item(int i) {
            auto m = SizeMod(Modifier{}, Dp(10), Dp(10));
            if (i == requested) m = FocusRequesterModifier(std::move(m), requester);
            Box(Track(std::move(m), i));
        }
        void CrossList(int first) {
            auto& nested = RememberLazyListState();
            auto size = SizeMod(Modifier{}, Dp(30), Dp(30));
            auto items = [this, first](LazyListScope& s) { s.Items(3, [this, first](int i) { Item(first + i); }); };
            LazyListOptions options;
            options.reverseLayout = reverse;
            if (Vertical()) LazyRow(size, nested, items, options);
            else LazyColumn(size, nested, items, options);
        }
        void Show(int size, bool userScroll, int tag, kiln::Function<void(LazyListScope&)> build,
                  int index = 0, int offset = 0) {
            requested = tag;
            const auto ld = rtl ? LayoutDirection::Rtl : LayoutDirection::Ltr;
            h.owner.SetDirection(ld);
            h.Run([this, size, userScroll, build, ld] {
                rt::Composition::Current()->Provide(ui::LocalLayoutDirection, ld, [this, size, userScroll, build] {
                    Box({}, Alignment::TopStart(), false, [this, size, userScroll, build] {
                        auto m = Track(SizeMod(Modifier{}, Dp(float(size)), Dp(float(size))), listFocus);
                        LazyListOptions options;
                        options.reverseLayout = reverse;
                        options.userScrollEnabled = userScroll;
                        if (Vertical()) LazyColumn(m, state, build, options);
                        else LazyRow(m, state, build, options);
                    });
                });
            });
            if (index || offset) { state.ScrollToItem(index, offset); h.Pump(); }
            CHECK(requester.RequestFocus());
            h.Frames(2);
            CHECK_EQ(focused, tag);
        }
        bool Move() {
            const bool moved = h.owner.MoveFocus(direction);
            h.Frames(60);
            return moved;
        }
        void ExpectMove(int backward, int forward) {
            CHECK_EQ(Move(), direction != FD::Enter);
            CHECK_EQ(focused, direction == FD::Enter ? requested : direction == FD::Exit ? listFocus : Forward() ? forward : backward);
        }
    };

    template<class Test>
    void EachLazyFocusCase(Test test, bool includePrevious = true) {
        using FD = FocusDirection;
        for (auto d : { FD::Previous, FD::Next, FD::Left, FD::Right, FD::Up, FD::Down, FD::Enter, FD::Exit }) {
            if (d == FD::Previous && !includePrevious) continue;   // upstream b/250083104
            for (bool reverse : { false, true }) for (bool rtl : { false, true }) {
                const int before = kiln::test::Failures();
                LazyFocusCase f(d, reverse, rtl);
                test(f);
                if (kiln::test::Failures() != before)
                    std::printf("  focus direction=%d reverse=%d rtl=%d\n", int(d), reverse, rtl);
            }
        }
    }
}

TEST(LazyListFocusMovesAmongVisibleItems) {
    for (bool userScroll : { true, false }) EachLazyFocusCase([userScroll](LazyFocusCase& f) {
        f.Show(50, userScroll, 1, [&f](LazyListScope& s) { s.Items(3, [&f](int i) { f.Item(i); }); });
        f.ExpectMove(0, 2);
    });
}

TEST(LazyListFocusMovesToItemsJustBeyondBounds) {
    for (bool userScroll : { true, false }) EachLazyFocusCase([userScroll](LazyFocusCase& f) {
        using FD = FocusDirection;
        f.Show(30, userScroll, 5, [&f](LazyListScope& s) { s.Items(11, [&f](int i) { f.Item(i); }); }, 4);
        if (f.direction != FD::Enter && f.direction != FD::Exit) f.Move();
        if (userScroll) f.ExpectMove(3, 7);
        else {
            const int index = f.state.FirstVisibleItemIndex();
            f.Move();
            CHECK_EQ(f.state.FirstVisibleItemIndex(), index);
        }
    });
}

TEST(LazyListFocusSkipsNonFocusableItems) {
    // The upstream within/beyond-one-viewport tests currently use the same 100 px fixture.
    EachLazyFocusCase([](LazyFocusCase& f) {
        using FD = FocusDirection;
        f.Show(100, true, 0, [&f](LazyListScope& s) {
            s.Item([&f] { f.Item(0); });
            s.Items(6, [](int) { Box(SizeMod(Modifier{}, Dp(10), Dp(10))); });
            s.Item([&f] { f.Item(7); });
        });
        f.Move();
        if (f.direction == FD::Previous) CHECK(f.focused != 0);
        else CHECK_EQ(f.focused, f.direction == FD::Exit ? LazyFocusCase::listFocus :
                     f.direction == FD::Enter || !f.Forward() ? 0 : 7);
    });
}

TEST(LazyListFocusMovesIntoAnOffscreenNestedList) {
    EachLazyFocusCase([](LazyFocusCase& f) {
        using FD = FocusDirection;
        f.Show(30, true, 4, [&f](LazyListScope& s) {
            s.Item([&f] { f.CrossList(0); });
            s.Items(3, [&f](int i) { f.Item(i + 3); });
            s.Item([&f] { f.CrossList(6); });
        }, 1);
        if (f.direction != FD::Enter && f.direction != FD::Exit) f.Move();
        const int near = f.reverse ? 2 : 0;
        f.ExpectMove(f.direction == FD::Previous ? 2 : near, f.direction == FD::Next ? 6 : 6 + near);
    });
}

TEST(LazyListFocusMovesPastNestedLists) {
    for (bool nestedEverywhere : { false, true }) EachLazyFocusCase([nestedEverywhere](LazyFocusCase& f) {
        using FD = FocusDirection;
        f.Show(30, true, nestedEverywhere ? 6 : 4, [&f, nestedEverywhere](LazyListScope& s) {
            if (nestedEverywhere) {
                s.Item([&f] { f.CrossList(0); });
                s.Item([&f] { f.CrossList(3); });
                s.Item([&f] { f.Item(6); });
                s.Item([&f] { f.CrossList(7); });
                s.Item([&f] { f.CrossList(10); });
            } else {
                s.Item([&f] { f.Item(0); });
                s.Item([&f] { f.CrossList(1); });
                s.Item([&f] { f.Item(4); });
                s.Item([&f] { f.CrossList(5); });
                s.Item([&f] { f.Item(8); });
            }
        }, nestedEverywhere ? 2 : 1, nestedEverywhere ? 0 : 10);
        if (f.Spatial()) f.Move();
        else if (f.direction == FD::Next) for (int count = 0; count < 3; ++count) f.Move();
        const int near = f.reverse && f.Spatial() ? 2 : 0;
        f.ExpectMove(nestedEverywhere ? near : 0, nestedEverywhere ? 10 + near : 8);
    }, false);
}

TEST(LazyListFocusLimitsBeyondBoundsComposition) {
    // LazyListFocusMoveCompositionCountTest: one neighbor, several item sizes with no
    // nearby target, and nested targets at two depths. The harness doesn't run idle prefetch.
    struct Scenario { int itemSize, depth; bool variable, far; std::set<int> expect; int spacing = 0, padding = 0; };
    const Scenario cases[] = {
        { 10, 0, false, false, { 5 } },
        { 10, 0, false, true, { 5, 6, 7, 8, 9, 10, 11, 12, 13, 14 } },
        { 50, 0, false, true, { 1, 2 } },
        { 10, 0, true, true, { 3, 4, 5, 6 } },
        { 10, 1, false, false, { 5 } },
        { 10, 2, false, false, { 5 } },
        // The item step includes spacing, but the viewport includes content padding.
        { 10, 0, false, true, { 3, 4, 5, 6 }, 10 },
        { 10, 0, false, true, { 4, 5, 6, 7, 8, 9, 10, 11, 12, 13 }, 0, 10 },
    };
    for (const auto& c : cases) {
        FocusRequester request;
        LazyListState state;
        std::set<int> composed;
        Harness h;
        const int initiallyFocused = c.far ? 0 : 4;
        h.Run([&] {
            Box({}, Alignment::TopStart(), false, [&] {
                LazyListOptions options;
                options.arrangement = Arrangement::SpacedBy(Dp(float(c.spacing)));
                options.contentPadding.start = options.contentPadding.end = Dp(float(c.padding));
                LazyRow(SizeMod(Modifier{}, Dp(50), Dp(50)), state, [&](LazyListScope& s) {
                    s.Items(100, [&](int i) {
                        const float side = float(c.variable ? (i % 10 + 1) * 10 : c.itemSize);
                        auto size = SizeMod(Modifier{}, Dp(side), Dp(side));
                        auto item = i == initiallyFocused ? FocusRequesterModifier(size, request) : size;
                        if (!c.far || i == 0 || i > 50) item = Focusable(std::move(item));
                        if (c.depth == 0) Box(item);
                        else {
                            auto outer = Focusable(size);
                            Box(outer, Alignment::TopStart(), false, [&, item, outer] {
                                if (c.depth == 1) Box(item);
                                else Box(outer, Alignment::TopStart(), false, [item] { Box(item); });
                            });
                        }
                        rt::Composition::Current()->SideEffect([&, i] { composed.insert(i); });
                    });
                }, options);
            });
        });
        CHECK(request.RequestFocus());
        h.Frames(2);
        composed.clear();
        CHECK_EQ(h.owner.MoveFocus(FocusDirection::Right), !c.far);
        h.Frames(60);
        CHECK_EQ(composed, c.expect);
    }
}

TEST(StaggeredGridFocusSearchAndPinning) {
    int focused = -1;
    std::map<int, int> disposed;
    FocusRequester first;
    LazyStaggeredGridState state;
    Harness h;
    h.Run([&] {
        LazyVerticalStaggeredGrid(FillMax(Modifier{}, Axis::Both), GridCells::Fixed(2), state, [&](LazyStaggeredGridScope& s) {
            s.Items(60, [&](int i) {
                rt::Composition::Current()->Remember<std::shared_ptr<int>>([&, i] {
                    return std::shared_ptr<int>(new int(i), [&disposed](int* p) { ++disposed[*p]; delete p; });
                });
                Modifier m = SizeMod(Modifier{}, Dp(50), Dp(i % 2 ? 40 : 30));
                if (i == 0) m = FocusRequesterModifier(std::move(m), first);
                Box(Focusable(std::move(m), Focusability::Always, [&, i](FocusState f) { if (IsFocused(f)) focused = i; }));
            });
        });
    });
    CHECK(first.RequestFocus());
    h.Frames(2);
    // Down the left lane (items 0, 2, 4, ... at 0, 30, 60, ...): past the viewport and beyond.
    for (int k = 1; k <= 5; ++k) {
        CHECK(h.owner.MoveFocus(FocusDirection::Down));
        h.Frames(30);
    }
    CHECK(focused >= 8);
    const int pinnedItem = focused;
    state.ScrollToItem(50);
    h.Pump();
    CHECK_EQ(disposed[pinnedItem], 0);   // focused: kept while scrolled away
    CHECK(disposed[pinnedItem - 2] >= 1);
}

TEST(AnimateItemInStaggeredGrids) {
    std::map<int, LayoutNode*> nodes;
    LazyStaggeredGridState state;
    rt::State<std::vector<int>> data{ std::vector<int>{ 0, 1, 2, 3 } };
    Harness h;
    h.Run([&] {
        const auto& d = data.Get();
        LazyVerticalStaggeredGrid(FillMax(Modifier{}, Axis::Both), GridCells::Fixed(2), state, [&, d](LazyStaggeredGridScope& s) {
            s.Items(int(d.size()), [&, d](int i) {
                Box(Sink(AnimateItem(SizeMod(Modifier{}, Dp(50), Dp(20))), nodes, d[size_t(i)]));
            }, [d](int i) { return rt::Key(d[size_t(i)] + 1); });
        });
    });
    // 0 | 1 / 2 | 3 in two lanes.
    CHECK_EQ(nodes[2]->PositionInRoot().x, 0.0f);
    CHECK_EQ(nodes[2]->PositionInRoot().y, 20.0f);
    // Remove item 0: the others move up a lane slot, animated from where they were; 0 fades.
    data.Set({ 1, 2, 3 });
    h.Pump();
    CHECK_EQ(nodes[2]->PositionInRoot().y, 20.0f);   // still at its old place
    CHECK(nodes.count(0) == 1);                       // fading out where it was
    h.Frames(5);
    const Offset mid = nodes[2]->PositionInRoot();
    CHECK(mid.y < 20.0f && mid.y > 0.0f);
    h.Frames(120);
    CHECK_EQ(nodes[2]->PositionInRoot().x, 50.0f);   // 1 | 2 / 3
    CHECK_EQ(nodes[2]->PositionInRoot().y, 0.0f);
    CHECK(nodes.count(0) == 0);
}

TEST(StaggeredFarJumpThenScrollBackToTheStart) {
    LazyStaggeredGridState state;
    Harness h;
    h.Run([&] {
        LazyVerticalStaggeredGrid(FillMax(Modifier{}, Axis::Both), GridCells::Fixed(2), state, [&](LazyStaggeredGridScope& s) {
            s.Items(10000, [](int i) { Box(SizeMod(Modifier{}, Dp(50), Dp(20 + (i * 7) % 30))); }, {}, [](int i) { return i % 97 == 50; });
        });
    });
    // A far jump measures only around the target (per-lane offsets), not the items before it.
    const auto t0 = std::chrono::steady_clock::now();
    state.ScrollToItem(5000);
    h.Pump();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    CHECK(ms < 50.0);
    CHECK_EQ(state.FirstVisibleItemIndex(), 5000);
    // Scrolling back discovers the earlier items lane by lane and realigns at the top.
    int guard = 0;
    while (state.CanScrollBackward() && guard++ < 2000) { state.ConsumeScrollDelta(-1000); h.Pump(); }
    CHECK_EQ(state.FirstVisibleItemIndex(), 0);
    CHECK_EQ(state.FirstVisibleItemScrollOffset(), 0);
    const auto& items = state.LayoutInfo().visibleItemsInfo;
    CHECK(!items.empty() && items.front().index == 0 && items.front().offset.y == 0 && items.front().column == 0);
    // Both lanes start at the top.
    bool lane1AtTop = false;
    for (const auto& it : items) if (it.column == 1 && it.offset.y == 0) lane1AtTop = true;
    CHECK(lane1AtTop);
}

// ScrollIndicatorState estimates: the visible items' average size stands for every item.
TEST(LazyListScrollIndicatorEstimatesFromVisibleItems) {
    for (bool reverse : { false, true }) {
        Harness h;
        LazyListState state;
        h.Run([&, reverse] {
            LazyListOptions o;
            o.reverseLayout = reverse;
            o.arrangement = Arrangement::SpacedBy(Dp(2));
            Box({}, Alignment::TopStart(), false, [&, o] {
                LazyColumn(Height(FillMax({}, Axis::Horizontal), Dp(50)), state, [](LazyListScope& s) {
                    s.Items(20, [](int) { Box(Height(FillMax({}, Axis::Horizontal), Dp(10))); });
                }, o);
            });
        });
        const ScrollIndicatorState* s = state.ScrollIndicator();
        CHECK(s != nullptr);
        if (!s) continue;
        // 20 items of 10 with 19 gaps of 2.
        CHECK_EQ(s->ContentSize(), 20 * 10 + 19 * 2);
        CHECK_EQ(s->ViewportSize(), 50);
        CHECK_EQ(s->ScrollOffset(), reverse ? 238 - 50 : 0);
        state.ScrollToItem(3, 4);
        h.Pump();
        // Each item with its gap: 12.
        CHECK_EQ(s->ScrollOffset(), reverse ? 238 - 50 - (3 * 12 + 4) : 3 * 12 + 4);
    }
}

TEST(LazyGridScrollIndicatorCountsLines) {
    Harness h;
    LazyGridState state;
    h.Run([&] {
        Box({}, Alignment::TopStart(), false, [&] {
            LazyVerticalGrid(Height(FillMax({}, Axis::Horizontal), Dp(50)), GridCells::Fixed(3), state, [](LazyGridScope& s) {
                s.Items(10, [](int) { Box(Height(FillMax({}, Axis::Horizontal), Dp(20))); });
            });
        });
    });
    const ScrollIndicatorState* s = state.ScrollIndicator();
    CHECK(s != nullptr);
    if (!s) return;
    // 10 items in 3 columns: 4 lines of 20.
    CHECK_EQ(s->ContentSize(), 80);
    CHECK_EQ(s->ViewportSize(), 50);
    state.ScrollToItem(3, 5);
    h.Pump();
    CHECK_EQ(s->ScrollOffset(), 20 + 5);
}

// LazyItemScope.fillParentMax*: the list's size less its content padding, times the fraction.
TEST(LazyListItemsFillTheirParent) {
    Harness h;
    LazyListState state;
    std::vector<IntSize> sizes(4);
    h.Run([&] {
        LazyListOptions o;
        o.contentPadding.top = Dp(10);
        o.contentPadding.start = Dp(5);
        o.contentPadding.end = Dp(5);
        LazyColumn(FillMax({}, Axis::Both), state, [&](LazyListScope& s) {
            s.Item([&] { Box(OnSizeChanged(FillParentMaxSize({}, 0.5f), [&](IntSize sz) { sizes[0] = sz; })); });
            s.Item([&] { Box(OnSizeChanged(Height(FillParentMaxWidth({}, 0.5f), Dp(10)), [&](IntSize sz) { sizes[1] = sz; })); });
            s.Item([&] { Box(OnSizeChanged(Width(FillParentMaxHeight({}, 0.25f), Dp(10)), [&](IntSize sz) { sizes[2] = sz; })); });
        }, o);
    });
    // The window is 100 x 100.
    CHECK((sizes[0] == IntSize{ 45, 45 }));
    CHECK((sizes[1] == IntSize{ 45, 10 }));
    CHECK((sizes[2] == IntSize{ 10, 23 }));   // 90 * 0.25 = 22.5, rounded half up
}

// Items whose content stays the same still follow a list that aligns them another way.
TEST(LazyListItemsFollowAChangedAlignment) {
    Harness h;
    LazyListState state;
    rt::State<bool> end(false);
    Offset at;
    h.Run([&] {
        LazyListOptions o;
        o.horizontalAlignment = end.Get() ? AlignmentH::End() : AlignmentH::Start();
        LazyColumn(SizeMod(Modifier{}, Dp(50), Dp(100)), state, [&](LazyListScope& s) {
            s.Item([&] {
                Box(OnGloballyPositioned(SizeMod(Modifier{}, Dp(10), Dp(10)), [&](const LayoutCoordinates& l) { at = l.PositionInRoot(); }));
                Box(SizeMod(Modifier{}, Dp(50), Dp(10)));
            });
        }, o);
    });
    CHECK_EQ(int(at.x), 0);
    end.Set(true);
    h.Pump();
    CHECK_EQ(int(at.x), 90);
}

// LazyListMeasuredItem / LazyGridMeasuredItem: an item's top-level children follow one
// another in a list (each aligned across it, mirrored with reverseLayout) and overlap in a grid.
TEST(LazyItemsStackTheirChildrenInListsOnly) {
    Harness h;
    LazyListState list;
    LazyGridState grid;
    rt::State<bool> reverse(false);
    Offset a, b, c, d;
    h.Run([&] {
        Row(FillMax(Modifier{}, Axis::Both), Arrangement::Start(), AlignmentV::Top(), [&] {
            LazyListOptions o;
            o.horizontalAlignment = AlignmentH::CenterHorizontally();
            o.reverseLayout = reverse.Get();
            LazyColumn(SizeMod(Modifier{}, Dp(50), Dp(100)), list, [&](LazyListScope& s) {
                s.Item([&] {
                    Box(OnGloballyPositioned(SizeMod(Modifier{}, Dp(10), Dp(10)), [&](const LayoutCoordinates& l) { a = l.PositionInRoot(); }));
                    Box(OnGloballyPositioned(SizeMod(Modifier{}, Dp(30), Dp(20)), [&](const LayoutCoordinates& l) { b = l.PositionInRoot(); }));
                });
            }, o);
            LazyVerticalGrid(SizeMod(Modifier{}, Dp(50), Dp(100)), GridCells::Fixed(1), grid, [&](LazyGridScope& s) {
                s.Item([&] {
                    Box(OnGloballyPositioned(SizeMod(Modifier{}, Dp(10), Dp(10)), [&](const LayoutCoordinates& l) { c = l.PositionInRoot(); }));
                    Box(OnGloballyPositioned(SizeMod(Modifier{}, Dp(30), Dp(20)), [&](const LayoutCoordinates& l) { d = l.PositionInRoot(); }));
                });
            }, LazyGridOptions{ .reverseLayout = reverse.Get() });
        });
    });
    CHECK_EQ(int(a.y), 0);
    CHECK_EQ(int(b.y), 10);
    CHECK_EQ(int(a.x), 20);   // centred in the 50 px column
    CHECK_EQ(int(b.x), 10);
    CHECK_EQ(int(c.y), 0);
    CHECK_EQ(int(d.y), 0);
    reverse.Set(true);
    h.Pump();
    CHECK_EQ(int(a.y), 90);   // item at the bottom, its first child last
    CHECK_EQ(int(b.y), 70);
    CHECK_EQ(int(c.y), 90);   // a 20 px cell at the bottom: each node ends where the cell ends
    CHECK_EQ(int(d.y), 80);
}

TEST(LazyStateCanScrollFlagsAreObservable) {   // canScrollForward / canScrollBackward are snapshot state
    Harness h;
    LazyListState state;
    std::vector<std::pair<bool, bool>> seen;
    h.Run([&] {
        seen.emplace_back(state.CanScrollBackward(), state.CanScrollForward());
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
            s.Items(10, [&](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(30))); });
        });
    });
    h.Pump();
    CHECK(!seen.back().first && seen.back().second);   // at the start: only forward
    state.ConsumeScrollDelta(1000);                     // 10 * 30 - 100: to the end
    h.Pump();
    h.Pump();
    CHECK(seen.back().first && !seen.back().second);   // the reader recomposed with the new values
}

TEST(LazyColumnInALookaheadScopeScrollsOnce) {
    // The lookahead pass consumes the scroll; the approach pass lays out from there.
    Harness h;
    LazyListState state;
    h.Run([&] {
        foundation::LookaheadScope([&](ui::LookaheadScope&) {
            LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
                s.Items(1000, [&](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(30))); });
            });
        });
    });
    CHECK_EQ(state.ConsumeScrollDelta(95), 95.0f);
    h.Pump();
    CHECK_EQ(state.FirstVisibleItemIndex(), 3);
    CHECK_EQ(state.FirstVisibleItemScrollOffset(), 5);
    h.Pump();
    CHECK_EQ(state.FirstVisibleItemIndex(), 3);
    LayoutNode* list = h.owner.Root().Children().front();
    // Placed where lookahead put them: item 3 at -5.
    int top = 1000;
    for (LayoutNode* c : list->Children()) if (c->IsPlaced()) top = std::min(top, c->Position().y);
    CHECK_EQ(top, -5);
}

// LazyLayoutItemReusePolicy: an item scrolled away is kept and an item of the same content type
// coming in takes over its nodes (created once), with its remembered state started over; other
// content types make their own.
TEST(LazyItemsReuseNodesByContentType) {
    Harness h;
    LazyListState state;
    int made = 0, remembered = 0;
    std::map<int, int> rememberedBy;
    h.Run([&] {
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
            s.Items(1000, [&](int i) {
                rememberedBy[i] = rt::Composition::Current()->Remember<int>([&] { return ++remembered; });
                rt::Composition::Current()->Node<LayoutNode>([&] { ++made; return std::make_unique<LayoutNode>(); },
                    [](LayoutNode& n) { n.SetMeasurePolicy(std::make_shared<BoxPolicy>(Alignment::TopStart(), false)); n.SetModifier(SizeMod(Modifier{}, Dp(100), Dp(30))); });
            }, {}, [](int i) { return rt::Key(i % 2); });
        });
    });
    const int first = made;
    CHECK(first >= 4 && first <= 6);
    for (int step = 0; step < 20; ++step) { state.ConsumeScrollDelta(30); h.Pump(); }
    CHECK_EQ(state.FirstVisibleItemIndex(), 20);
    // Scrolling 20 items made at most a couple of nodes beyond the first screen; each item that
    // came in still remembered afresh.
    CHECK(made <= first + 2);
    CHECK(remembered >= 20);
    CHECK(rememberedBy[20] != rememberedBy[0]);
}

// Prefetch (DefaultLazyListPrefetchStrategy): scrolling composes the next item in the frame's
// spare time, so it is ready when it scrolls in; a scroll the other way drops it.
TEST(LazyColumnPrefetchesTheNextItemInTheScrollDirection) {
    // Earlier tests' requests (their lists gone) leave the thread's scheduler first.
    ui::PrefetchScheduler::Main().Run(std::chrono::steady_clock::now() + std::chrono::seconds(1));
    Harness h;
    LazyListState state;
    std::set<int> composed;
    h.Run([&] {
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
            s.Items(100, [&](int i) { composed.insert(i); Box(SizeMod(Modifier{}, Dp(100), Dp(30))); });
        });
    });
    auto& prefetch = ui::PrefetchScheduler::Main();
    auto later = [] { return std::chrono::steady_clock::now() + std::chrono::seconds(1); };
    // 0..3 visible (100 px, 30 px items). No scroll yet: nothing to prefetch.
    CHECK(!prefetch.HasWork());
    state.ConsumeScrollDelta(10);
    h.Pump();
    CHECK(prefetch.HasWork());
    composed.clear();
    CHECK(!prefetch.Run(later()));
    CHECK(composed == std::set<int>{ 4 });   // the item after the last visible one
    composed.clear();
    state.ConsumeScrollDelta(20);            // 4 comes into view: composed already
    h.Pump();
    CHECK(!composed.count(4));
    prefetch.Run(later());
    CHECK(composed.count(5));
    composed.clear();
    state.ConsumeScrollDelta(-5);            // the other way: the item before the first visible
    h.Pump();
    prefetch.Run(later());
    CHECK(composed == std::set<int>{ 0 });
}

namespace {
    // LazyListCacheWindowParityTest reuses the legacy scenarios with one item size of lookahead.
    // Explicitly run the scheduler rather than racing vsync.
    struct ListPrefetchCase {
        std::map<int, LayoutNode*> nodes;
        std::set<int> built;
        rt::State<int> count;
        LazyListState state;
        Harness h;
        static bool RunIdle() {
            return ui::PrefetchScheduler::Main().Run(std::chrono::steady_clock::now() + std::chrono::seconds(1));
        }
        ListPrefetchCase(bool vertical, int index = 0, int offset = 0, bool reverse = false, int padding = 0,
                         bool header = false, int itemCount = 100, LazyLayoutCacheWindowPtr cache = {}, int itemSize = 30)
            : count(itemCount), state(index, offset) {
            CHECK(!RunIdle()); // retire requests from layouts already disposed
            h.rootW = vertical ? 100 : 45;
            h.rootH = vertical ? 45 : 100;
            h.Run([&, vertical, reverse, padding, header, cache = std::move(cache), itemSize] {
                LazyListOptions o;
                o.reverseLayout = reverse;
                o.cacheWindow = cache;
                auto pd = Dp(float(padding));
                if (vertical) o.contentPadding.top = o.contentPadding.bottom = pd;
                else o.contentPadding.start = o.contentPadding.end = pd;
                const int items = count.Get();
                auto emit = [&, vertical, itemSize](int tag) {
                    built.insert(tag);
                    Box(Sink(SizeMod({}, Dp(float(vertical ? 100 : itemSize)), Dp(float(vertical ? itemSize : 100))), nodes, tag));
                };
                auto build = [items, header, emit](LazyListScope& s) {
                    if (header) s.StickyHeader([emit](int) { emit(-1); });
                    s.Items(items, emit);
                };
                if (vertical) LazyColumn(FillMax({}, Axis::Both), state, build, o);
                else LazyRow(FillMax({}, Axis::Both), state, build, o);
            });
        }
        void Scroll(float pixels) { state.ConsumeScrollDelta(pixels); h.Pump(); }
        void Idle() { CHECK(!RunIdle()); }
        void Jump(int i) { state.ScrollToItem(i); h.Pump(); }
        bool Placed(int i) const { return nodes.contains(i) && nodes.at(i)->IsPlaced(); }
        void Prefetched(int i) const { CHECK(nodes.contains(i) && !Placed(i)); }
        void Dispose() { h.composition.SetContent([] {}); h.Pump(); }
    };

    struct ParityPrefetchCase : ListPrefetchCase {
        ParityPrefetchCase(bool vertical, int index = 0, int offset = 0, bool reverse = false,
                           int padding = 0, int itemCount = 100)
            : ListPrefetchCase(vertical, index, offset, reverse, padding, false, itemCount,
                               MakeLazyLayoutCacheWindow(Dp(30), Dp(0), false)) {}
    };
}

TEST(LazyListCacheWindowParityPrefetchFollowsTheScrollDirection) {
    for (bool vertical : { false, true }) {
        {
            ParityPrefetchCase f(vertical);
            f.Idle();
            CHECK(!f.nodes.contains(2));
            f.Scroll(5);
            f.Idle();
            f.Prefetched(2);
            CHECK(!f.nodes.contains(3));
            f.Scroll(15);
            f.Scroll(15);
            f.Idle();
            CHECK(f.Placed(2));
            f.Prefetched(3);
            CHECK(!f.nodes.contains(4));
        }
        {
            ParityPrefetchCase f(vertical, 2, 10);
            f.Idle();
            CHECK(!f.nodes.contains(1) && !f.nodes.contains(0));
            f.Scroll(-5);
            f.Idle();
            f.Prefetched(1);
            CHECK(!f.nodes.contains(0));
        }
        {
            ParityPrefetchCase f(vertical, 4);
            f.Scroll(-5);
            f.Idle();
            f.Scroll(-15);
            f.Scroll(-15);
            f.Idle();
            CHECK(f.Placed(2));
            f.Prefetched(1);
            CHECK(!f.nodes.contains(0));
        }
        for (bool reverse : { false, true }) {
            ParityPrefetchCase f(vertical, 5, 0, reverse);
            f.Scroll(5);
            f.Idle();
            f.Prefetched(7);
            CHECK(!f.nodes.contains(4));
            f.Scroll(-2);
            f.Scroll(-1);
            f.Idle();
            f.Prefetched(4);
            CHECK(!f.nodes.contains(7));
        }
        {
            ParityPrefetchCase f(vertical, 5, 5, false, 15);
            CHECK(f.Placed(4) && f.Placed(5) && f.Placed(6));
            CHECK(!f.nodes.contains(3) && !f.nodes.contains(7));
            f.Scroll(5);
            f.Idle();
            f.Prefetched(7);
            CHECK(!f.nodes.contains(3));
            f.Scroll(-10);
            f.Idle();
            f.Prefetched(3);
        }
        {
            ListPrefetchCase f(vertical, 1, 15, false, 0, true);
            f.Scroll(-5);
            f.Idle();
            CHECK(f.Placed(-1) && f.Placed(0) && f.Placed(1));
        }
    }
}

TEST(LazyListCacheWindowParityPrefetchDropsObsoleteRequests) {
    for (bool vertical : { false, true }) {
        {
            ParityPrefetchCase f(vertical);
            f.Scroll(30);
            f.Dispose();
            f.Idle();
            CHECK(f.nodes.empty());
            CHECK(!f.built.contains(3));
        }
        {
            ParityPrefetchCase f(vertical, 0, 0, false, 0, 1000);
            f.Scroll(30);
            f.Jump(100);
            f.Idle();
            CHECK(!f.built.contains(3));
            CHECK(f.Placed(100) && f.Placed(101));
        }
        {
            ParityPrefetchCase f(vertical);
            f.Scroll(30);
            f.Scroll(90);
            f.Scroll(30);
            f.Idle();
            f.Scroll(3000);
            CHECK(!f.nodes.contains(3));
        }
    }
}

TEST(LazyListCacheWindowRefillsWhenTheItemCountGrows) {
    for (bool vertical : { false, true }) {
        ListPrefetchCase f(vertical, 3, 0, false, 0, false, 5, MakeLazyLayoutCacheWindow(Dp(30)));
        f.Scroll(5);
        f.Idle();
        CHECK(f.Placed(3) && f.Placed(4));
        CHECK(!f.nodes.contains(5));
        f.count.Set(10);
        f.h.Pump();
        f.Idle();
        f.Prefetched(5);
        CHECK(!f.nodes.contains(6));
    }
}

TEST(LazyListDefaultCacheWindowUsesMeasuredSizesAndViewportLimits) {
    for (bool vertical : { false, true }) {
        LazyLayoutCacheWindowPtr saved;
        {
            ListPrefetchCase f(vertical);
            saved = LazyListDefaults::CacheWindow(f.state);
            CHECK(!saved->IsNonScrollCachingEnabled());
            CHECK_EQ(saved->CalculateAheadWindow(Density{ 1, 1 }, 45), 22);
            CHECK_EQ(saved->CalculateAheadWindow(Density{ 1, 1 }, 100), 30);
            CHECK_EQ(saved->CalculateBehindWindow(Density{ 1, 1 }, 100), 0);
            f.Idle();
            CHECK(!f.nodes.contains(2));
            f.Scroll(20);   // the last visible item overflows 25 px, more than the 22 px window
            f.Idle();
            CHECK(f.Placed(2) && !f.nodes.contains(3));
            f.Scroll(5);
            f.Idle();
            f.Prefetched(3);
            CHECK(!f.nodes.contains(4));
        }
        CHECK_EQ(saved->CalculateAheadWindow(Density{ 1, 1 }, 100), 0);
        {
            ListPrefetchCase f(vertical, 0, 0, false, 0, false, 100, {}, 2);
            const auto window = LazyListDefaults::CacheWindow(f.state);
            CHECK_EQ(window->CalculateAheadWindow(Density{ 1, 1 }, 45), 4);
            f.Idle();
            CHECK(!f.nodes.contains(23));
            f.Scroll(1);    // no overflow; 4 px covers two 2 px items
            f.Idle();
            CHECK(f.Placed(22));
            f.Prefetched(23);
            f.Prefetched(24);
            CHECK(!f.nodes.contains(25));
        }
    }
}

TEST(LazyListCacheWindowFillsPixelsNotItemCounts) {
    for (bool vertical : { false, true }) for (const auto& cache : {
        MakeLazyLayoutCacheWindow(Dp(45), Dp(45)), MakeLazyLayoutCacheWindowFraction(1.0f, 1.0f) }) {
        ListPrefetchCase f(vertical, 0, 0, false, 0, false, 100, cache);
        f.Idle();
        CHECK(f.Placed(0) && f.Placed(1));
        f.Prefetched(2);
        CHECK(!f.nodes.contains(3));
        if (!f.nodes.contains(2)) continue;
        const auto original = f.nodes.at(2)->AliveToken();
        f.Scroll(5);
        f.Idle();
        f.Prefetched(2);
        f.Prefetched(3);
        CHECK(!f.nodes.contains(4));
        f.built.clear();
        f.Scroll(30);
        f.Idle();
        CHECK(f.Placed(2) && !f.built.contains(2) && !original.expired());
        f.Prefetched(3);
        f.Prefetched(4);
        CHECK(!f.nodes.contains(5));
    }
}

TEST(LazyListCacheWindowRetainsAndTrimsTheOppositeSide) {
    for (bool vertical : { false, true }) for (bool reverse : { false, true }) {
        auto cache = MakeLazyLayoutCacheWindowFraction(1.0f, 1.0f);
        ListPrefetchCase f(vertical, 3, 0, reverse, 0, false, 100, cache);
        f.Idle();
        CHECK(!f.nodes.contains(2));
        f.Scroll(60);
        f.Idle();
        CHECK_EQ(f.state.FirstVisibleItemIndex(), 5);
        CHECK(f.Placed(5) && f.Placed(6));
        f.Prefetched(3);
        f.Prefetched(4);
        f.Prefetched(7);
        CHECK(!f.nodes.contains(8));
        f.built.clear();
        f.Scroll(-60);
        f.Idle();
        CHECK_EQ(f.state.FirstVisibleItemIndex(), 3);
        CHECK(f.Placed(3) && f.Placed(4));
        CHECK(!f.built.contains(3) && !f.built.contains(4));
        f.Prefetched(1);
        f.Prefetched(2);
        f.Prefetched(5);
        CHECK(!f.nodes.contains(6) && !f.nodes.contains(7) && !f.nodes.contains(0));
    }
}

TEST(LazyListCacheWindowRefillsAfterDatasetChangesButCancelsOnJump) {
    for (bool vertical : { false, true }) {
        auto cache = MakeLazyLayoutCacheWindowFraction(1.0f, 0.0f);
        ListPrefetchCase f(vertical, 97, 0, false, 0, false, 100, cache);
        f.Idle();
        f.Prefetched(99);
        f.Scroll(30);
        f.Idle();
        CHECK(f.Placed(99));
        f.count.Set(200);
        f.h.Pump();
        f.Idle();
        f.Prefetched(100);
        f.count.Set(100);
        f.h.Pump();
        f.Idle();
        CHECK(!f.nodes.contains(100));
        f.Jump(5);
        f.Idle();
        CHECK(f.Placed(5) && f.Placed(6));
        CHECK(!f.nodes.contains(7));
    }
}

TEST(LazyListCacheWindowCanSkipIdlePopulation) {
    for (bool vertical : { false, true }) {
        ListPrefetchCase f(vertical, 3, 10, false, 0, false, 100, MakeLazyLayoutCacheWindowFraction(1, 0, false));
        f.Idle();
        CHECK(!f.nodes.contains(2) && !f.nodes.contains(5));
        f.Scroll(-5);
        f.Idle();
        f.Prefetched(2);
        f.Prefetched(1);
        CHECK(!f.nodes.contains(0) && !f.nodes.contains(5));
    }
}

namespace {
    // LazyListNestedPrefetchingTest tracks work order, not just what eventually gets attached.
    struct NestedListPrefetchCase {
        using Event = std::tuple<char, int, int>;  // compose or measure, parent, child (-1 for the parent itself)
        std::vector<Event> events;
        std::map<int, LayoutNode*> nodes;
        LazyListState outer;
        LazyGridState outerGrid;
        bool grid;
        Harness h;

        Modifier TrackMeasure(Modifier m, int i, int j) {
            return LayoutMod(std::move(m), [this, i, j](MeasureScope& s, Measurable& child, const Constraints& c) {
                events.emplace_back('m', i, j);
                auto& p = child.Measure(c);
                return s.Layout(p.Width(), p.Height(), [&p](PlacementScope& ps) { ps.Place(p, 0, 0); });
            });
        }
        static int Tag(int i, int j) { return i * 100 + j; }
        NestedListPrefetchCase(int firstChild, int width, bool nestedGrid = false) : grid(nestedGrid) {
            CHECK(!ListPrefetchCase::RunIdle());
            h.rootW = width;
            h.rootH = 45;
            h.Run([this, firstChild, width] {
                auto item = [this, firstChild, width](int i) {
                    events.emplace_back('c', i, -1);
                    auto m = Sink(TrackMeasure(SizeMod({}, Dp(float(width)), Dp(30)), i, -1), nodes, Tag(i, -1));
                    auto child = [this, i](int j) {
                        events.emplace_back('c', i, j);
                        Box(Sink(TrackMeasure(SizeMod({}, Dp(30), Dp(30)), i, j), nodes, Tag(i, j)));
                    };
                    if (grid) {
                        auto& row = RememberLazyGridState(firstChild);
                        LazyHorizontalGrid(m, GridCells::Fixed(2), row, [child](LazyGridScope& s) { s.Items(30, child); });
                    } else {
                        auto& row = RememberLazyListState(firstChild);
                        LazyRow(m, row, [child](LazyListScope& s) { s.Items(30, child); });
                    }
                };
                if (grid) LazyVerticalGrid(FillMax({}, Axis::Both), GridCells::Fixed(1), outerGrid,
                                           [item](LazyGridScope& s) { s.Items(100, item); });
                else LazyColumn(FillMax({}, Axis::Both), outer, [item](LazyListScope& s) { s.Items(100, item); });
            });
            events.clear();
        }
        void Scroll(float px) {
            (grid ? static_cast<LazyStateBase&>(outerGrid) : static_cast<LazyStateBase&>(outer)).ConsumeScrollDelta(px);
            h.Pump();
        }
        void Idle() { CHECK(!ListPrefetchCase::RunIdle()); }
        std::vector<Event> WorkFor(int i) const {
            std::vector<Event> matching;
            for (const Event& e : events) if (std::get<1>(e) == i) matching.push_back(e);
            return matching;
        }
    };
}

TEST(LazyListPrefetchPrecomposesNestedItemsBeforeMeasuringTheParent) {
    for (const int first : { 0, 5 }) {
        NestedListPrefetchCase f(first, 45);
        f.Scroll(5);
        f.Idle();
        const std::vector<NestedListPrefetchCase::Event> expected{
            { 'c', 2, -1 }, { 'c', 2, first }, { 'c', 2, first + 1 },
            { 'm', 2, -1 }, { 'm', 2, first }, { 'm', 2, first + 1 },
        };
        CHECK_EQ(f.WorkFor(2), expected);
        CHECK(f.nodes.contains(f.Tag(2, -1)) && f.nodes.contains(f.Tag(2, first)) && f.nodes.contains(f.Tag(2, first + 1)));
        CHECK(!f.nodes.contains(f.Tag(2, first + 2)));
    }
}

TEST(LazyListPrefetchCancelsNestedItemsWithTheirParent) {
    NestedListPrefetchCase f(0, 45);
    f.Scroll(30);
    f.Idle();
    CHECK(f.nodes.contains(f.Tag(3, -1)) && f.nodes.contains(f.Tag(3, 0)) && f.nodes.contains(f.Tag(3, 1)));
    f.Scroll(90);
    f.Scroll(30);
    f.Idle();
    CHECK(!f.nodes.contains(f.Tag(3, -1)) && !f.nodes.contains(f.Tag(3, 0)) && !f.nodes.contains(f.Tag(3, 1)));
    f.Scroll(3000);
    CHECK(!f.nodes.contains(f.Tag(3, 0)));
}

TEST(LazyListPrefetchAdaptsNestedCountToMeasuredVisibility) {
    NestedListPrefetchCase f(5, 75); // three nested items fit instead of the initial precompose count of two
    f.Scroll(5);
    f.Idle();
    const std::vector<NestedListPrefetchCase::Event> first{
        { 'c', 2, -1 }, { 'c', 2, 5 }, { 'c', 2, 6 }, { 'm', 2, -1 }, { 'm', 2, 5 },
        { 'm', 2, 6 }, { 'c', 2, 7 }, { 'm', 2, 7 },
    };
    CHECK_EQ(f.WorkFor(2), first);
    f.events.clear();
    f.Scroll(30);
    f.Idle();
    const std::vector<NestedListPrefetchCase::Event> next{
        { 'c', 3, -1 }, { 'c', 3, 5 }, { 'c', 3, 6 }, { 'c', 3, 7 },
        { 'm', 3, -1 }, { 'm', 3, 5 }, { 'm', 3, 6 }, { 'm', 3, 7 },
    };
    CHECK_EQ(f.WorkFor(3), next);
}

TEST(LazyGridPrefetchLearnsHowManyNestedCellsFit) {
    for (int start : { 0, 4 }) {
        NestedListPrefetchCase f(start, 45, true);
        f.Scroll(5);
        f.Idle();
        using Event = NestedListPrefetchCase::Event;
        CHECK_EQ(f.WorkFor(2), (std::vector<Event>{
            { 'c', 2, -1 }, { 'c', 2, start }, { 'c', 2, start + 1 }, { 'm', 2, -1 },
            { 'm', 2, start }, { 'm', 2, start + 1 }, { 'c', 2, start + 2 }, { 'm', 2, start + 2 },
            { 'c', 2, start + 3 }, { 'm', 2, start + 3 },
        }));
        f.events.clear();
        f.Scroll(30);
        f.Idle();
        CHECK_EQ(f.WorkFor(3), (std::vector<Event>{
            { 'c', 3, -1 }, { 'c', 3, start }, { 'c', 3, start + 1 }, { 'c', 3, start + 2 }, { 'c', 3, start + 3 },
            { 'm', 3, -1 }, { 'm', 3, start }, { 'm', 3, start + 1 }, { 'm', 3, start + 2 }, { 'm', 3, start + 3 },
        }));
        CHECK(f.nodes.contains(f.Tag(3, -1)) && f.nodes.contains(f.Tag(3, start)) && f.nodes.contains(f.Tag(3, start + 3)));
        f.Scroll(120);
        f.Idle();
        CHECK(!f.nodes.contains(f.Tag(3, -1)) && !f.nodes.contains(f.Tag(3, start)) && !f.nodes.contains(f.Tag(3, start + 3)));
    }
}

namespace {
    struct GridPrefetchCase {
        std::map<int, LayoutNode*> nodes;
        std::set<int> built;
        rt::State<int> count{100};
        LazyGridState state;
        Harness h;

        GridPrefetchCase(bool vertical, LazyLayoutCacheWindowPtr window, int start = 0, int offset = 0,
                         bool reverse = false, bool mixed = false, int padding = 0, bool fullSpan = false) : state(start, offset) {
            CHECK(!ListPrefetchCase::RunIdle());
            h.rootW = vertical ? 81 : 45;
            h.rootH = vertical ? 45 : 81;
            h.Run([this, vertical, reverse, mixed, padding, fullSpan, window = std::move(window)] {
                LazyGridOptions options;
                options.cacheWindow = window;
                options.reverseLayout = reverse;
                if (vertical) options.contentPadding.top = options.contentPadding.bottom = Dp(float(padding));
                else options.contentPadding.start = options.contentPadding.end = Dp(float(padding));
                const int size = count.Get();
                auto content = [this, vertical, size, mixed, fullSpan](LazyGridScope& s) {
                    auto item = [this, vertical, mixed](int i) {
                        built.insert(i);
                        const float main = mixed && i % 2 != 0 ? 5.0f : 30.0f;
                        auto m = vertical ? Height(FillMax({}, Axis::Horizontal), Dp(main)) : Width(FillMax({}, Axis::Vertical), Dp(main));
                        Box(Sink(m, nodes, i));
                    };
                    GridSpan span;
                    if (fullSpan) span = [](const GridItemSpanScope& scope, int i) { return i == 4 ? scope.maxLineSpan : 1; };
                    s.Items(size, item, {}, span);
                };
                auto fill = FillMax({}, Axis::Both);
                if (vertical) LazyVerticalGrid(fill, GridCells::Fixed(2), state, content, options);
                else LazyHorizontalGrid(fill, GridCells::Fixed(2), state, content, options);
            });
        }
        void Idle() { CHECK(!ListPrefetchCase::RunIdle()); }
        void Scroll(float px) { state.ConsumeScrollDelta(px); h.Pump(); }
        void Jump(int i) { state.ScrollToItem(i); h.Pump(); }
        void Dispose() { h.composition.SetContent([] {}); h.Pump(); }
        void Line(int first, bool placed) const {
            for (int i : { first, first + 1 }) CHECK(nodes.contains(i) && nodes.at(i)->IsPlaced() == placed);
        }
        void Absent(int first) const { CHECK(!nodes.contains(first) && !nodes.contains(first + 1)); }
    };
}

TEST(LazyGridCacheWindowPrefetchesWholeLinesUsingTheirTallestCell) {
    for (bool vertical : { false, true }) {
        GridPrefetchCase f(vertical, MakeLazyLayoutCacheWindow(Dp(25)), 0, 0, false, true);
        f.Idle();
        f.Line(0, true);
        f.Line(2, true);
        f.Line(4, false);
        f.Absent(6);
        if (f.nodes.contains(4) && f.nodes.contains(5)) {
            const auto a = f.nodes.at(4)->Size(), b = f.nodes.at(5)->Size();
            CHECK_EQ(vertical ? a.height : a.width, 30);
            CHECK_EQ(vertical ? b.height : b.width, 5);
            CHECK_EQ((vertical ? a.width : a.height) + (vertical ? b.width : b.height), 81);
            CHECK(std::abs((vertical ? a.width : a.height) - (vertical ? b.width : b.height)) == 1);
        }
        GridPrefetchCase span(vertical, MakeLazyLayoutCacheWindow(Dp(25)), 0, 0, false, false, 0, true);
        span.Idle();
        CHECK(span.nodes.contains(4) && !span.nodes.at(4)->IsPlaced());
        span.Absent(5);
        if (span.nodes.contains(4)) {
            const auto size = span.nodes.at(4)->Size();
            CHECK_EQ(vertical ? size.width : size.height, 81);
        }
    }
}

TEST(LazyGridCacheWindowRetainsLinesBehindAndRefillsAhead) {
    for (bool vertical : { false, true }) for (bool reverse : { false, true }) {
        GridPrefetchCase f(vertical, MakeLazyLayoutCacheWindowFraction(1, 1), 6, 0, reverse);
        f.Idle();
        f.Absent(4);
        f.Line(10, false);
        f.Scroll(60);
        f.Idle();
        f.Line(6, false);
        f.Line(8, false);
        f.Line(10, true);
        f.Line(12, true);
        f.Line(14, false);
        f.Absent(16);
        f.built.clear();
        f.Scroll(-60);
        f.Idle();
        f.Line(2, false);
        f.Line(4, false);
        f.Line(6, true);
        f.Line(8, true);
        f.Line(10, false);
        f.Absent(12);
        CHECK(!f.built.contains(6) && !f.built.contains(7) && !f.built.contains(8) && !f.built.contains(9));
    }
}

TEST(LazyGridCacheWindowRefillsAfterAppendOnlyWhenThereIsSpace) {
    for (bool vertical : { false, true }) for (const int start : { 92, 94 }) {
        GridPrefetchCase f(vertical, MakeLazyLayoutCacheWindowFraction(1), start);
        f.Idle();
        f.Scroll(30);
        f.Idle();
        f.count.Set(200);
        f.h.Pump();
        f.Idle();
        if (start == 94) f.Line(100, false);
        else f.Absent(100);
        f.Absent(102);
        f.Jump(20);
        f.Idle();
        f.Line(20, true);
        f.Absent(24);
        f.Absent(100);
    }
}

TEST(LazyGridCacheWindowParityPrefetch) {
    auto window = MakeLazyLayoutCacheWindow(Dp(30), Dp(0), false);
    for (bool vertical : { false, true }) {
        {
            GridPrefetchCase f(vertical, window, 0);
            f.Idle();
            f.Absent(4);
            f.Scroll(5);
            f.Idle();
            f.Line(4, false);
            f.Absent(6);
            f.Scroll(30);
            f.Idle();
            f.Line(4, true);
            f.Line(6, false);
            f.Absent(8);
        }
        {
            GridPrefetchCase f(vertical, window, 8);
            f.Idle();
            f.Absent(6);
            f.Scroll(-5);
            f.Idle();
            f.Line(6, true);
            f.Line(4, false);
            f.Scroll(-30);
            f.Idle();
            f.Line(4, true);
            f.Line(2, false);
            f.Absent(0);
        }
        for (bool reverse : { false, true }) {
            GridPrefetchCase f(vertical, window, 10, 0, reverse);
            f.Scroll(5);
            f.Idle();
            f.Line(14, false);
            f.Scroll(-3);
            f.Idle();
            f.Line(8, false);
            f.Absent(14);
        }
        {
            GridPrefetchCase f(vertical, window, 10, 5, false, false, 15);
            f.Line(8, true);
            f.Line(10, true);
            f.Line(12, true);
            f.Scroll(5);
            f.Idle();
            f.Line(14, false);
            f.Scroll(-10);
            f.Idle();
            f.Line(6, false);
        }
        {
            GridPrefetchCase f(vertical, window);
            f.Scroll(30); // schedules line 6
            f.Jump(50);
            f.Idle();
            CHECK(!f.built.contains(6) && !f.built.contains(7));
            f.Scroll(5);
            f.Dispose();
            f.Idle();
            CHECK(f.nodes.empty() && !f.built.contains(54) && !f.built.contains(55));
        }
    }
}

TEST(LazyGridDefaultCacheWindowUsesMeasuredLineSizes) {
    for (bool vertical : { false, true }) for (bool mixed : { false, true }) {
        GridPrefetchCase f(vertical, {}, 0, 0, false, mixed);
        const auto window = LazyGridDefaults::CacheWindow(f.state);
        CHECK_EQ(window->CalculateAheadWindow(Density{ 1, 1 }, 100), 30);
        CHECK_EQ(window->CalculateAheadWindow(Density{ 1, 1 }, 45), 22);
        CHECK(!window->IsNonScrollCachingEnabled());
        f.Idle();
        f.Absent(4);
        f.Scroll(20);
        f.Idle();
        f.Line(4, true);
        // The shorter last cell ends exactly at the viewport edge; the equal-height case
        // overflows by 25 pixels. Both have a 22-pixel window computed from the same line sizes.
        if (mixed) f.Line(6, false);
        else f.Absent(6);
        f.Scroll(5);
        f.Idle();
        f.Line(6, false);
        f.Absent(8);
    }
}

namespace {
    struct StaggeredCacheCase {
        std::map<int, LayoutNode*> nodes;
        std::set<int> built;
        rt::State<int> count, lanes{2};
        LazyStaggeredGridState state;
        Harness h;

        StaggeredCacheCase(bool vertical, int viewport, int itemCount, LazyLayoutCacheWindowPtr window,
                           std::vector<int> sizes = { 100 }, int fullSpan = -1, int first = 0) : count(itemCount), state(first) {
            CHECK(!ListPrefetchCase::RunIdle());
            h.rootW = vertical ? 81 : viewport;
            h.rootH = vertical ? viewport : 81;
            h.Run([this, vertical, window = std::move(window), sizes = std::move(sizes), fullSpan] {
                LazyStaggeredGridOptions options;
                options.cacheWindow = window;
                const int n = count.Get(), laneCount = lanes.Get();
                auto build = [this, vertical, n, sizes, fullSpan](LazyStaggeredGridScope& s) {
                    s.Items(n, [this, vertical, sizes](int i) {
                        built.insert(i);
                        const Dp size{float(sizes[std::size_t(i) % sizes.size()])};
                        auto m = vertical ? Height(FillMax({}, Axis::Horizontal), size) : Width(FillMax({}, Axis::Vertical), size);
                        Box(Sink(m, nodes, i));
                    }, {}, [fullSpan](int i) { return i == fullSpan; });
                };
                if (vertical) LazyVerticalStaggeredGrid(FillMax({}, Axis::Both), GridCells::Fixed(laneCount), state, build, options);
                else LazyHorizontalStaggeredGrid(FillMax({}, Axis::Both), GridCells::Fixed(laneCount), state, build, options);
            });
        }
        void Idle() { CHECK(!ListPrefetchCase::RunIdle()); }
        void Scroll(float px) { state.ConsumeScrollDelta(px); h.Pump(); }
        void Range(int first, int last, bool placed) const {
            for (int i = first; i <= last; ++i) CHECK(nodes.contains(i) && nodes.at(i)->IsPlaced() == placed);
        }
        void Absent(int first, int last) const {
            for (int i = first; i <= last; ++i) CHECK(!nodes.contains(i));
        }
    };
}

TEST(LazyStaggeredGridCacheWindowBudgetsEachLaneIndependently) {
    for (bool vertical : { false, true }) {
        for (const auto [viewport, ahead, expected] : { std::tuple{100, 1, 2}, {100, 200, 4}, {50, 1, 0}, {50, 51, 2} }) {
            StaggeredCacheCase f(vertical, viewport, 8, MakeLazyLayoutCacheWindow(Dp(float(ahead))));
            f.Idle();
            f.Range(0, 1, true);
            f.Range(2, 1 + expected, false);
            f.Absent(2 + expected, 7);
        }
        {
            StaggeredCacheCase f(vertical, 150, 100, MakeLazyLayoutCacheWindow(Dp(100)), {100, 60, 80, 120, 90, 70, 110});
            f.Idle();
            f.Range(0, 4, true);
            f.Range(5, 6, false);
            f.Absent(7, 10);
        }
    }
}

TEST(LazyStaggeredGridCacheWindowPrefetchesAFullSpanOnce) {
    for (bool vertical : { false, true }) {
        StaggeredCacheCase f(vertical, 100, 12, MakeLazyLayoutCacheWindow(Dp(101)), {100}, 2);
        f.Idle();
        f.Range(0, 1, true);
        f.Range(2, 4, false);
        f.Absent(5, 7);
        if (f.nodes.contains(2)) {
            const auto size = f.nodes.at(2)->Size();
            CHECK_EQ(vertical ? size.width : size.height, 81);
        }
        f.built.clear();
        f.Scroll(100);
        f.Idle();
        f.Range(2, 2, true);
        CHECK(!f.built.contains(2));
    }
}

TEST(LazyStaggeredGridCacheWindowHandlesResizeAndDatasetChanges) {
    for (bool vertical : { false, true }) {
        StaggeredCacheCase f(vertical, 100, 10, MakeLazyLayoutCacheWindow(Dp(100)));
        f.Idle();
        f.Range(0, 1, true);
        f.Range(2, 3, false);
        f.Absent(4, 9);
        f.lanes.Set(3);
        f.h.Pump();
        f.Idle();
        f.Range(0, 2, true);
        f.Range(3, 5, false);
        f.Absent(6, 9);
        f.count.Set(4);
        f.h.Pump();
        f.Idle();
        f.Range(0, 2, true);
        f.Range(3, 3, false);
        f.Absent(4, 9);
        f.count.Set(10);
        f.h.Pump();
        f.Idle();
        f.Range(3, 5, false);
        f.Absent(6, 9);
    }
}

TEST(LazyStaggeredGridCacheWindowChangesDirectionAndRespectsTheBehindBudget) {
    const std::vector<int> sizes{100, 60, 80, 120, 90, 70, 110, 50, 130, 80, 90, 70};
    for (bool vertical : { false, true }) {
        {
            StaggeredCacheCase f(vertical, 150, 100, MakeLazyLayoutCacheWindow(Dp(100), Dp(80)), sizes);
            f.Idle();
            f.Scroll(200);
            f.Idle();
            f.Absent(0, 1);
            f.Range(2, 2, false);
            f.Range(3, 6, true);
            f.Scroll(-100);
            f.Idle();
            f.Range(0, 1, false);
            f.Range(7, 7, false);
            f.Absent(8, 8);
            f.Scroll(100);
            f.Idle();
            f.Absent(0, 1);
            f.Range(2, 2, false);
        }
        {
            StaggeredCacheCase f(vertical, 150, 100, MakeLazyLayoutCacheWindow(Dp(150), Dp(30)), sizes);
            f.Idle();
            f.Scroll(200);
            f.Idle();
            f.Absent(0, 2);
            f.Range(10, 11, false);
            f.Scroll(-100);
            f.Idle();
            f.Range(0, 1, false);
        }
    }
}

TEST(LazyStaggeredGridCacheWindowStopsAtBothDatasetEdges) {
    for (bool vertical : { false, true }) {
        {
            StaggeredCacheCase f(vertical, 90, 10, MakeLazyLayoutCacheWindow(Dp(100)), {50}, -1, 4);
            f.Idle();
            f.Range(4, 7, true);
            f.Absent(0, 3);
            f.Scroll(-100);
            f.Idle();
            f.Range(0, 3, true);
            f.Absent(4, 9);
        }
        {
            StaggeredCacheCase f(vertical, 90, 8, MakeLazyLayoutCacheWindow(Dp(150)), {50});
            f.Idle();
            f.Range(0, 3, true);
            f.Range(4, 7, false);
            f.Scroll(110);
            f.Idle();
            f.Range(4, 7, true);
            f.Absent(0, 3);
        }
    }
}

TEST(LazyStaggeredGridWrapsToItsTallestLaneAndPadding) {
    for (bool vertical : { false, true }) for (int count : { 0, 2, 4 }) {
        std::map<int, LayoutNode*> nodes;
        LazyStaggeredGridState state;
        Harness h;
        h.Run([&] {
            Box({}, Alignment::TopStart(), false, [&] {
                LazyStaggeredGridOptions options;
                if (vertical) options.contentPadding = { Dp(2), Dp(10), Dp(2), Dp(10) };
                else options.contentPadding = { Dp(10), Dp(2), Dp(10), Dp(2) };
                const auto m = Sink({}, nodes, -1);
                auto items = [&](LazyStaggeredGridScope& s) {
                    s.Items(count, [&](int i) {
                        const Dp size(count == 2 ? 0 : i % 2 == 0 ? 10 : 20);
                        Box(vertical ? Height({}, size) : Width({}, size));
                    });
                };
                if (vertical) LazyVerticalStaggeredGrid(m, GridCells::Fixed(2), state, items, options);
                else LazyHorizontalStaggeredGrid(m, GridCells::Fixed(2), state, items, options);
            });
        });
        const int main = count == 4 ? 60 : 20; // lanes 10+10+20 and 20; zero-size content keeps its padding
        const int cross = count == 0 ? 4 : 100;
        const auto size = vertical ? IntSize{ cross, main } : IntSize{ main, cross };
        CHECK_EQ(nodes.at(-1)->Size(), size);
        CHECK_EQ(state.LayoutInfo().viewportSize, size);
        CHECK_EQ(state.LayoutInfo().viewportStartOffset, -10);
        CHECK_EQ(state.LayoutInfo().viewportEndOffset, 90);
    }
}

TEST(LazyStaggeredGridUsesAbsolutePaddingInRtl) {
    for (bool vertical : { false, true }) {
        std::map<int, LayoutNode*> nodes;
        LazyStaggeredGridState state;
        Harness h;
        h.owner.SetDirection(LayoutDirection::Rtl);
        h.Run([&] {
            Box({}, Alignment::TopStart(), false, [&] {
                LazyStaggeredGridOptions options;
                options.contentPadding = { Dp(7), Dp(3), Dp(19), Dp(5), false };
                const auto m = Sink({}, nodes, -1);
                auto items = [&](LazyStaggeredGridScope& s) {
                    s.Items(2, [&](int i) { Box(Sink(vertical ? Height({}, Dp(23)) : Width({}, Dp(23)), nodes, i)); });
                };
                if (vertical) LazyVerticalStaggeredGrid(m, GridCells::Fixed(2), state, items, options);
                else LazyHorizontalStaggeredGrid(m, GridCells::Fixed(2), state, items, options);
            });
        });
        const auto grid = nodes.at(-1)->PositionInRoot();
        CHECK_EQ(nodes.at(0)->PositionInRoot() - grid, (vertical ? Offset{44, 3} : Offset{7, 3}));
        CHECK_EQ(nodes.at(1)->PositionInRoot() - grid, (vertical ? Offset{7, 3} : Offset{7, 49}));
        CHECK_EQ(state.LayoutInfo().beforeContentPadding, vertical ? 3 : 19);
        CHECK_EQ(state.LayoutInfo().afterContentPadding, vertical ? 5 : 7);
    }
}

// LazyStaggeredGridReverseLayoutTest: 20 px items in two lanes. Drags subtract the 8 px slop
// and hold still before release, so nothing flings. scrollMainAxisBy(+d) moves the finger
// towards the start (up, or left), as in LazyListReverseLayout.
namespace {
    struct StaggeredReverseCase {
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyStaggeredGridState state;
        rt::State<bool> reverse{ true };
        bool vertical;
        std::int64_t t = 0;
        StaggeredReverseCase(bool vertical_, int mainItems, int count, bool rtl = false, PaddingValues padding = {},
                             int initialOffset = 0, bool twoInOne = false, FlingBehavior fling = {})
            : state(0, initialOffset), vertical(vertical_) {
            h.Run([this, mainItems, count, rtl, padding, twoInOne, fling]() mutable {
                auto body = [&] {
                    Box({}, Alignment::TopStart(), false, [&] {
                        LazyStaggeredGridOptions options;
                        options.reverseLayout = reverse.Get();
                        options.contentPadding = padding;
                        options.flingBehavior = fling;
                        const Dp main(float(20 * mainItems)), cross(40);
                        Modifier m = Sink(mainItems ? (vertical ? SizeMod({}, cross, main) : SizeMod({}, main, cross))
                                                    : (vertical ? Width({}, cross) : Height({}, cross)), nodes, -1);
                        auto items = [&](LazyStaggeredGridScope& s) {
                            if (twoInOne)
                                s.Item([&] {
                                    Box(Sink(SizeMod({}, Dp(40), Dp(40)), nodes, 0));
                                    Box(Sink(SizeMod({}, Dp(20), Dp(20)), nodes, 1));
                                });
                            else s.Items(count, [&](int i) { Box(Sink(SizeMod({}, Dp(20), Dp(20)), nodes, i)); });
                        };
                        if (vertical) LazyVerticalStaggeredGrid(m, GridCells::Fixed(2), state, items, options);
                        else LazyHorizontalStaggeredGrid(m, GridCells::Fixed(2), state, items, options);
                    });
                };
                if (rtl) rt::Composition::Current()->Provide(ui::LocalLayoutDirection, ui::LayoutDirection::Rtl, body);
                else body();
            });
        }
        Offset Rel(int i) {
            const Offset grid = nodes.at(-1)->PositionInRoot();
            return nodes.at(i)->PositionInRoot() - grid;
        }
        float Main(int i) { return vertical ? Rel(i).y : Rel(i).x; }
        float Cross(int i) { return vertical ? Rel(i).x : Rel(i).y; }
        // scrollMainAxisBy(d): the finger moves by -d along the main axis.
        void ScrollMainAxisBy(float d) {
            const float len = std::abs(d), unit = d > 0 ? -1.0f : 1.0f, total = len + 8.0f;
            const Offset o = nodes.at(-1)->PositionInRoot();
            const float x = o.x + (vertical ? 20 : (d > 0 ? 35 : 5)), y = o.y + (vertical ? (d > 0 ? 35 : 5) : 20);
            auto at = [&](float k) { return vertical ? Offset{ x, y + unit * total * k } : Offset{ x + unit * total * k, y }; };
            h.Touch(PointerEventType::Press, x, y, true, t);
            for (int i = 1; i <= 10; ++i) { const Offset o = at(float(i) / 10); h.Touch(PointerEventType::Move, o.x, o.y, true, t += 10); }
            const Offset e = at(1);
            h.Touch(PointerEventType::Move, e.x, e.y, true, t += 300);
            h.Touch(PointerEventType::Release, e.x, e.y, false, t += 1);
        }
    };
}

TEST(LazyStaggeredGridReverseLayout) {
    for (bool vertical : { true, false }) {
        {
            // twoElements_inOneItem_placedToTheEnd: each node mirrored by its own size.
            StaggeredReverseCase f(vertical, 4, 1, false, {}, 0, true);
            CHECK_EQ(f.Main(0), 40.0f);
            CHECK_EQ(f.Main(1), 60.0f);
        }
        {
            // items_positioned_AtTheEnd / initialScrollPosition_IsZero.
            StaggeredReverseCase f(vertical, 4, 4);
            CHECK_EQ(f.Main(0), 60.0f);
            CHECK_EQ(f.Cross(0), 0.0f);
            CHECK_EQ(f.Main(1), 60.0f);
            CHECK_EQ(f.Cross(1), 20.0f);
            CHECK_EQ(f.Main(2), 40.0f);
            CHECK_EQ(f.Cross(2), 0.0f);
            CHECK_EQ(f.Main(3), 40.0f);
            CHECK_EQ(f.Cross(3), 20.0f);
            CHECK_EQ(f.state.FirstVisibleItemIndex(), 0);
            CHECK_EQ(f.state.FirstVisibleItemScrollOffset(), 0);
            CHECK(f.state.LayoutInfo().reverseLayout);
        }
        {
            // scrollForwards_doesNothing.
            StaggeredReverseCase f(vertical, 4, 4);
            f.ScrollMainAxisBy(20);
            CHECK_EQ(f.state.FirstVisibleItemIndex(), 0);
            CHECK_EQ(f.state.FirstVisibleItemScrollOffset(), 0);
            CHECK_EQ(f.Main(0), 60.0f);
            CHECK_EQ(f.Main(1), 60.0f);
        }
        {
            // scrollBackwards_halfItem.
            StaggeredReverseCase f(vertical, 2, 6);
            f.ScrollMainAxisBy(-10);
            CHECK_EQ(f.state.FirstVisibleItemIndex(), 0);
            CHECK_EQ(f.state.FirstVisibleItemScrollOffset(), 10);
            CHECK_EQ(f.Main(0), 30.0f);
            CHECK_EQ(f.Main(1), 30.0f);
            CHECK_EQ(f.Main(2), 10.0f);
            CHECK_EQ(f.Main(3), 10.0f);
        }
        {
            // scrollBackwards_toTheEnd.
            StaggeredReverseCase f(vertical, 2, 6);
            f.ScrollMainAxisBy(-200);
            CHECK_EQ(f.state.FirstVisibleItemIndex(), 2);
            CHECK_EQ(f.state.FirstVisibleItemScrollOffset(), 0);
            CHECK_EQ(f.Main(4), 0.0f);
            CHECK_EQ(f.Main(5), 0.0f);
        }
        {
            // rtl_itemsAreReversed: horizontal grids reverse twice.
            StaggeredReverseCase f(vertical, 2, 6, true);
            CHECK_EQ(f.Main(0), vertical ? 20.0f : 0.0f);
            CHECK_EQ(f.Cross(0), vertical ? 20.0f : 0.0f);
            CHECK_EQ(f.Main(1), vertical ? 20.0f : 0.0f);
            CHECK_EQ(f.Cross(1), vertical ? 0.0f : 20.0f);
        }
        {
            // rtl_scrollToTheEnd.
            StaggeredReverseCase f(vertical, 2, 6, true);
            f.ScrollMainAxisBy(vertical ? -200 : 200);
            CHECK_EQ(f.state.FirstVisibleItemIndex(), 2);
            CHECK_EQ(f.state.FirstVisibleItemScrollOffset(), 0);
            CHECK_EQ(f.Main(4), vertical ? 0.0f : 20.0f);
            CHECK_EQ(f.Cross(4), vertical ? 20.0f : 0.0f);
            CHECK_EQ(f.Main(5), vertical ? 0.0f : 20.0f);
            CHECK_EQ(f.Cross(5), vertical ? 0.0f : 20.0f);
        }
        {
            // remeasure_onReverseLayoutChange.
            StaggeredReverseCase f(vertical, 2, 6);
            f.reverse.Set(false);
            f.h.Pump();
            CHECK_EQ(f.Main(0), 0.0f);
            CHECK_EQ(f.Main(1), 0.0f);
            f.reverse.Set(true);
            f.h.Pump();
            CHECK_EQ(f.state.FirstVisibleItemIndex(), 0);
            CHECK_EQ(f.state.FirstVisibleItemScrollOffset(), 0);
            CHECK_EQ(f.Main(0), 20.0f);
            CHECK_EQ(f.Main(1), 20.0f);
        }
        {
            // contentPadding_isNotReversed / contentPadding_isPreserved: the end padding applies.
            const PaddingValues both = vertical ? PaddingValues{ Dp(0), Dp(20), Dp(0), Dp(40), false }
                                                : PaddingValues{ Dp(20), Dp(0), Dp(40), Dp(0), false };
            const PaddingValues after = vertical ? PaddingValues{ Dp(0), Dp(0), Dp(0), Dp(40), false }
                                                 : PaddingValues{ Dp(0), Dp(0), Dp(40), Dp(0), false };
            for (const auto& padding : { both, after }) {
                StaggeredReverseCase f(vertical, 5, 6, false, padding);
                CHECK_EQ(f.state.FirstVisibleItemIndex(), 0);
                CHECK_EQ(f.state.FirstVisibleItemScrollOffset(), 0);
                CHECK_EQ(f.Main(0), 40.0f);
                CHECK_EQ(f.Main(1), 40.0f);
                CHECK_EQ(f.state.LayoutInfo().beforeContentPadding, 40);
            }
        }
        {
            // initialPosition_isPreserved.
            StaggeredReverseCase f(vertical, 2, 6, false, {}, 10);
            CHECK_EQ(f.state.FirstVisibleItemIndex(), 0);
            CHECK_EQ(f.state.FirstVisibleItemScrollOffset(), 10);
            CHECK_EQ(f.Main(0), 30.0f);
            CHECK_EQ(f.Main(1), 30.0f);
        }
        {
            // A wrapping grid ends its content at its own end padding (here 5 px, before 3 px).
            const PaddingValues padding = vertical ? PaddingValues{ Dp(0), Dp(3), Dp(0), Dp(5), false }
                                                   : PaddingValues{ Dp(3), Dp(0), Dp(5), Dp(0), false };
            StaggeredReverseCase f(vertical, 0, 2, false, padding);
            CHECK_EQ(vertical ? f.nodes.at(-1)->Size().height : f.nodes.at(-1)->Size().width, 28);
            CHECK_EQ(f.Main(0), 3.0f);
            CHECK_EQ(f.Main(1), 3.0f);
        }
    }
}

TEST(LazyGridReverseLayout) {
    // LazyGridsReverseLayoutTest (vertical grids; upstream's row cases are disabled), 20 px items.
    auto drag = [](Harness& h, float x, float y, float dy, std::int64_t& t) {
        const float total = std::abs(dy) + 8.0f, unit = dy > 0 ? 1.0f : -1.0f;
        h.Touch(PointerEventType::Press, x, y, true, t);
        for (int i = 1; i <= 10; ++i) h.Touch(PointerEventType::Move, x, y + unit * total * float(i) / 10, true, t += 10);
        h.Touch(PointerEventType::Move, x, y + unit * total, true, t += 300);
        h.Touch(PointerEventType::Release, x, y + unit * total, false, t += 1);
    };
    struct Fixture {
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyGridState state;
        rt::State<bool> reverse{ true };
        Fixture(int lanes, int count, bool fixedSize, bool twoInOne = false) {
            h.Run([this, lanes, count, fixedSize, twoInOne] {
                Box({}, Alignment::TopStart(), false, [&] {
                    LazyGridOptions o;
                    o.reverseLayout = reverse.Get();
                    LazyVerticalGrid(fixedSize ? SizeMod({}, Dp(40), Dp(40)) : Width({}, Dp(40)), GridCells::Fixed(lanes), state,
                                     [&](LazyGridScope& s) {
                                         s.Items(count, [&](int i) {
                                             if (twoInOne) {
                                                 Box(Sink(Height({}, Dp(20)), nodes, i * 2));
                                                 Box(Sink(Height({}, Dp(20)), nodes, i * 2 + 1));
                                             } else Box(Sink(lanes == 1 ? SizeMod({}, Dp(20), Dp(20)) : Height({}, Dp(20)), nodes, i));
                                         });
                                     }, o);
                });
            });
        }
        Offset At(int i) { return nodes.count(i) ? nodes[i]->PositionInRoot() : Offset{ -999, -999 }; }
    };
    std::int64_t t = 0;
    {
        // verticalGrid_reverseLayout / verticalGrid_whenParameterChanges.
        Fixture f(2, 4, false);
        CHECK_EQ(f.At(2), (Offset{ 0, 0 }));
        CHECK_EQ(f.At(3), (Offset{ 20, 0 }));
        CHECK_EQ(f.At(0), (Offset{ 0, 20 }));
        CHECK_EQ(f.At(1), (Offset{ 20, 20 }));
        f.reverse.Set(false);
        f.h.Pump();
        CHECK_EQ(f.At(0), (Offset{ 0, 0 }));
        CHECK_EQ(f.At(1), (Offset{ 20, 0 }));
        CHECK_EQ(f.At(2), (Offset{ 0, 20 }));
        CHECK_EQ(f.At(3), (Offset{ 20, 20 }));
    }
    {
        // column_emitTwoElementsAsOneItem: an item's nodes overlap within its cell.
        Fixture f(2, 4, false, true);
        for (int i : { 4, 5 }) CHECK_EQ(f.At(i), (Offset{ 0, 0 }));
        for (int i : { 6, 7 }) CHECK_EQ(f.At(i), (Offset{ 20, 0 }));
        for (int i : { 0, 1 }) CHECK_EQ(f.At(i), (Offset{ 0, 20 }));
        for (int i : { 2, 3 }) CHECK_EQ(f.At(i), (Offset{ 20, 20 }));
    }
    {
        // verticalGrid_initialScrollPositionIs0.
        Fixture f(2, 6, true);
        CHECK_EQ(f.state.FirstVisibleItemIndex(), 0);
        CHECK_EQ(f.state.FirstVisibleItemScrollOffset(), 0);
    }
    {
        // verticalGrid_scrollInWrongDirectionDoesNothing: scrollBy(y = +item), the finger moves up.
        Fixture f(1, 3, true);
        drag(f.h, 10, 35, -20, t);
        CHECK_EQ(f.state.FirstVisibleItemIndex(), 0);
        CHECK_EQ(f.state.FirstVisibleItemScrollOffset(), 0);
        CHECK_EQ(f.At(1).y, 0.0f);
        CHECK_EQ(f.At(0).y, 20.0f);
    }
    {
        // verticalGrid_scrollForwardHalfWay.
        Fixture f(1, 3, true);
        drag(f.h, 10, 5, 10, t);
        CHECK_EQ(f.state.FirstVisibleItemIndex(), 0);
        CHECK_EQ(f.state.FirstVisibleItemScrollOffset(), 10);
        CHECK_EQ(f.At(2).y, -10.0f);
        CHECK_EQ(f.At(1).y, 10.0f);
        CHECK_EQ(f.At(0).y, 30.0f);
    }
    {
        // verticalGrid_scrollForwardTillTheEnd: a little past what is possible.
        Fixture f(1, 4, true);
        drag(f.h, 10, 1, 44, t);
        CHECK_EQ(f.state.FirstVisibleItemIndex() * 20 + f.state.FirstVisibleItemScrollOffset(), 40);
        CHECK_EQ(f.At(3).y, 0.0f);
        CHECK_EQ(f.At(2).y, 20.0f);
    }
    {
        // An unset arrangement follows reverseLayout: a short reversed grid sits at its bottom.
        Fixture f(2, 2, true);
        CHECK_EQ(f.At(0), (Offset{ 0, 20 }));
        CHECK_EQ(f.At(1), (Offset{ 20, 20 }));
    }
}

TEST(LazyStaggeredGridUsesItsFlingBehaviorInTheReversedDirection) {
    for (bool vertical : { true, false }) {
        float velocity = 0, consumed = 0;
        int calls = 0;
        FlingBehavior fling = [&](kiln::Function<float(float)> scrollBy, float v) -> rt::Task<float> {
            ++calls;
            velocity = v;
            consumed = scrollBy(15);
            co_return 0.0f;
        };
        StaggeredReverseCase f(vertical, 2, 20, false, {}, 0, false, fling);
        // A quick swipe towards the end of the screen: forwards in a reversed grid.
        const Offset o = f.nodes.at(-1)->PositionInRoot();
        const float x = o.x + (vertical ? 20 : 5), y = o.y + (vertical ? 5 : 20);
        std::int64_t t = 0;
        f.h.Touch(PointerEventType::Press, x, y, true, t);
        for (int i = 1; i <= 5; ++i) f.h.Touch(PointerEventType::Move, vertical ? x : x + 6.0f * float(i), vertical ? y + 6.0f * float(i) : y, true, t += 8);
        f.h.Touch(PointerEventType::Release, vertical ? x : x + 30, vertical ? y + 30 : y, false, t += 1);
        rt::Dispatcher::Main().RunPending();
        f.h.Pump();
        CHECK_EQ(calls, 1);
        CHECK(velocity > 0);
        CHECK_EQ(consumed, 15.0f);
    }
}

TEST(LazyStaggeredGridDefaultPrefetchWaitsForScroll) {
    for (bool vertical : { false, true }) {
        StaggeredCacheCase f(vertical, 100, 30, {});
        CHECK_EQ(LazyStaggeredGridDefaults::CacheWindow(f.state)->CalculateAheadWindow({1, 1}, 100), 50);
        f.Idle();
        f.Absent(2, 5);
        f.Scroll(25);
        f.Idle();
        f.Absent(4, 7); // the second set of items overflows by more than the default budget
        f.Scroll(130);
        f.Idle();
        f.Range(4, 5, true);
        f.Range(6, 7, false);
        f.Absent(8, 9);
    }
}

TEST(LazyListRequestScrollToItem) {
    // LazyListRequestScrollTest (items 40 high, a 100 high list).
    {
        // withoutChangingData_scrollsToRequestedIndex: an offset of 30 items reaches the end.
        Harness h;
        LazyListState state;
        h.Run([&] {
            LazyColumn(FillMax(Modifier{}, Axis::Both), state, [](LazyListScope& s) {
                s.Items(31, [](int) { Box(SizeMod(Modifier{}, Dp(40), Dp(40))); }, [](int i) { return rt::Key(i); });
            });
        });
        state.RequestScrollToItem(0, 40 * 30);
        h.Pump();
        CHECK_EQ(state.FirstVisibleItemIndex(), 28);
        const auto& visible = state.LayoutInfo().visibleItemsInfo;
        CHECK(visible.size() == 3 && visible.front().index == 28 && visible.back().index == 30);
    }
    {
        // withIndex0_scrollToEnd_isScrolledToEnd: a request made while the items are declared
        // applies when they change, not on every scroll.
        Harness h;
        LazyListState state;
        h.Run([&] {
            LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
                s.Items(16, [](int) { Box(SizeMod(Modifier{}, Dp(40), Dp(40))); }, [](int i) { return rt::Key(i); });
                rt::Observation::Untracked([&] { state.RequestScrollToItem(0); });
            });
        });
        std::int64_t t = 0;
        h.Touch(PointerEventType::Press, 50, 95, true, t);
        for (int i = 1; i <= 5; ++i) h.Touch(PointerEventType::Move, 50, 95 - 18.0f * float(i), true, t += 8);
        h.Touch(PointerEventType::Release, 50, 5, false, t += 1);
        h.Frames(240);
        CHECK(state.FirstVisibleItemIndex() != 0);
        const auto& visible = state.LayoutInfo().visibleItemsInfo;
        CHECK(!visible.empty() && visible.back().index == 15);
    }
}

TEST(LazyLayoutInfoDescribesTheViewportWithoutItems) {
    // LazyListLayoutInfoTest.emptyContent / viewportOffsetsAndSizeAreCorrectWithContentPadding:
    // a 45 high list, 10 before and 15 after the content (swapped when reversed: the padding
    // values name the top and bottom).
    for (const bool reverse : { false, true }) {
        for (const int items : { 0, 4 }) {
            Harness h;
            LazyListState state;
            LazyListOptions options;
            options.reverseLayout = reverse;
            options.contentPadding.top = Dp(reverse ? 15 : 10);
            options.contentPadding.bottom = Dp(reverse ? 10 : 15);
            h.Run([&] {
                Column(Modifier{}, [&] {   // loose constraints: the list takes its own size
                    LazyColumn(SizeMod(Modifier{}, Dp(90), Dp(45)), state, [&](LazyListScope& s) {
                        s.Items(items, [](int) { Box(SizeMod(Modifier{}, Dp(45), Dp(45))); });
                    }, options);
                });
            });
            const auto& info = state.LayoutInfo();
            CHECK_EQ(info.viewportStartOffset, -10);
            CHECK_EQ(info.viewportEndOffset, 45 - 10);
            CHECK_EQ(info.beforeContentPadding, 10);
            CHECK_EQ(info.afterContentPadding, 15);
            CHECK(info.viewportSize == (IntSize{ 90, 45 }));
            CHECK_EQ(info.reverseLayout, reverse);
            CHECK_EQ(info.totalItemsCount, items);
        }
    }
    // Grids and pagers too.
    Harness h;
    LazyGridState grid;
    LazyStaggeredGridState staggered;
    PagerState pager(0, 0, [] { return 0; });
    h.Run([&] {
        Column(Modifier{}, [&] {
            LazyVerticalGrid(SizeMod(Modifier{}, Dp(90), Dp(40)), GridCells::Fixed(2), grid, [](LazyGridScope&) {});
            HorizontalPager(SizeMod(Modifier{}, Dp(80), Dp(40)), pager, [](int) {});
            LazyVerticalStaggeredGrid(SizeMod(Modifier{}, Dp(70), Dp(20)), GridCells::Fixed(2), staggered, [](LazyStaggeredGridScope&) {});
        });
    });
    CHECK(grid.LayoutInfo().viewportSize == (IntSize{ 90, 40 }));
    CHECK_EQ(grid.LayoutInfo().viewportEndOffset, 40);
    CHECK(pager.LayoutInfo().viewportSize == (IntSize{ 80, 40 }));
    CHECK_EQ(pager.LayoutInfo().viewportEndOffset, 80);
    CHECK(staggered.LayoutInfo().viewportSize == (IntSize{ 70, 20 }));
    CHECK_EQ(staggered.LayoutInfo().viewportEndOffset, 20);
}

TEST(LazyLayoutInfoOffsetsForSmallContentAndSmallScrolls) {
    // LazyListLayoutInfoTest.viewportOffsetsSmallContentReverseArrangement: four 10 high items
    // arranged at the far end of a 50 high list start one item in, either way round.
    for (const bool reverse : { false, true }) {
        Harness h;
        LazyListState state;
        LazyListOptions options;
        options.reverseLayout = reverse;
        options.arrangement = reverse ? Arrangement::Top() : Arrangement::Bottom();
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(50), Dp(50)), state, [](LazyListScope& s) {
                    s.Items(4, [](int) { Box(SizeMod(Modifier{}, Dp(10), Dp(10))); });
                }, options);
            });
        });
        const auto& info = state.LayoutInfo();
        CHECK_EQ(info.viewportStartOffset, 0);
        CHECK_EQ(info.viewportEndOffset, 50);
        CHECK_EQ(int(info.visibleItemsInfo.size()), 4);
        for (std::size_t i = 0; i < info.visibleItemsInfo.size(); ++i) {
            CHECK_EQ(info.visibleItemsInfo[i].index, int(i));
            CHECK_EQ(info.visibleItemsInfo[i].offset, 10 + 10 * int(i));
        }
    }
    // snapshotFlowIsNotifiedAboutNewOffsetOnSmallScrolls: a 1 px scroll is a new layout info.
    for (const bool reverse : { false, true }) {
        Harness h;
        LazyListState state;
        LazyListOptions options;
        options.reverseLayout = reverse;
        int firstOffset = 0;
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(15), Dp(15)), state, [](LazyListScope& s) {
                    s.Items(100, [](int) { Box(SizeMod(Modifier{}, Dp(10), Dp(10))); });
                }, options);
            });
        });
        rt::Job collect = rt::Launch(rt::Dispatcher::Main(), rt::SnapshotFlow<int>([&] {
            const auto& v = state.LayoutInfo().visibleItemsInfo;
            return v.empty() ? 0 : v.front().offset;
        }).Collect([&](const int& o) { firstOffset = o; }));
        h.Frames(2);
        state.ConsumeScrollDelta(1);
        h.Pump();
        rt::Observation::ApplyChanges();   // the frame loop's apply: snapshot flows see the layout
        rt::Dispatcher::Main().RunPending();
        CHECK_EQ(firstOffset, -1);
    }
}

TEST(LazyListWithTheLargestItemCount) {
    // LazyListTest.maxIntElements / maxIntElements_withKey_startInMiddle.
    {
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state(std::numeric_limits<int>::max() - 3, 0);
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(15), Dp(45)), state, [&](LazyListScope& s) {
                    s.Items(std::numeric_limits<int>::max(), [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(15), Dp(15)), nodes, i)); });
                });
            });
        });
        constexpr int M = std::numeric_limits<int>::max();
        CHECK(nodes.count(M - 3) && nodes[M - 3]->PositionInRoot().y == 0.0f);
        CHECK(nodes.count(M - 1) && nodes[M - 1]->PositionInRoot().y == 30.0f);
        CHECK(nodes.count(0) == 0);
    }
    {
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state(std::numeric_limits<int>::max() / 2, 0);
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(15), Dp(15)), state, [&](LazyListScope& s) {
                    s.Items(std::numeric_limits<int>::max(), [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(15), Dp(15)), nodes, i)); },
                            [](int i) { return rt::Key(i); });
                });
            });
        });
        constexpr int Mid = std::numeric_limits<int>::max() / 2;
        CHECK(nodes.count(Mid) && nodes[Mid]->PositionInRoot().y == 0.0f);
        state.ConsumeScrollDelta(20);
        h.Pump();
        CHECK_EQ(state.FirstVisibleItemIndex(), Mid + 1);
    }
}

TEST(LazyListRejectsANegativeItemCount) {
    // LazyListTest.passingNegativeItemsCountIsNotAllowed: IllegalArgumentException.
    Harness h;
    LazyListState state;
    bool thrown = false;
    h.Run([&] {
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
            try { s.Items(-1, [](int) { Box(Modifier{}); }); } catch (const std::invalid_argument&) { thrown = true; }
        });
    });
    CHECK(thrown);
}

TEST(LazyListWithAZeroSizedFirstItem) {
    // LazyListTest.withZeroSizedFirstItem_shouldNotConsumedDrag / _shouldKeepItemOnSizeChange.
    std::map<int, LayoutNode*> nodes;
    Harness h;
    LazyListState state;
    rt::State<float> firstSize{ 0.0f };
    LazyListOptions options;
    options.contentPadding = { Dp(10), Dp(10), Dp(10), Dp(10) };
    h.Run([&] {
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
            s.Item([&] { Box(Sink(SizeMod(Modifier{}, Dp(firstSize.Get()), Dp(firstSize.Get())), nodes, -1)); });
            s.Items(10, [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(100), Dp(20)), nodes, i)); });
        }, options);
    });
    CHECK_EQ(state.ConsumeScrollDelta(-30), 0.0f);   // at the top: nothing to scroll back to
    h.Pump();
    CHECK_EQ(state.FirstVisibleItemIndex(), 0);
    CHECK_EQ(state.FirstVisibleItemScrollOffset(), 0);
    firstSize.Set(20);
    h.Pump();
    CHECK(nodes.count(-1) == 1);
    CHECK_EQ(nodes[-1]->PositionInRoot().y, 10.0f);   // shown, after the padding
    CHECK_EQ(nodes[0]->PositionInRoot().y, 30.0f);
}

TEST(LazyListPlacesItemsInTheBeforeContentPadding) {
    // LazyListMeasure: items in the before padding are composed and placed, while the state's
    // position skips them. 20 high items, 10 of padding above, scrolled by 25: item 0 ends 5 px
    // into the padding.
    std::map<int, LayoutNode*> nodes;
    Harness h;
    LazyListState state;
    LazyListOptions options;
    options.contentPadding.top = Dp(10);
    h.Run([&] {
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
            s.Items(20, [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(100), Dp(20)), nodes, i)); });
        }, options);
    });
    state.ConsumeScrollDelta(25);
    h.Pump();
    CHECK_EQ(state.FirstVisibleItemIndex(), 1);
    CHECK_EQ(state.FirstVisibleItemScrollOffset(), 5);
    CHECK(nodes.count(0) == 1);
    if (nodes.count(0)) CHECK_EQ(nodes[0]->PositionInRoot().y, -15.0f);
    CHECK_EQ(state.LayoutInfo().visibleItemsInfo.front().index, 0);
    // Back by 5: item 0 still in the padding; by 30 more: at the top again.
    state.ConsumeScrollDelta(-5);
    h.Pump();
    CHECK_EQ(state.FirstVisibleItemIndex(), 1);
    CHECK_EQ(state.FirstVisibleItemScrollOffset(), 0);
    state.ConsumeScrollDelta(-30);
    h.Pump();
    CHECK_EQ(state.FirstVisibleItemIndex(), 0);
    CHECK_EQ(state.FirstVisibleItemScrollOffset(), 0);
    CHECK_EQ(nodes[0]->PositionInRoot().y, 10.0f);
}

TEST(LazyListPaddingLargerThanTheList) {
    // LazyListsContentPaddingTest.totalPaddingLargerParentSize_*: 30 high items, 30 of padding at
    // each end of a 45 high list.
    struct Case { const char* name; kiln::Function<void(LazyListState&)> act; int index, offset;
                  std::vector<std::pair<int, int>> visible; std::map<int, float> at; std::vector<int> absent; };
    const std::vector<Case> cases{
        { "initialState", [](LazyListState&) {}, 0, 0, { { 0, 0 } }, { { 0, 30.0f } }, { 1 } },
        { "scrollByPadding", [](LazyListState& s) { s.ConsumeScrollDelta(30); }, 1, 0, { { 0, -30 }, { 1, 0 } }, { { 0, 0.0f }, { 1, 30.0f } }, {} },
        { "scrollToLastItem", [](LazyListState& s) { s.ScrollToItem(3); }, 3, 0, { { 2, -30 }, { 3, 0 } }, { { 2, 0.0f }, { 3, 30.0f } }, { 1 } },
        { "scrollToLastItemByDelta", [](LazyListState& s) { s.ConsumeScrollDelta(90); }, 3, 0, { { 2, -30 }, { 3, 0 } }, { { 2, 0.0f }, { 3, 30.0f } }, { 1 } },
        { "scrollTillTheEnd", [](LazyListState& s) { s.ConsumeScrollDelta(135); }, 3, 45, { { 3, -45 } }, { { 3, -15.0f } }, { 2 } },
    };
    // eachPaddingLargerParentSize_*: 60 of padding at each end.
    const std::vector<Case> each{
        { "each initialState", [](LazyListState&) {}, 0, 0, { { 0, 0 } }, {}, {} },
        { "each scrollByPadding", [](LazyListState& s) { s.ConsumeScrollDelta(60); }, 2, 0, { { 0, -60 }, { 1, -30 }, { 2, 0 } },
          { { 0, 0.0f }, { 1, 30.0f } }, {} },
        { "each scrollToLastItem", [](LazyListState& s) { s.ScrollToItem(3); }, 3, 0, { { 1, -60 }, { 2, -30 }, { 3, 0 } },
          { { 1, 0.0f }, { 2, 30.0f } }, {} },
        { "each scrollToLastItemByDelta", [](LazyListState& s) { s.ConsumeScrollDelta(90); }, 3, 0, { { 1, -60 }, { 2, -30 }, { 3, 0 } },
          { { 1, 0.0f }, { 2, 30.0f } }, {} },
        { "each scrollTillTheEnd", [](LazyListState& s) { s.ConsumeScrollDelta(195); }, 3, 105, { { 3, -105 } }, {}, {} },
    };
    std::vector<std::pair<const Case*, int>> all;
    for (const auto& c : cases) all.emplace_back(&c, 30);
    for (const auto& c : each) all.emplace_back(&c, 60);
    for (const auto& [cp, padding] : all) {
        const Case& c = *cp;
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        LazyListOptions options;
        options.contentPadding.top = options.contentPadding.bottom = Dp(float(padding));
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(45), Dp(45)), state, [&](LazyListScope& s) {
                    s.Items(4, [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(30), Dp(30)), nodes, i)); });
                }, options);
            });
        });
        c.act(state);
        h.Pump();
        if (state.FirstVisibleItemIndex() != c.index || state.FirstVisibleItemScrollOffset() != c.offset)
            std::fprintf(stderr, "%s: position %d/%d\n", c.name, state.FirstVisibleItemIndex(), state.FirstVisibleItemScrollOffset());
        CHECK_EQ(state.FirstVisibleItemIndex(), c.index);
        CHECK_EQ(state.FirstVisibleItemScrollOffset(), c.offset);
        const auto& info = state.LayoutInfo().visibleItemsInfo;
        std::vector<std::pair<int, int>> visible;
        for (const auto& v : info) visible.emplace_back(v.index, v.offset);
        if (visible != c.visible) {
            std::fprintf(stderr, "%s: visible", c.name);
            for (auto [i, o] : visible) std::fprintf(stderr, " %d@%d", i, o);
            std::fprintf(stderr, "\n");
        }
        CHECK(visible == c.visible);
        for (const auto& [i, y] : c.at) CHECK(nodes.count(i) && nodes[i]->PositionInRoot().y == y);
        for (int i : c.absent) CHECK(nodes.count(i) == 0);
    }
}

TEST(LazyListReversedWithContentPadding) {
    // LazyListsContentPaddingTest.contentPaddingAndReverseLayout / contentLargePaddingAndReverseLayout:
    // 20 high items in a 60 high reversed list; the padding values name the top and bottom.
    for (const int bottom : { 10, 40 }) {
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        LazyListOptions options;
        options.reverseLayout = true;
        options.contentPadding.top = Dp(40);
        options.contentPadding.bottom = Dp(float(bottom));
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(20), Dp(60)), state, [&](LazyListScope& s) {
                    s.Items(3, [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(20), Dp(20)), nodes, i)); });
                }, options);
            });
        });
        if (bottom == 10) {
            CHECK(nodes.count(0) && nodes[0]->PositionInRoot().y == 30.0f);
            CHECK(nodes.count(1) && nodes[1]->PositionInRoot().y == 10.0f);
            CHECK(nodes.count(2) && nodes[2]->PositionInRoot().y == -10.0f);   // partly visible
        } else {
            CHECK(nodes.count(0) && nodes[0]->PositionInRoot().y == 0.0f);
            CHECK(nodes.count(1) == 0);
        }
        state.ConsumeScrollDelta(bottom == 10 ? 50.0f : 100.0f);   // to the top
        h.Pump();
        CHECK(nodes.count(2) && nodes[2]->PositionInRoot().y == 40.0f);
    }
}

TEST(LazyListAnimateScrollToItemLandsWithoutOvershoot) {
    // LazyListTest.animateScrollToItemDoesNotScrollPastItem / animateScrollToTheLastItemWhen
    // ItemsAreLargerThenTheScreen / scrollingByExactlyTheItemSize_switchesTheFirstVisibleItem.
    {
        Harness h;
        LazyListState state;
        int target = 0;
        bool reverse = false, overshot = false;
        h.Run([&] {
            LazyColumn(FillMax(Modifier{}, Axis::Both), state, [](LazyListScope& s) {
                s.Items(2500, [](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(100))); });
            });
            const int first = state.FirstVisibleItemIndex();
            if (reverse ? first < target : first > target) overshot = true;
        });
        auto run = [&](int t) {
            target = t;
            rt::Job job = rt::Launch(rt::Dispatcher::Main(), state.AnimateScrollToItem(t));
            for (int i = 0; i < 600 && job.Active(); ++i) h.Frames(1);
            CHECK_EQ(state.FirstVisibleItemIndex(), t);
            CHECK_EQ(state.FirstVisibleItemScrollOffset(), 0);
        };
        for (int t : { 500, 800, 1500, 1600, 1800 }) run(t);
        reverse = true;
        for (int t : { 1600, 1500, 800, 500, 0 }) run(t);
        CHECK(!overshot);
    }
    {
        Harness h;
        LazyListState state;
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(100), Dp(60)), state, [](LazyListScope& s) {
                    s.Items(20, [](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(90))); });
                });
            });
        });
        for (int start : { 0, 5, 12 }) {
            state.ScrollToItem(start);
            rt::Job job = rt::Launch(rt::Dispatcher::Main(), state.AnimateScrollToItem(19));
            for (int i = 0; i < 600 && job.Active(); ++i) h.Frames(1);
            CHECK_EQ(state.FirstVisibleItemIndex(), 19);
            CHECK_EQ(state.FirstVisibleItemScrollOffset(), 0);
        }
    }
    {
        Harness h;
        LazyListState state;
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(30), Dp(90)), state, [](LazyListScope& s) {
                    s.Items(5, [](int) { Box(SizeMod(Modifier{}, Dp(30), Dp(30))); });
                });
            });
        });
        state.ConsumeScrollDelta(30);
        h.Pump();
        CHECK_EQ(state.FirstVisibleItemIndex(), 1);
        CHECK_EQ(state.FirstVisibleItemScrollOffset(), 0);
    }
}

TEST(LazyListCountChangesBeforeAScroll) {
    // LazyListTest.changeItemsCountAndScrollImmediately: the jump sees the new count (on the
    // next measure here: the items come from composition), never an index past it.
    {
        Harness h;
        LazyListState state;
        rt::State<int> count{ 100 };
        std::vector<int> composed;
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(100), Dp(10)), state, [&](LazyListScope& s) {
                    s.Items(count.Get(), [&](int i) { composed.push_back(i); Box(SizeMod(Modifier{}, Dp(20), Dp(20))); });
                });
            });
        });
        composed.clear();
        count.Set(10);
        state.ScrollToItem(50);
        h.Pump();   // the jump resolves against the new count
        for (int i : composed) CHECK(i < 10);
        CHECK_EQ(state.FirstVisibleItemIndex(), 9);
    }
    {
        // scroll_makeListSmaller_scroll: no crash, and the first item shows again.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        rt::State<int> count{ 100 };
        h.Run([&] {
            LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
                s.Items(count.Get(), [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(10), Dp(10)), nodes, i)); });
            });
        });
        state.ConsumeScrollDelta(300);
        h.Pump();
        count.Set(11);
        h.Pump();
        state.ConsumeScrollDelta(-10);
        h.Pump();
        CHECK(nodes.count(0) == 1);
        if (nodes.count(0)) CHECK_EQ(nodes[0]->PositionInRoot().y, 0.0f);
    }
}

TEST(LazyListScrollsToAnItemAddedJustBefore) {
    // Adding an item and scrolling to it at once (upstream's item provider is derived state, so
    // the jump sees the new item; here the jump must not resolve against the old items).
    Harness h;
    LazyListState state;
    rt::State<int> count{ 20 };
    h.Run([&] {
        LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
            s.Items(count.Get(), [](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(10))); }, [](int i) { return rt::Key(i + 1); });
        });
    });
    count.Set(21);
    state.ScrollToItem(20);
    h.Frames(2);
    const auto& visible = state.LayoutInfo().visibleItemsInfo;
    CHECK(!visible.empty() && visible.back().index == 20);
}

// calculateDistanceToDesiredSnapPosition gets the item's index and the number of items.
TEST(CustomSnapPositionsKnowTheItemAndTheCount) {
    LazyListState* list = nullptr;
    LazyGridState* grid = nullptr;
    int count = 0;
    Harness h;
    h.Run([&] {
        Row(Modifier{}, [&] {
            list = &RememberLazyListState(2, 10);
            LazyColumn(SizeMod(Modifier{}, Dp(100), Dp(100)), *list, [](LazyListScope& s) { s.Items(20, [](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(40))); }); });
            grid = &RememberLazyGridState(2, 10);
            LazyVerticalGrid(SizeMod(Modifier{}, Dp(100), Dp(100)), GridCells::Fixed(1), *grid, [](LazyGridScope& s) { s.Items(20, [](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(40))); }); });
        });
    });
    const auto position = SnapPosition::Custom([&](const SnapPosition::Item& it) { count = it.count; return it.index == 3 ? 20 : 5; });
    for (const auto& provider : { MakeSnapLayoutInfoProvider(*list, position), MakeSnapLayoutInfoProvider(*grid, position) }) {
        count = 0;
        CHECK_EQ(provider->CalculateSnapOffset(0), 10.0f);
        CHECK_EQ(provider->CalculateSnapOffset(1000), 10.0f);
        CHECK_EQ(provider->CalculateSnapOffset(-1000), -15.0f);
        CHECK_EQ(count, 20);
    }
}

// A header held at the top is not among what a list snaps to.
TEST(ListsDoNotSnapToAPinnedHeader) {
    LazyListState* list = nullptr;
    Harness h;
    h.Run([&] {
        list = &RememberLazyListState(2, 10);
        LazyColumn(SizeMod(Modifier{}, Dp(100), Dp(100)), *list, [](LazyListScope& s) {
            s.StickyHeader([](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(40))); });
            s.Items(20, [](int) { Box(SizeMod(Modifier{}, Dp(100), Dp(40))); });
        });
    });
    CHECK(list->LayoutInfo().visibleItemsInfo.front().pinned);
    CHECK_EQ(MakeSnapLayoutInfoProvider(*list, SnapPosition::Start())->CalculateSnapOffset(-1000), -10.0f);
}

TEST(LazyListScrollBeforeAttachAndDataShrinking) {
    {
        // LazyListTest.scrollByOnInitiallyNotAttachedState: the scroll applies once laid out.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        rt::State<bool> shown{ false };
        h.Run([&] {
            if (shown.Get())
                LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
                    s.Items(20, [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(100), Dp(30)), nodes, i)); });
                });
        });
        rt::Job job = rt::Launch(rt::Dispatcher::Main(), state.Scroll([](const ScrollScope& s) -> rt::Task<> { s.ScrollBy(30); co_return; }));
        rt::Dispatcher::Main().RunPending();
        CHECK(job.Active());   // waits for the first layout
        shown.Set(true);
        h.Pump();
        rt::Dispatcher::Main().RunPending();   // the first layout wakes the waiting scroll
        h.Pump();
        CHECK(!job.Active());
        CHECK(nodes.count(1) && nodes[1]->PositionInRoot().y == 0.0f);
    }
    for (const bool few : { false, true }) {
        // whenNotAnymoreAvailableItemWasDisplayed / whenFewDisplayedItemsWereRemoved.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        rt::State<int> count{ few ? 10 : 30 };
        h.Run([&] {
            LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
                s.Items(count.Get(), [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(100), Dp(20)), nodes, i + 1)); },
                        [](int i) { return rt::Key(i + 1); });
            });
        });
        state.ConsumeScrollDelta(few ? 100.0f : 300.0f);
        h.Pump();
        count.Set(few ? 8 : 10);
        h.Pump();
        const int top = few ? 4 : 6;
        CHECK(nodes.count(top) && nodes[top]->PositionInRoot().y == 0.0f);
    }
    {
        // increasingConstraintsWhenParentMaxSizeIsUsed_correctlyMaintainsThePosition.
        Harness h;
        LazyListState state(1, 10);
        rt::State<int> size{ 50 };
        h.Run([&] {
            Column(Modifier{}, [&] {
                const float px = float(size.Get());
                LazyColumn(SizeMod(Modifier{}, Dp(px), Dp(px)), state, [](LazyListScope& s) {
                    s.Items(3, [](int) { Box(FillParentMaxSize(Modifier{})); });
                });
            });
        });
        size.Set(90);
        h.Pump();
        CHECK_EQ(state.FirstVisibleItemIndex(), 1);
        CHECK_EQ(state.FirstVisibleItemScrollOffset(), 10);
    }
}

TEST(LazyListAsyncItemsZeroSizedFirstAndCrossAxis) {
    {
        // LazyListTest.initialScrollPositionIsCorrectWhenItemsAreLoadedAsynchronously.
        Harness h;
        LazyListState state(2, 10);
        rt::State<int> count{ 0 };
        h.Run([&] {
            LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
                s.Items(count.Get(), [](int) { Box(SizeMod(Modifier{}, Dp(20), Dp(20))); });
            });
        });
        count.Set(100);
        h.Pump();
        CHECK_EQ(state.FirstVisibleItemIndex(), 2);
        CHECK_EQ(state.FirstVisibleItemScrollOffset(), 10);
    }
    {
        // withZeroSizedFirstItem_shouldNotConsumedDrag / _shouldKeepItemOnSizeChange.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        rt::State<float> first{ 0 };
        LazyListOptions options;
        options.contentPadding = PaddingValues{ Dp(10), Dp(10), Dp(10), Dp(10) };
        h.Run([&] {
            LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
                s.Item([&] { Box(Sink(SizeMod(Modifier{}, Dp(first.Get()), Dp(first.Get())), nodes, 0)); });
                s.Items(10, [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(80), Dp(15)), nodes, i + 1)); });
            }, options);
        });
        CHECK_EQ(state.ConsumeScrollDelta(-30), 0.0f);   // already at the top
        h.Pump();
        CHECK_EQ(state.FirstVisibleItemIndex(), 0);
        first.Set(20);
        h.Pump();
        CHECK(nodes.count(0) && nodes[0]->PositionInRoot().y == 10.0f);
        CHECK(nodes.count(1) && nodes[1]->PositionInRoot().y == 30.0f);
    }
    {
        // notVisibleAnymoreItemNotAffectingCrossAxisSize: the list wraps the visible items only.
        int width = -1;
        Harness h;
        LazyListState state;
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(OnPlaced(Height(Modifier{}, Dp(29)), [&](const LayoutCoordinates& c) { width = c.Size().width; }), state, [](LazyListScope& s) {
                    s.Items(2, [](int i) { Box(i == 0 ? SizeMod(Modifier{}, Dp(30), Dp(29)) : SizeMod(Modifier{}, Dp(20), Dp(30))); });
                });
            });
        });
        state.ConsumeScrollDelta(30);
        h.Pump();
        CHECK_EQ(width, 20);
    }
}

TEST(LazyListEmptiedMissingItemsAndParentResize) {
    {
        // LazyListTest.whenItemsBecameEmpty: zero sized, no children placed.
        int w = -1, h2 = -1;
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        rt::State<int> count{ 10 };
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(OnPlaced(SizeIn(Modifier{}, Dp::Unspecified(), Dp::Unspecified(), Dp(100), Dp(100)),
                                    [&](const LayoutCoordinates& c) { w = c.Size().width; h2 = c.Size().height; }),
                           state, [&](LazyListScope& s) {
                    s.Items(count.Get(), [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(20), Dp(20)), nodes, i)); });
                });
            });
        });
        state.ConsumeScrollDelta(20);
        h.Pump();
        count.Set(0);
        h.Pump();
        CHECK_EQ(w, 0);
        CHECK_EQ(h2, 0);
        CHECK(nodes.empty());   // the sink drops detached nodes
    }
    {
        // withMissingItems: an item that emits nothing is skipped over by scrollToItem.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(30), Dp(31)), state, [&](LazyListScope& s) {
                    s.Items(4, [&](int i) { if (i != 1) Box(Sink(SizeMod(Modifier{}, Dp(30), Dp(30)), nodes, i)); });
                });
            });
        });
        CHECK(nodes.count(0) && nodes[0]->PositionInRoot().y == 0.0f);
        CHECK(nodes.count(2) && nodes[2]->PositionInRoot().y == 30.0f);
        state.ScrollToItem(1);
        h.Pump();
        CHECK(nodes.count(2) && nodes[2]->PositionInRoot().y == 0.0f);
        CHECK(nodes.count(3) && nodes[3]->PositionInRoot().y == 30.0f);
    }
    {
        // itemFillingParentSizeParentResized.
        int size = -1;
        Harness h;
        LazyListState state;
        rt::State<float> parent{ 50 };
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(parent.Get()), Dp(parent.Get())), state, [&](LazyListScope& s) {
                    s.Items(1, [&](int) { Box(OnPlaced(FillParentMaxSize(Modifier{}), [&](const LayoutCoordinates& c) { size = c.Size().width * 1000 + c.Size().height; })); });
                });
            });
        });
        CHECK_EQ(size, 50050);
        parent.Set(80);
        h.Pump();
        CHECK_EQ(size, 80080);
    }
}

TEST(LazyListEffectScrollsDisabledUserScrollAndTopEdge) {
    {
        // LazyListTest.scrollInLaunchedEffect.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        h.Run([&] {
            LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
                s.Items(20, [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(100), Dp(30)), nodes, i)); });
            });
            rt::Composition::Current()->LaunchedEffect(rt::Keys(1), [&]() -> rt::Task<> { state.ScrollToItem(10); co_return; });
        });
        rt::Dispatcher::Main().RunPending();
        h.Pump();
        CHECK(nodes.count(10) && nodes[10]->PositionInRoot().y == 0.0f);
    }
    {
        // programmaticScrollingIsAllowedWhenUserScrollingIsDisabled.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        LazyListOptions options;
        options.userScrollEnabled = false;
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(30), Dp(90)), state, [&](LazyListScope& s) {
                    s.Items(5, [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(30), Dp(30)), nodes, i)); });
                }, options);
            });
        });
        rt::Job job = rt::Launch(rt::Dispatcher::Main(), state.Scroll([](const ScrollScope& s) -> rt::Task<> { s.ScrollBy(30); co_return; }));
        rt::Dispatcher::Main().RunPending();
        h.Pump();
        CHECK(nodes.count(1) && nodes[1]->PositionInRoot().y == 0.0f);
    }
    {
        // tryToScrollBackwardWhenAlreadyOnTop / itemStillVisibleAfterOverscrollIsAffectingCrossAxisSize.
        int width = -1;
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(OnPlaced(Height(Modifier{}, Dp(52)), [&](const LayoutCoordinates& c) { width = c.Size().width; }), state,
                           [&](LazyListScope& s) {
                    s.Items(3, [&](int i) {
                        Box(Sink(i == 0 ? SizeMod(Modifier{}, Dp(30), Dp(15)) : SizeMod(Modifier{}, Dp(20), Dp(i == 1 ? 15.0f : 30.0f)), nodes, i));
                    });
                });
            });
        });
        CHECK_EQ(state.ConsumeScrollDelta(-50), 0.0f);
        h.Pump();
        CHECK(nodes.count(0) && nodes[0]->PositionInRoot().y == 0.0f);
        state.ConsumeScrollDelta(30);   // only 8 px remain: item 0 stays partly visible
        h.Pump();
        CHECK_EQ(width, 30);
    }
    {
        // maxIntElements_withKey_startInMiddle.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state(INT_MAX / 2);
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(15), Dp(15)), state, [&](LazyListScope& s) {
                    s.Items(INT_MAX, [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(15), Dp(15)), nodes, i)); }, [](int i) { return rt::Key(i); });
                });
            });
        });
        CHECK(nodes.count(INT_MAX / 2) && nodes[INT_MAX / 2]->PositionInRoot().y == 0.0f);
    }
}

TEST(LazyListContentPaddingScrolling) {
    // LazyListsContentPaddingTest: 20 px items, 30 px main axis padding, an 80 px list.
    struct Fixture {
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        Fixture() {
            LazyListOptions options;
            options.contentPadding = PaddingValues{ Dp(0), Dp(30), Dp(0), Dp(30) };
            h.Run([this, options] {
                Column(Modifier{}, [&] {
                    LazyColumn(SizeMod(Modifier{}, Dp(20), Dp(80)), state, [&](LazyListScope& s) {
                        s.Items(4, [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(20), Dp(20)), nodes, i)); });
                    }, options);
                });
            });
        }
        void By(float px) { state.ConsumeScrollDelta(px); h.Pump(); }
        float Y(int i) { return nodes.count(i) ? nodes[i]->PositionInRoot().y : -999.0f; }
        bool At(int index, int offset) { return state.FirstVisibleItemIndex() == index && state.FirstVisibleItemScrollOffset() == offset; }
    };
    {
        // scrollForwardItemWithinStartPaddingDisplayed.
        Fixture f;
        CHECK_EQ(f.Y(0), 30.0f);
        CHECK_EQ(f.Y(1), 50.0f);
        CHECK_EQ(f.Y(2), 70.0f);
        f.By(30);
        CHECK(f.At(1, 10));
        CHECK_EQ(f.Y(0), 0.0f);
        CHECK_EQ(f.Y(3), 60.0f);
    }
    {
        // scrollBackwardItemWithinStartPaddingDisplayed.
        Fixture f;
        f.By(60);
        f.By(-30);
        CHECK(f.At(1, 10));
        CHECK_EQ(f.Y(0), 0.0f);
        CHECK_EQ(f.Y(3), 60.0f);
    }
    {
        // scrollForwardTillTheEnd: then nothing more to scroll.
        Fixture f;
        f.By(60);
        CHECK(f.At(3, 0));
        CHECK_EQ(f.Y(1), -10.0f);
        CHECK_EQ(f.Y(3), 30.0f);
        CHECK_EQ(f.state.ConsumeScrollDelta(10), 0.0f);
        f.h.Pump();
        CHECK(f.At(3, 0));
        CHECK_EQ(f.Y(3), 30.0f);
    }
    {
        // scrollForwardTillTheEndAndABitBack.
        Fixture f;
        f.By(60);
        f.By(-10);
        CHECK(f.At(2, 10));
        CHECK_EQ(f.Y(1), 0.0f);
        CHECK_EQ(f.Y(3), 40.0f);
    }
    {
        // contentPaddingIsApplied / contentPaddingIsNotAffectingScrollPosition: one item, 20 px
        // main axis and 5 px cross axis padding, in a 40 px square.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        LazyListOptions options;
        options.contentPadding = PaddingValues{ Dp(5), Dp(20), Dp(5), Dp(20) };
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(40), Dp(40)), state, [&](LazyListScope& s) {
                    s.Items(1, [&](int i) { Box(Sink(Height(FillParentMaxWidth(Modifier{}), Dp(20)), nodes, i)); });
                }, options);
            });
        });
        CHECK(nodes.count(0));
        if (nodes.count(0)) {
            CHECK_EQ(nodes[0]->PositionInRoot().x, 5.0f);
            CHECK_EQ(nodes[0]->PositionInRoot().y, 20.0f);
            CHECK_EQ(nodes[0]->Size().width, 30);
        }
        CHECK_EQ(state.FirstVisibleItemScrollOffset(), 0);
        state.ConsumeScrollDelta(20);
        h.Pump();
        CHECK_EQ(state.FirstVisibleItemIndex(), 0);
        CHECK_EQ(state.FirstVisibleItemScrollOffset(), 20);
        if (nodes.count(0)) CHECK_EQ(nodes[0]->PositionInRoot().y, 0.0f);
    }
}

TEST(LazyListContentPaddingWrapOverscrollAndRtl) {
    const PaddingValues uneven{ Dp(2), Dp(4), Dp(6), Dp(8) };
    for (const int items : { 1, 0 }) {
        // LazyListsContentPaddingTest.contentPaddingAndWrapContent / contentPaddingAndNoContent /
        // contentPaddingAndZeroSizedItem: the list wraps its items plus the padding.
        std::map<int, LayoutNode*> nodes;
        int size = -1;
        Harness h;
        LazyListState state;
        LazyListOptions options;
        options.contentPadding = uneven;
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(OnPlaced(Modifier{}, [&](const LayoutCoordinates& c) { size = c.Size().width * 1000 + c.Size().height; }), state,
                           [&](LazyListScope& s) {
                    s.Items(items, [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(20), Dp(20)), nodes, i)); });
                }, options);
            });
        });
        if (items) {
            CHECK(nodes.count(0) && nodes[0]->PositionInRoot().x == 2.0f && nodes[0]->PositionInRoot().y == 4.0f);
            CHECK_EQ(size, 28 * 1000 + 32);
        } else {
            CHECK_EQ(size, 8 * 1000 + 12);
        }
    }
    {
        // overscrollWithContentPadding: 20 px pages, 5 px padding; scrolled past the end.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        LazyListOptions options;
        options.contentPadding = PaddingValues{ Dp(0), Dp(5), Dp(0), Dp(5) };
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(30), Dp(30)), state, [&](LazyListScope& s) {
                    s.Items(2, [&](int i) { Box(Sink(FillParentMaxSize(Modifier{}), nodes, i)); });
                }, options);
            });
        });
        CHECK(nodes.count(0) && nodes[0]->PositionInRoot().y == 5.0f && nodes[0]->Size().height == 20);
        CHECK(nodes.count(1) && nodes[1]->PositionInRoot().y == 25.0f);
        state.ConsumeScrollDelta(27.5f);
        h.Pump();
        CHECK(nodes.count(1) && nodes[1]->PositionInRoot().y == 5.0f);
        CHECK(nodes.count(0) && nodes[0]->PositionInRoot().y == -15.0f);
    }
    for (const bool vertical : { true, false }) {
        // unevenPaddingWithRtl: start 20, end 8, 20 px items, a 40 px list. Positions relative
        // to the list (the RTL column puts the list at the right).
        std::map<int, LayoutNode*> nodes;
        int width = -1;
        float listX = 0;
        Harness h;
        LazyListState state;
        LazyListOptions options;
        options.contentPadding = PaddingValues{ Dp(20), Dp(0), Dp(8), Dp(0) };
        h.Run([&] {
            rt::Composition::Current()->Provide(ui::LocalLayoutDirection, ui::LayoutDirection::Rtl, [&] {
                Column(Modifier{}, [&] {
                    auto content = [&](LazyListScope& s) {
                        s.Items(4, [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(20), Dp(20)), nodes, i)); });
                    };
                    Modifier m = OnPlaced(vertical ? Height(Modifier{}, Dp(40)) : Width(Modifier{}, Dp(40)),
                                          [&](const LayoutCoordinates& c) { width = c.Size().width; listX = c.PositionInRoot().x; });
                    if (vertical) LazyColumn(m, state, content, options);
                    else LazyRow(m, state, content, options);
                });
            });
        });
        auto x = [&](int i) { return nodes.count(i) ? nodes[i]->PositionInRoot().x - listX : -999.0f; };
        auto y = [&](int i) { return nodes.count(i) ? nodes[i]->PositionInRoot().y : -999.0f; };
        if (vertical) {
            CHECK_EQ(y(0), 0.0f);
            CHECK_EQ(x(0), 8.0f);   // calculateLeftPadding(Rtl)
            CHECK_EQ(width, 48);
        } else {
            CHECK_EQ(x(0), 0.0f);   // the list width - the item - the right padding (start)
        }
        state.ConsumeScrollDelta(80);
        h.Pump();
        if (vertical) {
            CHECK_EQ(y(3), 20.0f);
            CHECK_EQ(x(3), 8.0f);
        } else {
            CHECK_EQ(x(3), 8.0f);
        }
    }
}

TEST(LazyListArrangements) {
    // LazyArrangementsTest: items of 10 and 8 px in a 50 px list that they do not fill.
    struct Case { bool vertical; bool rtl; bool reverse; std::optional<Arrangement> arrangement; int p0, p1; };
    const Case cases[] = {
        { true, false, false, std::nullopt, 0, 10 },                 // column_defaultArrangementIsTop
        { true, false, false, Arrangement::Center(), 16, 26 },
        { true, false, false, Arrangement::Bottom(), 32, 42 },
        { true, false, false, Arrangement::SpacedBy(Dp(5)), 0, 15 },
        { false, false, false, std::nullopt, 0, 10 },                // row_defaultArrangementIsStart
        { false, false, false, Arrangement::Center(), 16, 26 },
        { false, false, false, Arrangement::End(), 32, 42 },
        { false, false, false, Arrangement::SpacedBy(Dp(5)), 0, 15 },
        { false, true, false, Arrangement::Start(), 40, 32 },        // row_rtl_startArrangement
        { false, true, false, Arrangement::End(), 8, 0 },
        { false, true, false, Arrangement::SpacedBy(Dp(5)), 40, 27 },
        { true, false, true, std::nullopt, 40, 32 },                 // column_defaultArrangementIsBottomWithReverseLayout
        { false, false, true, std::nullopt, 40, 32 },                // row_defaultArrangementIsEndWithReverseLayout
    };
    for (const Case& k : cases) {
        std::map<int, LayoutNode*> nodes;
        float listStart = 0;
        Harness h;
        LazyListState state;
        LazyListOptions options;
        options.arrangement = k.arrangement;
        options.reverseLayout = k.reverse;
        h.Run([&] {
            auto body = [&] {
                Column(Modifier{}, [&] {
                    auto content = [&](LazyListScope& s) {
                        s.Items(2, [&](int i) { const float d = i == 0 ? 10.0f : 8.0f; Box(Sink(SizeMod(Modifier{}, Dp(d), Dp(d)), nodes, i)); });
                    };
                    Modifier m = OnPlaced(SizeMod(Modifier{}, Dp(50), Dp(50)), [&](const LayoutCoordinates& c) { listStart = k.vertical ? c.PositionInRoot().y : c.PositionInRoot().x; });
                    if (k.vertical) LazyColumn(m, state, content, options);
                    else LazyRow(m, state, content, options);
                });
            };
            if (k.rtl) rt::Composition::Current()->Provide(ui::LocalLayoutDirection, ui::LayoutDirection::Rtl, body);
            else body();
        });
        auto at = [&](int i) { return nodes.count(i) ? (k.vertical ? nodes[i]->PositionInRoot().y : nodes[i]->PositionInRoot().x) - listStart : -999.0f; };
        CHECK_EQ(at(0), float(k.p0));
        CHECK_EQ(at(1), float(k.p1));
    }
    {
        // column_whenArrangementChanges.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        rt::State<bool> bottom{ false };
        h.Run([&] {
            LazyListOptions options;
            options.arrangement = bottom.Get() ? Arrangement::Bottom() : Arrangement::Top();
            Column(Modifier{}, [&, options] {
                LazyColumn(SizeMod(Modifier{}, Dp(50), Dp(50)), state, [&](LazyListScope& s) {
                    s.Items(2, [&](int i) { const float d = i == 0 ? 10.0f : 8.0f; Box(Sink(SizeMod(Modifier{}, Dp(d), Dp(d)), nodes, i)); });
                }, options);
            });
        });
        CHECK(nodes.count(1) && nodes[1]->PositionInRoot().y == 10.0f);
        bottom.Set(true);
        h.Pump();
        CHECK(nodes.count(0) && nodes[0]->PositionInRoot().y == 32.0f);
        CHECK(nodes.count(1) && nodes[1]->PositionInRoot().y == 42.0f);
    }
}

TEST(LazyListSpacing) {
    auto list = [](Harness& h, LazyListState& state, std::map<int, LayoutNode*>& nodes, Modifier m, int items, float item, Dp spacing,
                   kiln::Function<void(const LayoutCoordinates&)> placed = {}) {
        LazyListOptions options;
        options.arrangement = Arrangement::SpacedBy(spacing);
        h.Run([&, m, items, item, options] {
            Column(Modifier{}, [&] {
                Modifier mm = placed ? OnPlaced(m, [&](const LayoutCoordinates& c) { placed(c); }) : m;
                LazyColumn(mm, state, [&](LazyListScope& s) {
                    s.Items(items, [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(item), Dp(item)), nodes, i)); });
                }, options);
            });
        });
    };
    {
        // LazyArrangementsTest.column_spacing_affects_wrap_content.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        int size = -1;
        list(h, state, nodes, Modifier{}, 2, 10, Dp(10), [&](const LayoutCoordinates& c) { size = c.Size().width * 1000 + c.Size().height; });
        CHECK_EQ(size, 10030);
    }
    {
        // column_spacing_scrolledToTheBottom.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        list(h, state, nodes, SizeMod(Modifier{}, Dp(35), Dp(35)), 3, 10, Dp(10));
        state.ConsumeScrollDelta(20);
        h.Pump();
        CHECK(nodes.count(1) && nodes[1]->PositionInRoot().y == 5.0f);
        CHECK(nodes.count(2) && nodes[2]->PositionInRoot().y == 25.0f);
    }
    for (const int by : { 34, 32 }) {
        // column_scrollingByExactlyTheItemSizePlusSpacer_switchesTheFirstVisibleItem / ...PlusHalfTheSpacer_staysOnTheSameItem.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        list(h, state, nodes, SizeMod(Modifier{}, Dp(30), Dp(90)), 5, 30, Dp(4));
        state.ConsumeScrollDelta(float(by));
        h.Pump();
        CHECK_EQ(state.FirstVisibleItemIndex(), by == 34 ? 1 : 0);
        CHECK_EQ(state.FirstVisibleItemScrollOffset(), by == 34 ? 0 : 32);
    }
    {
        // column_negativeSpacing_itemsVisible: items overlap by half; scrolling by half moves one.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        list(h, state, nodes, SizeMod(Modifier{}, Dp(10), Dp(10)), 100, 10, Dp(-5));
        CHECK(nodes.count(1) && nodes[1]->PositionInRoot().y == 5.0f);
        state.ConsumeScrollDelta(5);
        h.Pump();
        CHECK_EQ(state.FirstVisibleItemIndex(), 1);
        CHECK_EQ(state.FirstVisibleItemScrollOffset(), 0);
        CHECK(nodes.count(0) && nodes[0]->PositionInRoot().y == -5.0f);
        CHECK(nodes.count(1) && nodes[1]->PositionInRoot().y == 0.0f);
    }
    {
        // column_negativeSpacingLargerThanItem_itemsVisible.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state(2);
        list(h, state, nodes, SizeMod(Modifier{}, Dp(10), Dp(10)), 4, 10, Dp(-15));
        for (int i = 0; i < 4; ++i) CHECK(nodes.count(i) && nodes[i]->PositionInRoot().y == 0.0f);
        CHECK_EQ(state.FirstVisibleItemIndex(), 0);
        CHECK_EQ(state.FirstVisibleItemScrollOffset(), 0);
    }
}

TEST(LazyListReverseLayout) {
    // LazyListsReverseLayoutTest: 20 px items in a 40 px list. Drags subtract the 8 px slop
    // and hold still before release, so nothing flings.
    auto drag = [](Harness& h, float x, float y, float dx, float dy, std::int64_t& t) {
        const float len = std::hypot(dx, dy), ux = dx / len, uy = dy / len;
        const float total = len + 8.0f;
        h.Touch(PointerEventType::Press, x, y, true, t);
        for (int i = 1; i <= 10; ++i) h.Touch(PointerEventType::Move, x + ux * total * float(i) / 10, y + uy * total * float(i) / 10, true, t += 10);
        h.Touch(PointerEventType::Move, x + ux * total, y + uy * total, true, t += 300);
        h.Touch(PointerEventType::Release, x + ux * total, y + uy * total, false, t += 1);
    };
    struct Fixture {
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        float listX = 0;
        bool vertical;
        Fixture(bool vertical_, bool rtl, int items, bool twoInOne = false) : vertical(vertical_) {
            LazyListOptions options;
            options.reverseLayout = true;
            h.Run([&, options, items, twoInOne] {
                auto body = [&] {
                    Column(Modifier{}, [&] {
                        auto content = [&](LazyListScope& s) {
                            if (twoInOne)
                                s.Item([&] {
                                    Box(Sink(SizeMod(Modifier{}, Dp(20), Dp(20)), nodes, 0));
                                    Box(Sink(SizeMod(Modifier{}, Dp(20), Dp(20)), nodes, 1));
                                });
                            else s.Items(items, [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(20), Dp(20)), nodes, i)); });
                        };
                        Modifier m = OnPlaced(twoInOne ? Modifier{} : SizeMod(Modifier{}, Dp(40), Dp(40)),
                                              [&](const LayoutCoordinates& c) { listX = c.PositionInRoot().x; });
                        if (vertical) LazyColumn(m, state, content, options);
                        else LazyRow(m, state, content, options);
                    });
                };
                if (rtl) rt::Composition::Current()->Provide(ui::LocalLayoutDirection, ui::LayoutDirection::Rtl, body);
                else body();
            });
        }
        float At(int i) { return nodes.count(i) ? (vertical ? nodes[i]->PositionInRoot().y : nodes[i]->PositionInRoot().x - listX) : -999.0f; }
    };
    std::int64_t t = 0;
    {
        // column_emitTwoElementsAsOneItem_positionedReversed / row_rtl_emitTwoElementsAsOneItem_positionedReversed.
        Fixture c(true, false, 1, true);
        CHECK_EQ(c.At(1), 0.0f);
        CHECK_EQ(c.At(0), 20.0f);
        Fixture r(false, true, 1, true);
        CHECK_EQ(r.At(1), 20.0f);
        CHECK_EQ(r.At(0), 0.0f);
    }
    {
        // column_scrollInWrongDirectionDoesNothing.
        Fixture f(true, false, 3);
        drag(f.h, 20, 35, 0, -20, t);   // scrollBy(y = +item): the finger moves up
        CHECK_EQ(f.state.FirstVisibleItemIndex(), 0);
        CHECK_EQ(f.state.FirstVisibleItemScrollOffset(), 0);
        CHECK_EQ(f.At(1), 0.0f);
        CHECK_EQ(f.At(0), 20.0f);
    }
    {
        // column_scrollForwardHalfWay: scrollBy(y = -item / 2), the finger moves down.
        Fixture f(true, false, 3);
        drag(f.h, 20, 5, 0, 10, t);
        CHECK_EQ(f.state.FirstVisibleItemIndex(), 0);
        CHECK_EQ(f.state.FirstVisibleItemScrollOffset(), 10);
        CHECK_EQ(f.At(2), -10.0f);
        CHECK_EQ(f.At(1), 10.0f);
        CHECK_EQ(f.At(0), 30.0f);
    }
    {
        // column_scrollForwardTillTheEnd: a little past what is possible.
        Fixture f(true, false, 4);
        drag(f.h, 20, 1, 0, 44, t);
        CHECK_EQ(f.state.FirstVisibleItemIndex() * 20 + f.state.FirstVisibleItemScrollOffset(), 40);
        CHECK_EQ(f.At(3), 0.0f);
        CHECK_EQ(f.At(2), 20.0f);
    }
    {
        // row_rtl_scrollForwardHalfWay: reversed twice, item 0 starts at the left.
        Fixture f(false, true, 3);
        drag(f.h, f.listX + 35, 20, -10, 0, t);   // scrollBy(x = +item / 2): the finger moves left
        CHECK_EQ(f.state.FirstVisibleItemIndex(), 0);
        CHECK_EQ(f.state.FirstVisibleItemScrollOffset(), 10);
        CHECK_EQ(f.At(0), -10.0f);
        CHECK_EQ(f.At(1), 10.0f);
        CHECK_EQ(f.At(2), 30.0f);
    }
}

namespace {
    // LazyScrollTest's list: 20 items of 20 px in a 60 px list (upstream's 100 px items, / 5).
    struct ScrollFixture {
        Harness h;
        LazyListState state;
        ScrollFixture(int spacing = 0, int container = 60, int before = 0, int after = 0) {
            LazyListOptions options;
            options.arrangement = Arrangement::SpacedBy(Dp(float(spacing)));
            options.contentPadding = PaddingValues{ Dp(0), Dp(float(before)), Dp(0), Dp(float(after)) };
            h.Run([this, options, container] {
                Column(Modifier{}, [&] {
                    LazyColumn(SizeMod(Modifier{}, Dp(20), Dp(float(container))), state, [](LazyListScope& s) {
                        s.Items(20, [](int) { Box(SizeMod(Modifier{}, Dp(20), Dp(20))); });
                    }, options);
                });
            });
        }
        void Jump(int index, int offset = 0) { state.ScrollToItem(index, offset); h.Pump(); }
        void Await(rt::Task<> task) {
            rt::Job job = rt::Launch(rt::Dispatcher::Main(), std::move(task));
            for (int i = 0; i < 600 && job.Active(); ++i) h.Frames(1);
        }
        float By(float px) {
            float consumed = 0;
            Await([](LazyListState& s, float px, float& out) -> rt::Task<> {
                co_await s.Scroll([px, &out](const ScrollScope& sc) -> rt::Task<> { out = sc.ScrollBy(px); co_return; });
            }(state, px, consumed));
            h.Pump();
            return consumed;
        }
        int Offset3() {
            for (const auto& item : state.LayoutInfo().visibleItemsInfo) if (item.index == 3) return item.offset;
            return -999;
        }
        bool At(int index, int offset) const { return state.FirstVisibleItemIndex() == index && state.FirstVisibleItemScrollOffset() == offset; }
    };
}

TEST(LazyScrollToItem) {
    { ScrollFixture f; CHECK(f.At(0, 0)); f.Jump(3); CHECK(f.At(3, 0)); }
    { ScrollFixture f; f.Jump(3, 2); CHECK(f.At(3, 2)); }
    { ScrollFixture f; f.Jump(3, -2); CHECK_EQ(f.state.FirstVisibleItemIndex(), 2); CHECK_EQ(f.Offset3(), 2); }
    { ScrollFixture f; f.Jump(17, 2); CHECK(f.At(17, 0)); }      // positive offset larger than available
    { ScrollFixture f; f.Jump(1, -22); CHECK(f.At(0, 0)); }      // negative offset larger than available
    { ScrollFixture f; f.Jump(22); CHECK_EQ(f.state.FirstVisibleItemIndex(), 17); }
}

TEST(LazyAnimateScrollToItem) {
    { ScrollFixture f; f.Await([](LazyListState& st) -> rt::Task<> { co_await AnimateScrollBy(st, 64); }(f.state)); CHECK(f.At(3, 4)); }
    { ScrollFixture f; f.Await(f.state.AnimateScrollToItem(5, 2)); CHECK(f.At(5, 2)); }
    { ScrollFixture f; f.Await(f.state.AnimateScrollToItem(3, -2)); CHECK_EQ(f.state.FirstVisibleItemIndex(), 2); CHECK_EQ(f.Offset3(), 2); }
    { ScrollFixture f; f.Await(f.state.AnimateScrollToItem(17, 2)); CHECK(f.At(17, 0)); }
    { ScrollFixture f; f.Await(f.state.AnimateScrollToItem(1, -22)); CHECK(f.At(0, 0)); }
    { ScrollFixture f; f.Await(f.state.AnimateScrollToItem(22)); CHECK_EQ(f.state.FirstVisibleItemIndex(), 17); }
    { ScrollFixture f; f.Await(f.state.AnimateScrollToItem(10, -60)); CHECK(f.At(7, 0)); }   // offset larger than an item, forward
    { ScrollFixture f; f.Jump(10); f.Await(f.state.AnimateScrollToItem(0, 60)); CHECK(f.At(3, 0)); }
}

TEST(LazyAnimateScrollToItemFollowsOneSpring) {
    // LazyScrollTest.assertSpringAnimation: every frame on FloatSpringSpec from start to end.
    struct Case { int toIndex, toOffset, fromIndex, fromOffset, spacing; };
    const Case cases[] = {
        { 2, 0, 0, 0, 0 }, { 2, 7, 0, 0, 0 }, { 8, 0, 0, 0, 0 }, { 10, 7, 0, 0, 0 },
        { 1, 0, 6, 0, 0 }, { 1, 0, 5, 12, 0 }, { 0, 4, 8, 0, 0 },
        { 8, 0, 0, 0, 2 }, { 8, 0, 0, 0, -2 }, { 1, 0, 6, 0, 2 }, { 1, 0, 6, 0, -2 },
    };
    for (const Case& k : cases) {
        ScrollFixture f(k.spacing);
        if (k.fromIndex || k.fromOffset) f.Jump(k.fromIndex, k.fromOffset);
        CHECK(f.At(k.fromIndex, k.fromOffset));
        const int step = 20 + k.spacing;
        const float start = float(k.fromIndex * step + k.fromOffset), end = float(k.toIndex * step + k.toOffset);
        const anim::SpecPtr spec = anim::Spring();
        const std::int64_t duration = spec->DurationNanos({ start }, { end }, {}, 1);
        rt::Job job = rt::Launch(rt::Dispatcher::Main(), f.state.AnimateScrollToItem(k.toIndex, k.toOffset));
        rt::Dispatcher::Main().RunPending();
        f.h.Frames(1);   // the animation's first frame: time 0
        int worst = 0;
        for (std::int64_t ms = 0; ms * 1'000'000 <= duration; ms += 16) {
            const float expected = spec->ValueAt(ms * 1'000'000, { start }, { end }, {}, 1)[0];
            const int actual = f.state.FirstVisibleItemIndex() * step + f.state.FirstVisibleItemScrollOffset();
            worst = std::max(worst, std::abs(actual - int(std::lround(expected))));
            f.h.Frames(1);
        }
        for (int i = 0; i < 60 && job.Active(); ++i) f.h.Frames(1);
        CHECK(worst <= 1);
        CHECK(f.At(k.toIndex, k.toOffset));
    }
}

TEST(LazyCanScroll) {
    { ScrollFixture f; CHECK(f.state.CanScrollForward()); CHECK(!f.state.CanScrollBackward()); }
    { ScrollFixture f; f.Jump(20); CHECK_EQ(f.state.FirstVisibleItemIndex(), 17); CHECK(!f.state.CanScrollForward()); CHECK(f.state.CanScrollBackward()); }
    { ScrollFixture f; f.Jump(1); CHECK(f.state.CanScrollForward()); CHECK(f.state.CanScrollBackward()); }
    {
        // canScrollForwardAndBackward_afterSmallScrollFromStart: a 30 px list, 7 px scrolls.
        ScrollFixture f(0, 30);
        f.By(7);
        CHECK_EQ(f.state.FirstVisibleItemScrollOffset(), 7);
        CHECK(f.state.CanScrollForward()); CHECK(f.state.CanScrollBackward());
        f.By(-7);
        CHECK(f.state.CanScrollForward()); CHECK(!f.state.CanScrollBackward());
    }
    for (const int after : { 0, 2 }) {
        // ..._afterSmallScrollFromEnd (and _withContentPadding).
        ScrollFixture f(0, 30, 0, after);
        f.Jump(20);
        CHECK(!f.state.CanScrollForward()); CHECK(f.state.CanScrollBackward());
        f.By(-7);
        CHECK(f.state.CanScrollForward()); CHECK(f.state.CanScrollBackward());
        f.By(7);
        CHECK(!f.state.CanScrollForward()); CHECK(f.state.CanScrollBackward());
    }
    {
        // overScrollingBackShouldIgnoreBeforeContentPadding.
        ScrollFixture f(0, 60, 1);
        f.By(20);
        CHECK_EQ(f.By(-22), -20.0f);
    }
}

TEST(LazyCustomKeys) {
    // LazyCustomKeysTest: each item remembers the id it was composed for; after a data change
    // the remembered ids must sit in the new order (state moved with its key).
    struct Fixture {
        std::map<int, LayoutNode*> nodes;   // remembered id -> node
        Harness h;
        LazyListState state;
        rt::State<std::vector<int>> data;
        int keyCalls = 0;
        Fixture(std::vector<int> d, int first = 0, bool keyed = true, float height = 100, bool firstUnkeyed = false)
            : state(first), data(std::move(d)) {
            h.Run([this, keyed, height, firstUnkeyed] {
                const std::vector<int> d = data.Get();
                Column(Modifier{}, [&, d] {
                    LazyColumn(SizeMod(Modifier{}, Dp(10), Dp(height)), state, [&, d](LazyListScope& s) {
                        std::size_t from = 0;
                        if (firstUnkeyed) {
                            const int id = d[0];
                            s.Item([&, id] { Box(Sink(SizeMod(Modifier{}, Dp(10), Dp(10)), nodes, id)); });
                            from = 1;
                        }
                        const std::vector<int> rest(d.begin() + std::ptrdiff_t(from), d.end());
                        auto content = [&, rest](int i) {
                            const int id = rt::Composition::Current()->Remember<int>([&] { return rest[std::size_t(i)]; });
                            Box(Sink(SizeMod(Modifier{}, Dp(10), Dp(10)), nodes, id));
                        };
                        if (keyed) s.Items(int(rest.size()), content, [this, rest](int i) { ++keyCalls; return rt::Key(rest[std::size_t(i)]); });
                        else s.Items(int(rest.size()), content);
                    });
                });
            });
        }
        void Set(std::vector<int> d) { data.Set(std::move(d)); h.Pump(); }
        bool Order(std::initializer_list<int> ids) {
            float y = 0;
            for (int id : ids) {
                if (!nodes.count(id) || nodes[id]->PositionInRoot().y != y) return false;
                y += 10;
            }
            return true;
        }
        std::vector<int> VisibleKeys() {
            std::vector<int> out;
            for (const auto& item : state.LayoutInfo().visibleItemsInfo) out.push_back(int(item.index));
            return out;
        }
    };
    { Fixture f({ 0, 1, 2 }); CHECK(f.Order({ 0, 1, 2 })); }
    { Fixture f({ 0, 1, 2 }); f.Set({ 0, 2 }); CHECK(f.Order({ 0, 2 })); }                   // removing_statesAreMoved
    { Fixture f({ 0, 1, 2 }); f.Set({ 0, 2, 1 }); CHECK(f.Order({ 0, 2, 1 })); }             // reordering_statesAreMoved_list
    { Fixture f({ 0, 1, 2 }, 0, true, 100, true); f.Set({ 0, 2, 1 }); CHECK(f.Order({ 0, 2, 1 })); }   // mixingKeyedItemsAndNot
    { Fixture f({ 0, 1, 2 }); f.Set({ 3, 4, 5, 6 }); CHECK(f.Order({ 3, 4, 5, 6 })); }       // fullyReplacingTheList
    { Fixture f({ 0, 1, 2 }); f.Set({ 1, 3 }); CHECK(f.Order({ 1, 3 })); }                   // keepingOneItemAndAddingMore
    auto range = [](int a, int b) { std::vector<int> v; for (int i = a; i <= b; ++i) v.push_back(i); return v; };
    {
        // addingItemsBeforeWithoutKeysIsMaintainingTheIndex.
        Fixture f(range(10, 15), 0, false, 25);
        f.Set(range(0, 15));
        CHECK_EQ(f.state.FirstVisibleItemIndex(), 0);
    }
    {
        // addingItemsBeforeKeepingThisItemFirst.
        Fixture f(range(10, 15), 0, true, 25);
        f.Set(range(0, 15));
        CHECK_EQ(f.state.FirstVisibleItemIndex(), 10);
        CHECK(f.VisibleKeys() == std::vector<int>({ 10, 11, 12 }));
    }
    {
        // addingItemsRightAfterKeepingThisItemFirst.
        std::vector<int> d = range(0, 5);
        for (int i = 10; i <= 15; ++i) d.push_back(i);
        Fixture f(d, 5, true, 25);
        f.Set(range(0, 15));
        CHECK_EQ(f.state.FirstVisibleItemIndex(), 5);
        CHECK(f.VisibleKeys() == std::vector<int>({ 5, 6, 7 }));
    }
    {
        // addingItemsBeforeWhileCurrentItemIsNotInTheBeginning.
        Fixture f(range(10, 30), 10, true, 25);
        f.Set(range(0, 30));
        CHECK_EQ(f.state.FirstVisibleItemIndex(), 20);
        CHECK(f.VisibleKeys() == std::vector<int>({ 20, 21, 22 }));
    }
    {
        // removingTheCurrentItemMaintainsTheIndex.
        std::vector<int> d = range(0, 20);
        Fixture f(d, 5, true, 25);
        d.erase(d.begin() + 5);
        f.Set(d);
        CHECK_EQ(f.state.FirstVisibleItemIndex(), 5);
        CHECK(f.VisibleKeys() == std::vector<int>({ 5, 6, 7 }));   // indices of keys 6, 7, 8
        CHECK(f.Order({}) && f.nodes.count(6) && f.nodes[6]->PositionInRoot().y == 0.0f);
    }
    {
        // keysLambdaIsCalledOnlyOnce.
        Fixture f({ 0 });
        CHECK_EQ(f.keyCalls, 1);
    }
}

TEST(LazyListLayoutInfoItems) {
    // LazyListLayoutInfoTest: 20 px items in a 70 px list, both directions.
    for (const bool reverse : { false, true }) {
        Harness h;
        LazyListState state;
        LazyListOptions options;
        options.reverseLayout = reverse;
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(20), Dp(70)), state, [&](LazyListScope& s) {
                    s.Items(6, [&](int) { Box(SizeMod(Modifier{}, Dp(20), Dp(20))); });
                }, options);
            });
        });
        auto check = [&](int count, int startIndex, int startOffset, int itemSize = 20, int spacing = 0) {
            const auto& v = state.LayoutInfo().visibleItemsInfo;
            CHECK_EQ(int(v.size()), count);
            int index = startIndex, offset = startOffset;
            for (const auto& it : v) {
                CHECK_EQ(it.index, index);
                CHECK_EQ(it.offset, offset);
                CHECK_EQ(it.size, itemSize);
                ++index;
                offset += it.size + spacing;
            }
        };
        check(4, 0, 0);                         // visibleItemsAreCorrect
        state.ScrollToItem(1, 10);
        h.Pump();
        check(4, 1, -10);                       // visibleItemsAreCorrectAfterScroll
        CHECK_EQ(state.LayoutInfo().reverseLayout, reverse);
        CHECK_EQ(state.LayoutInfo().totalItemsCount, 6);
    }
    {
        // visibleItemsAreCorrectWithSpacing.
        Harness h;
        LazyListState state;
        LazyListOptions options;
        options.arrangement = Arrangement::SpacedBy(Dp(20));
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(20), Dp(70)), state, [&](LazyListScope& s) {
                    s.Items(6, [&](int) { Box(SizeMod(Modifier{}, Dp(20), Dp(20))); });
                }, options);
            });
        });
        const auto& v = state.LayoutInfo().visibleItemsInfo;
        CHECK_EQ(int(v.size()), 2);
        if (v.size() == 2) { CHECK_EQ(v[0].offset, 0); CHECK_EQ(v[1].offset, 40); }
    }
    {
        // visibleItemsAreObservableWhenResize: a composable reading layoutInfo sees each change.
        Harness h;
        LazyListState state;
        rt::State<float> size{ 40 };
        int seen = -1;
        h.Run([&] {
            LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
                s.Item([&] { Box(SizeMod(Modifier{}, Dp(size.Get()), Dp(size.Get()))); });
            });
            const auto& v = state.LayoutInfo().visibleItemsInfo;
            seen = v.empty() ? -1 : v[0].size;
        });
        h.Pump();
        CHECK_EQ(seen, 40);
        size.Set(20);
        h.Pump();
        h.Pump();
        CHECK_EQ(seen, 20);
    }
    {
        // emptyItemsInVisibleItemsInfo / contentTypeIsCorrect.
        Harness h;
        LazyListState state;
        h.Run([&] {
            LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
                s.Items(2, [](int) { Box(SizeMod(Modifier{}, Dp(20), Dp(20))); }, {}, [](int i) { return rt::Key(i); });
                s.Item([] {});
            });
        });
        const auto& v = state.LayoutInfo().visibleItemsInfo;
        CHECK_EQ(int(v.size()), 3);
        if (v.size() == 3) {
            CHECK(v[0].contentType == std::optional<rt::Key>(rt::Key(0)));
            CHECK(v[1].contentType == std::optional<rt::Key>(rt::Key(1)));
            CHECK(!v[2].contentType);
            CHECK_EQ(v[2].index, 2);
        }
    }
    for (const bool reverse : { false, true }) {
        // viewportOffsetsAndSizeAreCorrectWithContentPadding / viewportIsLargerThenTheContent:
        // 10 px before the content, 15 after (top and bottom swapped for the reversed list).
        for (const bool small : { false, true }) {
            Harness h;
            LazyListState state;
            LazyListOptions options;
            options.reverseLayout = reverse;
            options.contentPadding = PaddingValues{ Dp(0), Dp(reverse ? 15.0f : 10.0f), Dp(0), Dp(reverse ? 10.0f : 15.0f) };
            h.Run([&] {
                Column(Modifier{}, [&] {
                    LazyColumn(SizeMod(Modifier{}, Dp(90), Dp(45)), state, [&](LazyListScope& s) {
                        if (small) s.Item([] { Box(SizeMod(Modifier{}, Dp(22), Dp(22))); });
                        else s.Items(4, [](int) { Box(SizeMod(Modifier{}, Dp(45), Dp(45))); });
                    }, options);
                });
            });
            const auto& info = state.LayoutInfo();
            // The reversed list scrolls from its bottom: 10 is still the before padding.
            CHECK_EQ(info.viewportStartOffset, -10);
            CHECK_EQ(info.viewportEndOffset, 35);
            CHECK_EQ(info.beforeContentPadding, 10);
            CHECK_EQ(info.afterContentPadding, 15);
            CHECK(info.viewportSize == (IntSize{ 90, 45 }));
        }
    }
}

TEST(LazyListStickyHeaders) {
    // LazyListHeadersTest, sizes / 5: 21 px rows (upstream's 101 dp) in a 60 px column.
    auto row = [](std::map<int, LayoutNode*>& nodes, int tag) { Box(Sink(Height(FillParentMaxWidth(Modifier{}), Dp(21)), nodes, tag)); };
    {
        // lazyColumnShowsHeadersOnScroll: header 100, items 1 and 2, header 200.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(20), Dp(60)), state, [&](LazyListScope& s) {
                    s.StickyHeader([&](int) { row(nodes, 100); });
                    s.Items(2, [&](int i) { row(nodes, i + 1); });
                    s.StickyHeader([&](int) { row(nodes, 200); });
                });
            });
        });
        state.ConsumeScrollDelta(20.4f);
        h.Pump();
        CHECK(nodes.count(100) && nodes[100]->PositionInRoot().y == 0.0f);
        const auto& v = state.LayoutInfo().visibleItemsInfo;
        CHECK(!v.empty() && v.front().index == 0 && v.front().offset == 0);
        CHECK(nodes.count(2) == 1);
        CHECK(nodes.count(200) == 1);
    }
    {
        // lazyColumnHeaderIsReplaced: the second header pushes the first out.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(20), Dp(60)), state, [&](LazyListScope& s) {
                    s.StickyHeader([&](int) { row(nodes, 100); });
                    s.StickyHeader([&](int) { row(nodes, 200); });
                    s.Items(2, [&](int i) { row(nodes, i + 1); });
                });
            });
        });
        state.ConsumeScrollDelta(21);
        h.Pump();
        CHECK(!nodes.count(100) || nodes[100]->PositionInRoot().y <= -21.0f);
        CHECK(nodes.count(200) && nodes[200]->PositionInRoot().y == 0.0f);
        CHECK(nodes.count(1) && nodes.count(2));
    }
    {
        // headerIsDisplayedWhenItIsFullyInContentPadding: 20 px items, 40 px top padding.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        LazyListOptions options;
        options.contentPadding = PaddingValues{ Dp(0), Dp(40), Dp(0), Dp(0) };
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(80), Dp(80)), state, [&](LazyListScope& s) {
                    s.StickyHeader([&](int) { Box(Sink(SizeMod(Modifier{}, Dp(20), Dp(20)), nodes, 100)); });
                    s.Items(5, [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(20), Dp(20)), nodes, i)); });
                }, options);
            });
        });
        state.ScrollToItem(1, 10);
        h.Pump();
        CHECK(nodes.count(100) && nodes[100]->PositionInRoot().y == 10.0f);
        const auto& v = state.LayoutInfo().visibleItemsInfo;
        CHECK(!v.empty() && v.front().index == 0 && v.front().offset == 10 - 40);
        CHECK(nodes.count(0) && nodes[0]->PositionInRoot().y == 30.0f);
    }
    {
        // lazyColumnShowsHeader_withPinnedItem: the pinned item and its header stay composed
        // (the second header not); scrolled on, the second header takes over.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        std::shared_ptr<ui::PinnableContainer> pinnable;
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(20), Dp(60)), state, [&](LazyListScope& s) {
                    s.StickyHeader([&](int) { row(nodes, 100); });
                    s.Items(2, [&](int i) {
                        if (i == 0) pinnable = rt::Composition::Current()->Read(ui::LocalPinnableContainer);
                        row(nodes, i + 1);
                    });
                    s.StickyHeader([&](int) { row(nodes, 200); });
                    s.Items(4, [&](int i) { row(nodes, 10 + i); });
                });
            });
        });
        CHECK(pinnable != nullptr);
        if (pinnable) pinnable->Pin();
        h.Pump();
        CHECK(nodes.count(100) && nodes.count(1) && nodes.count(2));
        CHECK(nodes.count(200) == 0);
        state.ConsumeScrollDelta(63);
        h.Pump();
        CHECK(nodes.count(200) && nodes[200]->PositionInRoot().y == 0.0f);
        CHECK(!nodes.count(100) || nodes[100]->PositionInRoot().y < 0.0f || nodes[100]->PositionInRoot().y >= 60.0f);
        if (pinnable) pinnable->Release();
    }
    {
        // lazyColumn_withEmptyHeader_shouldNotCrash / _showsHeadersOnScroll.
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state;
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(20), Dp(60)), state, [&](LazyListScope& s) {
                    s.StickyHeader([&](int) { row(nodes, 100); });
                    for (int i = 0; i < 10; ++i) {
                        s.Item([&] { Box(Height(FillParentMaxWidth(Modifier{}), Dp(21))); });
                        s.StickyHeader([](int) {});   // empty: must not displace the real header
                    }
                });
            });
        });
        state.ConsumeScrollDelta(2);
        h.Pump();
        CHECK(nodes.count(100) && nodes[100]->PositionInRoot().y == 0.0f);
        const auto& v = state.LayoutInfo().visibleItemsInfo;
        CHECK(!v.empty() && v.front().index == 0 && v.front().offset == 0);
    }
}

TEST(LazyListBeyondBoundsLayout) {
    // LazyListBeyondBoundsTest: 11 items of 10 px in a 30 px list at item 5; the layout found
    // from item 5's chain composes items past the edge one at a time, then drops them.
    auto keys = [](const std::map<int, LayoutNode*>& nodes) { std::set<int> k; for (const auto& [i, n] : nodes) k.insert(i); return k; };
    for (const bool reverse : { false, true }) {
        std::map<int, LayoutNode*> nodes;
        Harness h;
        LazyListState state(5);
        LazyListOptions options;
        options.reverseLayout = reverse;
        h.Run([&] {
            Column(Modifier{}, [&] {
                LazyColumn(SizeMod(Modifier{}, Dp(10), Dp(30)), state, [&](LazyListScope& s) {
                    s.Items(11, [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(10), Dp(10)), nodes, i)); });
                }, options);
            });
        });
        CHECK(keys(nodes) == std::set<int>({ 5, 6, 7 }));
        ui::BeyondBoundsLayout* layout = nullptr;
        if (nodes.count(5) && !nodes[5]->ModifierNodes().empty()) layout = ui::FindNearestBeyondBoundsLayoutAncestor(*nodes[5]->ModifierNodes()[0]);
        CHECK(layout != nullptr);
        if (!layout) continue;
        using FD = ui::FocusDirection;
        // Up goes towards item 0 unless reversed.
        for (const FD d : { FD::Previous, FD::Next, FD::Up, FD::Down }) {
            const bool forward = d == FD::Next || (d == FD::Down && !reverse) || (d == FD::Up && reverse);
            std::set<int> during;
            layout->Layout(d, [&](bool) -> std::optional<bool> { during = keys(nodes); return true; });   // one extra
            CHECK(during == (forward ? std::set<int>({ 5, 6, 7, 8 }) : std::set<int>({ 4, 5, 6, 7 })));
            int left = 2;
            layout->Layout(d, [&](bool) -> std::optional<bool> {                                         // two extra
                if (--left > 0) return std::nullopt;
                during = keys(nodes);
                return true;
            });
            CHECK(during == (forward ? std::set<int>({ 5, 6, 7, 8, 9 }) : std::set<int>({ 3, 4, 5, 6, 7 })));
            layout->Layout(d, [&](bool more) -> std::optional<bool> {                                    // to the end
                if (more) return std::nullopt;
                during = keys(nodes);
                return true;
            });
            CHECK(during == (forward ? std::set<int>({ 5, 6, 7, 8, 9, 10 }) : std::set<int>({ 0, 1, 2, 3, 4, 5, 6, 7 })));
            int calls = 0;
            layout->Layout(d, [&](bool) -> std::optional<bool> { ++calls; return std::nullopt; });   // never ends itself
            CHECK(calls <= state.LayoutInfo().totalItemsCount);
            h.Pump();
            CHECK(keys(nodes) == std::set<int>({ 5, 6, 7 }));   // the extra items are gone again
        }
        // A nested search keeps the outer search's extra item composed, then restores its range.
        layout->Layout(FD::Next, [&](bool) -> std::optional<bool> {
            CHECK(keys(nodes) == std::set<int>({ 5, 6, 7, 8 }));
            layout->Layout(FD::Previous, [&](bool) -> std::optional<bool> {
                CHECK(keys(nodes) == std::set<int>({ 4, 5, 6, 7, 8 }));
                return true;
            });
            CHECK(keys(nodes) == std::set<int>({ 5, 6, 7, 8 }));
            return true;
        });
        CHECK(keys(nodes) == std::set<int>({ 5, 6, 7 }));
        // Across the list's axis: nothing to compose, the block is not called.
        int across = 0;
        for (const FD d : { FD::Left, FD::Right }) layout->Layout(d, [&](bool) -> std::optional<bool> { ++across; return true; });
        CHECK_EQ(across, 0);
    }
    {
        // emptyLazyList_doesNotCrash: the block runs once with no more content.
        Harness h;
        LazyListState state;
        ui::BeyondBoundsLayout* layout = nullptr;
        h.Run([&] {
            LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope&) {});
        });
        // The lazy node's own chain: find it from the root's first child.
        for (LayoutNode* c : h.owner.Root().Children())
            for (const ModifierNode* m : c->ModifierNodes())
                if (auto* b = const_cast<ModifierNode*>(m)->AsBeyondBoundsLayout()) layout = b;
        CHECK(layout != nullptr);
        if (layout) {
            int calls = 0;
            bool sawMore = true;
            layout->Layout(ui::FocusDirection::Next, [&](bool more) -> std::optional<bool> { ++calls; sawMore = more; return std::nullopt; });
            CHECK_EQ(calls, 1);
            CHECK(!sawMore);
        }
    }
}

TEST(LazyListPinnableContainer) {
    // LazyListPinnableContainerTest: 10 px items in a 20 px list. `composed` holds the items
    // whose composition is alive (a remembered observer counts them in and out).
    struct Fixture {
        std::set<int> composed;
        std::map<int, LayoutNode*> nodes;
        std::shared_ptr<ui::PinnableContainer> pinnable;
        Harness h;
        rt::State<LazyListState*> state;
        rt::State<std::vector<int>> data;
        int pinIndex;
        float height;
        bool keyed;
        Fixture(LazyListState* s, std::vector<int> d, int pin, float height_ = 20, bool keyed_ = false)
            : state(s), data(std::move(d)), pinIndex(pin), height(height_), keyed(keyed_) {
            h.Run([this] {
                const std::vector<int> d = data.Get();
                Column(Modifier{}, [this, d] {   // by value: the scope may run again later
                    LazyColumn(SizeMod(Modifier{}, Dp(10), Dp(height)), *state.Get(), [this, d](LazyListScope& s) {
                        auto content = [this, d](int i) {
                            const int id = d[std::size_t(i)];
                            if (id == pinIndex) pinnable = rt::Composition::Current()->Read(ui::LocalPinnableContainer);
                            rt::Composition::Current()->DisposableEffect(rt::Keys(id), [this, id] {
                                composed.insert(id);
                                return kiln::Function<void()>([this, id] { composed.erase(id); });
                            });
                            Box(Sink(SizeMod(Modifier{}, Dp(10), Dp(10)), nodes, id));
                        };
                        if (keyed) s.Items(int(d.size()), content, [d](int i) { return rt::Key(d[std::size_t(i)]); });
                        else s.Items(int(d.size()), content);
                    });
                });
            });
        }
        void Settle() { h.Pump(); rt::Dispatcher::Main().RunPending(); h.Pump(); }
    };
    auto range = [](int n) { std::vector<int> v; for (int i = 0; i < n; ++i) v.push_back(i); return v; };
    {
        // pinnedItemIsRemovedWhenNotVisible: kept while scrolled away, gone once the data drops it.
        LazyListState st(3);
        Fixture f(&st, range(10), 3);
        CHECK(f.pinnable != nullptr);
        if (f.pinnable) f.pinnable->Pin();
        CHECK(f.composed.count(4));
        st.ScrollToItem(0);
        f.Settle();
        CHECK(!f.composed.count(4));
        CHECK(f.composed.count(3));
        f.data.Set(range(3));
        f.Settle();
        CHECK(!f.composed.count(3));
        CHECK(!f.nodes.count(3));
    }
    {
        // pinnedItemIsRemovedWhenVisible.
        LazyListState st;
        Fixture f(&st, { 0, 1, 2 }, 1);
        if (f.pinnable) f.pinnable->Pin();
        f.data.Set({ 0, 2 });
        f.Settle();
        CHECK(!f.composed.count(1));
    }
    {
        // itemsArePinnedBasedOnGlobalIndexes (here one interval; the slot is keyed by index).
        LazyListState st(3);
        Fixture f(&st, range(100), 3);
        if (f.pinnable) f.pinnable->Pin();
        st.ScrollToItem(6);
        f.Settle();
        CHECK(!f.composed.count(4));
        CHECK(f.composed.count(3));
        CHECK(f.nodes.count(3) == 1);   // still placed, outside the viewport
    }
    {
        // pinnedItemIsStillPinnedWhenReorderedAndNotVisibleAnymore.
        LazyListState st;
        Fixture f(&st, { 0, 1, 2, 3, 4 }, 2, 30, true);
        CHECK(f.composed == std::set<int>({ 0, 1, 2 }));
        if (f.pinnable) f.pinnable->Pin();
        f.data.Set({ 0, 3, 4, 1, 2 });
        f.Settle();
        CHECK(f.composed == std::set<int>({ 0, 3, 4, 2 }));
        CHECK(f.nodes.count(2) == 1);
    }
    {
        // pinnedMultipleTimes: released as often as pinned before it goes.
        LazyListState st(3);
        Fixture f(&st, range(10), 3);
        if (f.pinnable) { f.pinnable->Pin(); f.pinnable->Pin(); }
        st.ScrollToItem(0);
        f.Settle();
        CHECK(f.composed.count(3));
        if (f.pinnable) f.pinnable->Release();
        f.Settle();
        CHECK(f.composed.count(3));
        if (f.pinnable) f.pinnable->Release();
        f.Settle();
        CHECK(!f.composed.count(3));
    }
    {
        // unpinnedWhenLazyListStateChanges / pinAfterLazyListStateChange.
        LazyListState a(2), b;
        Fixture f(&a, range(100), 2);
        if (f.pinnable) f.pinnable->Pin();
        a.ScrollToItem(0);
        f.Settle();
        CHECK(!f.composed.count(3));
        CHECK(f.composed.count(2));
        f.state.Set(&b);
        f.Settle();
        CHECK(!f.composed.count(2));
    }
    {
        LazyListState a, b;
        Fixture f(&a, range(100), 0);
        f.state.Set(&b);
        f.Settle();
        if (f.pinnable) f.pinnable->Pin();
        CHECK(f.composed.count(1));
        b.ScrollToItem(2);
        f.Settle();
        CHECK(!f.composed.count(1));
        CHECK(f.composed.count(0));
    }
}

TEST(LazyListPinningReachesTheParentContainer) {
    // LazyListPinnableContainerTest.pinningIsPropagatedToParentContainer /
    // parentContainerChange_pinningIsMaintained.
    struct Parent final : ui::PinnableContainer {
        int pins = 0;
        void Pin() override { ++pins; }
        void Release() override { --pins; }
    };
    auto p1 = std::make_shared<Parent>(), p2 = std::make_shared<Parent>();
    rt::State<std::shared_ptr<ui::PinnableContainer>> parent{ p1 };
    std::shared_ptr<ui::PinnableContainer> item;
    Harness h;
    LazyListState state;
    h.Run([&] {
        rt::Composition::Current()->Provide(ui::LocalPinnableContainer, parent.Get(), [&] {
            LazyColumn(FillMax(Modifier{}, Axis::Both), state, [&](LazyListScope& s) {
                s.Item([&] {
                    item = rt::Composition::Current()->Read(ui::LocalPinnableContainer);
                    Box(SizeMod(Modifier{}, Dp(10), Dp(10)));
                });
            });
        });
    });
    CHECK(item != nullptr);
    if (!item) return;
    item->Pin();
    CHECK_EQ(p1->pins, 1);
    item->Release();
    CHECK_EQ(p1->pins, 0);
    item->Pin();
    parent.Set(p2);
    h.Pump();
    CHECK_EQ(p1->pins, 0);
    CHECK_EQ(p2->pins, 1);
    item->Release();
    CHECK_EQ(p2->pins, 0);
}

TEST(LazyListItemAppearanceAnimation) {
    // LazyListItemAppearanceAnimationTest: fade in over a 64 ms linear tween (4 frames), no
    // placement or fade out. Upstream reads the pixels; here the item's fade as drawn.
    struct Fixture {
        std::map<int, LayoutNode*> nodes;
        std::map<int, kiln::Function<float()>> fades;
        Harness h;
        LazyListState state;
        rt::State<std::vector<int>> data;
        std::optional<float> height;
        std::set<int> unanimated;
        Fixture(std::vector<int> d, std::optional<float> height_, std::set<int> noSpec = {})
            : data(std::move(d)), height(height_), unanimated(std::move(noSpec)) {
            h.Run([this] {
                const std::vector<int> d = data.Get();
                Column(Modifier{}, [this, d] {
                    Modifier list = Sink(Modifier{}, nodes, -1);
                    list = height ? SizeMod(list, Dp(10), Dp(*height)) : list;
                    LazyColumn(list, state, [this, d](LazyListScope& s) {
                        s.Items(int(d.size()), [this, d](int i) {
                            const int id = d[std::size_t(i)];
                            fades[id] = LazyItemFadeReader();
                            LazyItemAnimationSpecs specs;
                            specs.fadeIn = unanimated.count(id) ? nullptr : anim::Tween(64, 0, anim::Linear());
                            specs.placement = nullptr;
                            specs.fadeOut = nullptr;
                            Box(Sink(SizeMod(AnimateItem(Modifier{}, specs), Dp(10), Dp(10)), nodes, id));
                        }, [d](int i) { return rt::Key(d[std::size_t(i)] + 1); });
                    });
                });
            });
        }
        float Fade(int id) { return fades.count(id) && fades[id] ? fades[id]() : -1.0f; }
        float Y(int id) { return nodes.count(id) ? nodes[id]->PositionInRoot().y : -1.0f; }
    };
    auto range = [](int n) { std::vector<int> v; for (int i = 0; i < n; ++i) v.push_back(i); return v; };
    auto near = [](float a, float b) { return std::abs(a - b) < 0.02f; };
    {
        // oneItemAdded: 0, 0.25, 0.5, 0.75, 1 on consecutive frames.
        Fixture f({}, 10);
        f.data.Set({ 0 });
        f.h.Pump();
        f.h.Frames(1);
        std::vector<float> seen;
        for (int i = 0; i <= 4; ++i) { seen.push_back(f.Fade(0)); f.h.Frames(1); }
        for (int i = 0; i <= 4; ++i) CHECK(near(seen[std::size_t(i)], float(i) / 4));
    }
    {
        // noAnimationForInitialList / snapToPosition_noAnimation.
        Fixture f(range(200), 10);
        CHECK_EQ(f.Fade(0), 1.0f);
        f.state.ScrollToItem(199);
        f.h.Pump();
        f.h.Frames(1);
        CHECK_EQ(f.Fade(199), 1.0f);
    }
    {
        // oneExistTwoAdded / onlyItemWithSpecsIsAnimating.
        Fixture f({ 0 }, 40, { 3 });
        f.data.Set({ 0, 1, 2 });
        f.h.Pump();
        f.h.Frames(3);
        CHECK_EQ(f.Fade(0), 1.0f);
        CHECK(near(f.Fade(1), 0.5f));
        CHECK(near(f.Fade(2), 0.5f));
        f.data.Set({ 0, 1, 2, 3 });
        f.h.Pump();
        f.h.Frames(2);
        CHECK_EQ(f.Fade(3), 1.0f);   // no spec: no fade
    }
    {
        // itemAddedOutsideOfViewportIsNotAnimated.
        Fixture f({ 0, 1, 2 }, 20);
        f.data.Set({ 0, 1, 3, 2 });
        f.h.Pump();
        f.state.ConsumeScrollDelta(15);
        f.h.Pump();
        f.h.Frames(1);
        CHECK_EQ(f.Fade(3), 1.0f);
        CHECK_EQ(f.Y(3), 5.0f);
    }
    {
        // animatedItemChangesTheContainerSize: the list wraps the new item at once.
        Fixture f({ 0 }, std::nullopt);
        CHECK_EQ(f.nodes[-1]->Size().height, 10);
        f.data.Set({ 0, 1 });
        f.h.Pump();
        f.h.Frames(1);
        CHECK_EQ(f.nodes[-1]->Size().height, 20);
    }
    {
        // removeItemBeingAnimated: without a fade out it goes at once.
        Fixture f({}, 10);
        f.data.Set({ 0 });
        f.h.Pump();
        f.h.Frames(3);
        CHECK(f.Fade(0) > 0 && f.Fade(0) < 1);
        f.data.Set({});
        f.h.Pump();
        f.h.Frames(1);
        CHECK(!f.nodes.count(0));
    }
    {
        // scrollAwayFromAnimatedItem: scrolled out mid-fade, it comes back opaque.
        Fixture f({ 0, 2, 3, 4 }, 20);
        f.data.Set({ 0, 1, 2, 3, 4 });
        f.h.Pump();
        f.h.Frames(2);
        CHECK(f.Fade(1) > 0 && f.Fade(1) < 1);
        f.state.ConsumeScrollDelta(20);
        f.h.Pump();
        f.state.ConsumeScrollDelta(5);
        f.h.Pump();
        CHECK(!f.nodes.count(1));
        f.h.Frames(1);
        f.state.ConsumeScrollDelta(-15);
        f.h.Pump();
        CHECK_EQ(f.Y(1), 0.0f);
        CHECK_EQ(f.Fade(1), 1.0f);
    }
    {
        // itemOutsideOfViewPortBeingAnimatedIn_shouldBePlacedAtTheEndOfList: an item already in
        // the data that shows up as another leaves is not faded and sits at the end.
        Fixture f({ 0, 1, 2, 3, 4 }, 25);
        f.data.Set({ 1, 2, 3, 4 });
        f.h.Pump();
        f.h.Frames(3);
        CHECK_EQ(f.Y(1), 0.0f);
        CHECK_EQ(f.Y(2), 10.0f);
        CHECK_EQ(f.Y(3), 20.0f);
        CHECK_EQ(f.Fade(3), 1.0f);
    }
}

TEST(LazyListItemDisappearanceAnimation) {
    // LazyListItemDisappearanceAnimationTest: fade out over a 64 ms linear tween (4 frames).
    struct Fixture {
        std::map<int, LayoutNode*> nodes;
        std::map<int, kiln::Function<float()>> fades;
        Harness h;
        LazyListState state;
        rt::State<std::vector<int>> data;
        std::optional<float> height;
        bool reverse;
        anim::SpecPtr fadeIn;
        std::set<int> noFadeOut;
        anim::SpecPtr fadeOut = anim::Tween(64, 0, anim::Linear());
        Fixture(std::vector<int> d, std::optional<float> height_, bool reverse_ = false, anim::SpecPtr in = nullptr, std::set<int> noOut = {},
                anim::SpecPtr out = nullptr, bool lookahead = false)
            : data(std::move(d)), height(height_), reverse(reverse_), fadeIn(std::move(in)), noFadeOut(std::move(noOut)) {
            if (out) fadeOut = std::move(out);
            h.Run([this, lookahead] {
                const std::vector<int> d = data.Get();
                const auto body = [this, d] { Column(Modifier{}, [this, d] {
                    Modifier list = Sink(Modifier{}, nodes, -1);
                    list = height ? SizeMod(list, Dp(10), Dp(*height)) : list;
                    LazyListOptions options;
                    options.reverseLayout = reverse;
                    LazyColumn(list, state, [this, d](LazyListScope& s) {
                        s.Items(int(d.size()), [this, d](int i) {
                            const int id = d[std::size_t(i)];
                            fades[id] = LazyItemFadeReader();
                            LazyItemAnimationSpecs specs;
                            specs.fadeIn = fadeIn;
                            specs.placement = nullptr;
                            specs.fadeOut = noFadeOut.count(id) ? nullptr : fadeOut;
                            Box(Sink(SizeMod(AnimateItem(Modifier{}, specs), Dp(10), Dp(10)), nodes, id));
                        }, [d](int i) { return rt::Key(d[std::size_t(i)] + 1); });
                    }, options);
                }); };
                if (lookahead) foundation::LookaheadScope([&, body](ui::LookaheadScope&) { body(); });
                else body();
            });
        }
        float Fade(int id) { return nodes.count(id) && fades.count(id) && fades[id] ? fades[id]() : -1.0f; }
        float Y(int id) { return nodes.count(id) ? nodes[id]->PositionInRoot().y : -1.0f; }
        int Height() { return nodes[-1]->Size().height; }
        // onAnimationFrame: the change lands, then frames at 0, 16, ... 64 ms of the animation.
        void Change(std::vector<int> d) { data.Set(std::move(d)); h.Pump(); h.Frames(1); }
    };
    auto near = [](float a, float b) { return std::abs(a - b) < 0.02f; };
    {
        // oneItemRemoved: the list empties, the item fades out where it was.
        Fixture f({ 0 }, 10);
        f.Change({});
        for (int i = 0; i < 4; ++i) {
            CHECK(near(f.Fade(0), 1.0f - float(i) / 4));
            CHECK_EQ(f.Y(0), 0.0f);
            f.h.Frames(1);
        }
        f.h.Frames(1);
        CHECK(!f.nodes.count(0));
    }
    for (const bool reverse : { false, true }) {
        // Lookahead sees the empty target immediately, approach still draws the outgoing item.
        Fixture f({ 0 }, std::nullopt, reverse, nullptr, {}, nullptr, true);
        f.Change({});
        CHECK(f.state.LayoutInfo().visibleItemsInfo.empty());
        CHECK_EQ(f.state.LayoutInfo().viewportSize.height, 0);
        CHECK_EQ(f.Height(), 10);
        f.h.Frames(2);
        CHECK(near(f.Fade(0), 0.5f));
        CHECK_EQ(f.Y(0), 0.0f);
        f.h.Frames(3);
        CHECK(!f.nodes.count(0));
        CHECK_EQ(f.Height(), 0);
    }
    {
        // threeExistTwoRemoved (and reversed).
        for (const bool reverse : { false, true }) {
            Fixture f({ 0, 1, 2 }, 30, reverse);
            f.Change({ 0 });
            f.h.Frames(2);
            CHECK_EQ(f.Fade(0), 1.0f);
            CHECK(near(f.Fade(1), 0.5f));
            CHECK(near(f.Fade(2), 0.5f));
            CHECK_EQ(f.Y(0), reverse ? 20.0f : 0.0f);
            CHECK_EQ(f.Y(1), reverse ? 10.0f : 10.0f);
            CHECK_EQ(f.Y(2), reverse ? 0.0f : 20.0f);
        }
    }
    {
        // onlyItemWithSpecsIsAnimating.
        Fixture f({ 0, 1 }, 20, false, nullptr, { 0 });
        f.Change({});
        CHECK(!f.nodes.count(0));
        CHECK(near(f.Fade(1), 1.0f));
        CHECK_EQ(f.Y(1), 10.0f);
    }
    {
        // itemRemovedOutsideOfViewportIsNotAnimated.
        Fixture f({ 0, 1, 2, 3 }, 20);
        f.data.Set({ 0, 1, 3 });
        f.h.Pump();
        f.state.ConsumeScrollDelta(5);
        f.h.Pump();
        f.h.Frames(1);
        CHECK(!f.nodes.count(2));
        CHECK_EQ(f.Y(3), 15.0f);
    }
    {
        // itemsBeingRemovedAreAffectingTheContainerSizeForTheDurationOfAnimation (and reversed).
        for (const bool reverse : { false, true }) {
            Fixture f({ 0, 1 }, std::nullopt, reverse);
            CHECK_EQ(f.Height(), 20);
            f.Change({ 0 });
            for (int i = 0; i < 4; ++i) {
                CHECK_EQ(f.Height(), 20);
                CHECK_EQ(f.Y(0), reverse ? 10.0f : 0.0f);
                CHECK_EQ(f.Y(1), reverse ? 0.0f : 10.0f);
                f.h.Frames(1);
            }
            f.h.Frames(1);
            CHECK_EQ(f.Height(), 10);
            CHECK_EQ(f.Y(0), 0.0f);
            CHECK(!f.nodes.count(1));
        }
    }
    for (const bool lookahead : { false, true }) for (const bool reverse : { false, true }) {
        // disappearingItemFollowsScroll: it moves with the item that took its place.
        Fixture f({ 0, 1, 2, 3, 4, 5, 6 }, 40, reverse, nullptr, {}, nullptr, lookahead);
        f.Change({ 0, 2, 3, 4, 5, 6 });
        CHECK_EQ(f.Y(1), reverse ? 20.0f : 10.0f);
        for (const int scrolled : { 4, 8, 12 }) {
            f.state.ConsumeScrollDelta(4);
            f.h.Pump();
            CHECK_EQ(f.Y(1), reverse ? 20.0f + scrolled : 10.0f - scrolled);
            CHECK_EQ(f.Y(1), f.Y(2));
            f.h.Frames(1);
        }
    }
    {
        // reAddItemBeingAnimated_withoutAppearanceAnimation: straight back to opaque.
        Fixture f({ 0 }, 10);
        f.Change({});
        f.h.Frames(2);
        CHECK(near(f.Fade(0), 0.5f));
        f.Change({ 0 });
        CHECK_EQ(f.Fade(0), 1.0f);
    }
    {
        // reAddItemBeingAnimated_withAppearanceAnimation: fades back in from where it is.
        Fixture f({ 0 }, 10, false, anim::Tween(32, 0, anim::Linear()));
        f.Change({});
        f.h.Frames(2);
        CHECK(near(f.Fade(0), 0.5f));
        f.data.Set({ 0 });
        f.h.Pump();
        CHECK(near(f.Fade(0), 0.5f));
        f.h.Frames(2);
        CHECK(near(f.Fade(0), 0.75f));
        f.h.Frames(1);
        CHECK(near(f.Fade(0), 1.0f));
    }
    {
        // removeItemBeingAnimatedForAppearance: fades out from where the fade in got to.
        Fixture f({}, 10, false, anim::Tween(64, 0, anim::Linear()), {}, anim::Tween(32, 0, anim::Linear()));
        f.Change({ 0 });
        f.h.Frames(2);
        CHECK(near(f.Fade(0), 0.5f));
        f.data.Set({});
        f.h.Pump();
        CHECK(near(f.Fade(0), 0.5f));
        f.h.Frames(1);   // the fade out starts at the fade in's last frame (Animatable)
        CHECK(near(f.Fade(0), 0.25f));
        f.h.Frames(1);   // fraction 1: alpha 1 - fraction = 0
        CHECK(!f.nodes.count(0) || near(f.Fade(0), 0.0f));
        f.h.Frames(1);
        CHECK(!f.nodes.count(0));
    }
}

TEST(LazyStickyHeaderOnlyWrapsItsContent) {
    for (const bool grid : { false, true }) for (const bool reverse : { false, true }) {
        std::map<int, LayoutNode*> nodes;
        LazyListState list;
        LazyGridState tiles;
        Harness h;
        const auto type = reverse ? rt::Key(42) : rt::Key::Positional();
        const auto expectedType = reverse ? std::optional{ type } : std::nullopt;
        h.Run([&] {
            Column(Modifier{}, [&] {
                const auto header = [&](int i) {
                    CHECK_EQ(i, 0);
                    Box(Sink(Height(FillMax({}, Axis::Horizontal), Dp(23)), nodes, 1));
                };
                auto m = Sink(FillMax({}, Axis::Horizontal), nodes, 0);
                if (grid) {
                    LazyGridOptions options;
                    options.reverseLayout = reverse;
                    LazyVerticalGrid(m, GridCells::Fixed(2), tiles, [&](LazyGridScope& s) {
                        if (reverse) s.StickyHeader(header, rt::Key(17), type);
                        else s.StickyHeader(header, rt::Key(17));
                    }, options);
                } else {
                    LazyListOptions options;
                    options.reverseLayout = reverse;
                    LazyColumn(m, list, [&](LazyListScope& s) {
                        if (reverse) s.StickyHeader(header, rt::Key(17), type);
                        else s.StickyHeader(header, rt::Key(17));
                    }, options);
                }
            });
        });
        CHECK(nodes.count(0) && nodes.count(1));
        if (!nodes.count(0) || !nodes.count(1)) continue;
        CHECK_EQ(nodes.at(0)->Size(), (IntSize{ 100, 23 }));
        CHECK_EQ(nodes.at(1)->Size(), (IntSize{ 100, 23 }));
        CHECK_EQ(nodes.at(1)->PositionInRoot().y, nodes.at(0)->PositionInRoot().y);
        if (grid) {
            const auto& v = tiles.LayoutInfo().visibleItemsInfo;
            CHECK_EQ(v.size(), 1u);
            CHECK(!v.empty() && v[0].key == rt::Key(17) && v[0].contentType == expectedType);
        } else {
            const auto& v = list.LayoutInfo().visibleItemsInfo;
            CHECK_EQ(v.size(), 1u);
            CHECK(!v.empty() && v[0].key == rt::Key(17) && v[0].contentType == expectedType);
        }
    }
}

TEST(LazyListScrollIndicatorUpstreamCases) {
    // LazyListScrollIndicatorTest, in both orientations. Variable sizes are estimated from the
    // four visible items (including a partially visible fourth item with spacing).
    struct Case {
        const char* name;
        int count, viewport, content, offset = 0;
        int spacing = 0, startPadding = 0, endPadding = 0;
        int startIndex = 0, startOffset = 0, jump = -1, scroll = 0;
        bool reverse = false, variable = false;
    };
    const Case cases[] = {
        { "emptyList", 0, 100, 0 },
        { "whenContentFits", 3, 200, 150 },
        { "uniformSizeItems", 10, 250, 500 },
        { "uniformSizeItems_withItemSpacing", 10, 250, 680, 0, 20 },
        { .name = "variableSizeItems", .count = 10, .viewport = 300, .content = 750, .variable = true },
        { .name = "variableSizeItems_withItemSpacing", .count = 10, .viewport = 300, .content = 930,
          .spacing = 20, .variable = true },
        { "withContentPadding", 10, 250, 550, 0, 0, 20, 30 },
        { .name = "withReverseLayout", .count = 20, .viewport = 250, .content = 1050, .offset = 800,
          .startPadding = 20, .endPadding = 30, .reverse = true },
        { .name = "withInitialScroll", .count = 20, .viewport = 250, .content = 1050, .offset = 125,
          .startPadding = 20, .endPadding = 30, .startIndex = 2, .startOffset = 25 },
        { .name = "reverseLayout_withInitialScroll", .count = 20, .viewport = 250, .content = 1050, .offset = 675,
          .startPadding = 20, .endPadding = 30, .startIndex = 2, .startOffset = 25, .reverse = true },
        { .name = "onScrollByOffset", .count = 20, .viewport = 250, .content = 1000, .offset = 80, .scroll = 80 },
        { .name = "onScrollToIndexAndOffset", .count = 20, .viewport = 250, .content = 1000, .offset = 110, .jump = 2, .scroll = 10 },
        { .name = "withContentPadding_onScroll", .count = 20, .viewport = 250, .content = 1100, .offset = 40,
          .startPadding = 70, .endPadding = 30, .scroll = 40 },
        // The C++ estimates must not overflow signed ints even when only a few items are composed.
        { .name = "largestList", .count = INT_MAX, .viewport = 250, .content = INT_MAX, .offset = INT_MAX,
          .startIndex = 100'000'000 },
        { .name = "largestListReversed", .count = INT_MAX, .viewport = 250, .content = INT_MAX, .offset = INT_MAX,
          .startIndex = 100'000'000, .reverse = true },
    };
    for (const Case& c : cases) for (bool row : { false, true }) {
        LazyListState state(c.startIndex, c.startOffset);
        Harness h;
        h.rootW = h.rootH = 400;
        h.Run([&] {
            Column({}, [&, c, row] {
                LazyListOptions o;
                o.reverseLayout = c.reverse;
                o.arrangement = Arrangement::SpacedBy(Dp(c.spacing));
                const Dp start(c.startPadding), end(c.endPadding);
                o.contentPadding = row ? PaddingValues{ start, Dp(0), end, Dp(0) }
                                       : PaddingValues{ Dp(0), start, Dp(0), end };
                auto m = RequiredSize({}, Dp(row ? c.viewport : 20), Dp(row ? 20 : c.viewport));
                auto items = [c, row](LazyListScope& s) {
                    s.Items(c.count, [c, row](int i) {
                        constexpr int sizes[] = {50, 100, 80, 70, 120};
                        const int size = c.variable ? sizes[i % 5] : 50;
                        Box(RequiredSize({}, Dp(row ? size : 20), Dp(row ? 20 : size)));
                    });
                };
                if (row) LazyRow(m, state, items, o);
                else LazyColumn(m, state, items, o);
            });
        });
        if (c.jump != -1) state.ScrollToItem(c.jump);
        if (c.scroll) state.ScrollBy(float(c.scroll));
        h.Pump();
        const auto* indicator = state.ScrollIndicator();
        CHECK(indicator != nullptr);
        if (!indicator) continue;
        const int offset = indicator->ScrollOffset(), content = indicator->ContentSize(), viewport = indicator->ViewportSize();
        if (offset != c.offset || content != c.content || viewport != c.viewport)
            std::fprintf(stderr, "    %s %s: offset/content/viewport %d/%d/%d (want %d/%d/%d)\n",
                         row ? "row" : "column", c.name, offset, content, viewport, c.offset, c.content, c.viewport);
        CHECK_EQ(offset, c.offset);
        CHECK_EQ(content, c.content);
        CHECK_EQ(viewport, c.viewport);
    }
}

TEST(LazyListsIndexedContent) {
    // LazyListsIndexedTest: count + indexed access is the C++ form of itemsIndexed.
    // The nonzero beyondBoundsItemCount variants use an internal upstream option.
    for (bool row : { false, true }) for (bool partiallyVisible : { false, true }) {
        const std::vector<int> items = partiallyVisible ? std::vector{1, 2, 3, 4} : std::vector{0, 1};
        const int size = partiallyVisible ? 51 : 50;
        std::map<int, LayoutNode*> nodes;
        LazyListState state;
        Harness h;
        h.Run([&] {
            Column({}, [&, items, size] {
                const auto m = RequiredSize({}, Dp(row ? 100 : 20), Dp(row ? 20 : 100));
                auto body = [&, items, size](LazyListScope& s) {
                    s.Items(int(items.size()), [&, items, size](int i) {
                        auto item = row ? FillParentMaxHeight(Width({}, Dp(size))) : FillParentMaxWidth(Height({}, Dp(size)));
                        Box(Sink(item, nodes, 10 * i + items[std::size_t(i)]));
                    });
                };
                if (row) LazyRow(m, state, body);
                else LazyColumn(m, state, body);
            });
        });
        CHECK_EQ(nodes.size(), 2u);
        for (int i = 0; i < 2; ++i) {
            const auto it = nodes.find(10 * i + items[std::size_t(i)]);
            CHECK(it != nodes.end());
            if (it == nodes.end()) continue;
            const auto p = it->second->PositionInRoot();
            CHECK_EQ(row ? p.x : p.y, float(size * i));
        }
    }
}

namespace {
    // A weak node token distinguishes an inactive retained node from an evicted one without
    // keeping it alive in the test. The active nodes must also be actually placed.
    struct ReuseList {
        using Token = std::weak_ptr<const char>;
        std::map<int, LayoutNode*> nodes;
        std::map<int, Token> tokens;
        int measured[2]{};
        Modifier countMeasure[2];
        LazyListState state;
        Harness h;

        ReuseList(int index = 0, float viewport = 45, int types = 0, bool count = false) : state(index) {
            if (count) for (int i = 0; i < 2; ++i) {
                countMeasure[i] = LayoutMod({}, [this, i](MeasureScope& s, Measurable& child, const Constraints& c) {
                    ++measured[i];
                    Placeable& p = child.Measure(c);
                    return s.Layout(p.Width(), p.Height(), [&p](PlacementScope& place) { place.Place(p, 0, 0); });
                });
            }
            h.rootH = 600;
            h.Run([this, viewport, types] {
                Column({}, [this, viewport, types] {
                    LazyColumn(RequiredSize({}, Dp(10), Dp(viewport)), state, [this, types](LazyListScope& s) {
                        auto content = [this](int i) {
                            auto m = i < 2 ? countMeasure[i] : Modifier{};
                            Box(Sink(RequiredSize(m, Dp(10), Dp(30)), nodes, i));
                        };
                        if (types == 2) {
                            const rt::Key reuse("reuse");
                            s.Item([content] { content(0); }, rt::Key::Positional(), rt::Key("not-to-reuse-0"));
                            s.Item([content] { content(1); }, rt::Key::Positional(), reuse);
                            s.Items(100, [content](int i) { content(i + 2); }, {}, [reuse](int i) {
                                const int tag = i + 2;
                                return tag == 10 ? reuse : rt::Key("not-to-reuse-" + std::to_string(tag));
                            });
                        } else if (types == 1) {
                            s.Items(100, content, {}, [](int i) { return rt::Key(i >= 8 ? 1 : 0); });
                        } else {
                            s.Items(100, content);
                        }
                    });
                });
            });
            RememberActive();
        }
        void RememberActive() { for (auto [i, node] : nodes) tokens[i] = node->AliveToken(); }
        void Jump(int i) { state.ScrollToItem(i); h.Pump(); RememberActive(); }
        bool Inactive(int i) const { return !nodes.count(i) && tokens.count(i) && !tokens.at(i).expired(); }
        bool Displayed(int i) const { return nodes.count(i) && nodes.at(i)->IsPlaced(); }
        static bool SameToken(const Token& a, const Token& b) { return !a.owner_before(b) && !b.owner_before(a); }
    };
}

TEST(LazyListReuseRetainsScrolledOffSlots) {
    for (int jump : { 1, 2 }) {   // scroll1/2Item(s)ScrolledOffItem(s)AreKeptForReuse
        ReuseList f;
        f.Jump(jump);
        for (int i = 0; i < jump; ++i) CHECK(f.Inactive(i));
        CHECK(f.Displayed(jump));
        CHECK(f.Displayed(jump + 1));
    }
    {   // scroll3Items2OfScrolledOffItemsAreKeptForReuse
        ReuseList f;
        const auto slot1 = f.tokens.at(1);
        f.Jump(2);
        f.Jump(3);
        CHECK(f.Inactive(0) && f.Inactive(2));
        CHECK(!f.nodes.count(1));
        CHECK(f.Displayed(3) && f.Displayed(4));
        CHECK(ReuseList::SameToken(slot1, f.tokens.at(4)));
    }
    {   // doMultipleScrollsOneByOne
        ReuseList f;
        f.Jump(1);
        f.Jump(2);
        f.Jump(3);
        f.Jump(4);
        for (int i = 0; i < 3; ++i) CHECK(!f.nodes.count(i));
        CHECK(f.Inactive(3));
        CHECK(f.Displayed(4) && f.Displayed(5));
    }
    {   // scrollBackwardOnce
        ReuseList f(10);
        f.Jump(8);
        CHECK(f.Inactive(10) && f.Inactive(11));
        CHECK(f.Displayed(8) && f.Displayed(9));
    }
    {   // scrollBackwardOneByOne
        ReuseList f(10);
        f.Jump(9);
        f.Jump(7);
        f.Jump(6);
        CHECK(f.Inactive(8));
        CHECK(f.Displayed(6) && f.Displayed(7));
    }
}

TEST(LazyListReuseLimitsSlotsPerContentType) {
    for (int types : { 1, 2 }) {   // checkMaxItemsKeptForReuse / differentContentTypes
        ReuseList f(0, 30.0f * (8 * types - 0.5f), types == 2 ? 1 : 0);
        f.Jump(8 * types);
        for (int t = 0; t < types; ++t) {
            for (int i = 0; i < 7; ++i) CHECK(f.Inactive(8 * t + i));
            CHECK(f.tokens.at(8 * t + 7).expired());
        }
        CHECK(f.Displayed(8 * types));
    }
    {   // differentTypesFromDifferentItemCalls
        ReuseList f(0, 75, 2);
        const auto slot1 = f.tokens.at(1);
        f.Jump(2);
        CHECK(f.Inactive(0) && f.Inactive(1));
        f.Jump(9);
        CHECK(f.Inactive(0));
        CHECK(!f.nodes.count(1));
        CHECK(f.Displayed(9) && f.Displayed(10) && f.Displayed(11));
        CHECK(ReuseList::SameToken(slot1, f.tokens.at(10)));
    }
}

TEST(LazyListScrollingBackReusesTheSameSlot) {
    ReuseList f(0, 45, 0, true);
    const auto slot0 = f.tokens.at(0), slot1 = f.tokens.at(1);
    f.Jump(2);
    f.measured[0] = f.measured[1] = 0;
    f.Jump(0);
    CHECK(f.Inactive(2) && f.Inactive(3));
    CHECK(f.Displayed(0) && f.Displayed(1));
    CHECK(ReuseList::SameToken(slot0, f.tokens.at(0)));
    CHECK(ReuseList::SameToken(slot1, f.tokens.at(1)));
    CHECK_EQ(f.measured[0], 0);
    CHECK_EQ(f.measured[1], 0);
}

TEST(LazyListReuseTracksContentTypeChanges) {
    for (const bool parked : { false, true }) {
        std::map<int, LayoutNode*> nodes;
        rt::State<bool> typeChanged(false);
        LazyListState list;
        Harness h;
        h.rootH = 30;
        h.Run([&] {
            const auto typeA = rt::Key("a"), typeB = rt::Key("b");
            const auto firstType = typeChanged.Get() ? typeB : typeA;
            LazyColumn(FillMax(Modifier{}, Axis::Both), list, [&, firstType, typeB, parked](LazyListScope& s) {
                s.Items(3, [&](int i) { Box(Sink(SizeMod(Modifier{}, Dp(100), Dp(30)), nodes, i)); },
                        [](int i) { return rt::Key(1000 + i); }, [firstType, typeB, parked](int i) {
                            if (i == 0) return firstType;
                            return i == (parked ? 1 : 2) ? typeB : rt::Key("other");
                        });
            });
        });
        const auto original = nodes.at(0)->AliveToken();
        auto jump = [&](int i) { list.ScrollToItem(i); h.Pump(); };
        if (parked) { jump(1); jump(2); }  // a compatible slot also waits in the pool
        typeChanged.Set(true);
        h.Pump();
        if (parked) {
            jump(0);  // exact key takes precedence over the other same-type slot
            CHECK(nodes.contains(0) && ReuseList::SameToken(original, nodes.at(0)->AliveToken()));
        } else {
            jump(1);
            jump(2);  // the parked slot is compatible with its new type, not its old type
            CHECK(nodes.contains(2) && ReuseList::SameToken(original, nodes.at(2)->AliveToken()));
        }
    }
}

TEST(LazyListRetainedMeasureDoesNotHideStateOrDensityChanges) {
    for (bool stateRead : { false, true }) {
        rt::State<int> height{30};
        std::map<int, LayoutNode*> nodes;
        LazyListState list;
        Harness h;
        // Reuse the exact same modifier element so a successful check depends on the
        // measurement cache being invalidated, not on a different modifier instance.
        Modifier size = LayoutMod({}, [&, stateRead](MeasureScope& s, Measurable& inner, const Constraints&) {
            const int pixels = stateRead ? height.Get() : s.RoundToPx(Dp(30));
            Placeable& p = inner.Measure({ 10, 10, pixels, pixels });
            return s.Layout(p.Width(), p.Height(), [&p](PlacementScope& place) { place.Place(p, 0, 0); });
        });
        h.Run([&] {
            Column({}, [&] {
                LazyColumn(Height(FillMax({}, Axis::Horizontal), Dp(45)), list, [&](LazyListScope& s) {
                    s.Items(100, [&](int i) { Box(Sink(size, nodes, i)); });
                });
            });
        });
        const auto prior = nodes.at(0)->AliveToken();
        CHECK_EQ(nodes.at(0)->Size().height, 30);
        list.ScrollToItem(2);
        h.Pump();
        CHECK(!nodes.count(0) && !prior.expired());
        if (stateRead) height.Set(37);
        else h.owner.SetDensity({2, 1});
        h.Pump();
        list.ScrollToItem(0);
        h.Pump();
        CHECK(nodes.count(0));
        if (!nodes.count(0)) continue;
        CHECK(ReuseList::SameToken(prior, nodes.at(0)->AliveToken()));
        CHECK_EQ(nodes.at(0)->Size().height, stateRead ? 37 : 60);
    }
}
