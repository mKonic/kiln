// LazyStaggeredGridItemPlacementAnimationTest and LazyGridItemPlacementAnimationTest
// (compose/foundation lazy-tests): vertical and horizontal staggered and regular grids, with and
// without reverseLayout. The cases both suites share run on both layouts. Item tags are node
// keys; positions are (cross, main) offsets in the grid.
#include "Check.h"
#include <kiln/Function.h>

#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Lazy.h"
#include <cmath>
#include <climits>
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::ui;

namespace {
    struct TagSink { std::map<int, LayoutNode*>* map; int key; bool operator==(const TagSink&) const = default; };
    struct TagSinkNode final : ModifierNode {
        TagSink params;
        explicit TagSinkNode(TagSink p) : params(p) {}
        void OnParamsChanged() { (*params.map)[params.key] = Owner(); }
        void OnAttach() override { (*params.map)[params.key] = Owner(); }
        void OnDetach() override { params.map->erase(params.key); }
    };
    Modifier Tag(Modifier m, std::map<int, LayoutNode*>& map, int key) { return m.With<TagSinkNode>(TagSink{ &map, key }); }

    constexpr float kItem = 40, kItem2 = 24, kItem3 = 16, kContainer = kItem * 5, kSpacing = 8, kItemSpacing = kItem + kSpacing;
    constexpr int kContainerTag = -1;

    anim::SpecPtr Linear(int ms = 64) { return anim::Tween(ms, 0, anim::Linear()); }

    // (tag, cross, main): AxisOffset(crossAxis, mainAxis).
    using Expect = std::vector<std::tuple<int, float, float>>;

    // The upstream LazyStaggeredGrid / Item helpers: requiredHeightIn(min, max) and a required
    // cross size of cells * 40 px (vertical grids: crossAxisSize if set), items 40 px along the
    // main axis with the 64 ms linear placement spec (null: no animateItem).
    struct Grid {
        std::map<int, LayoutNode*> nodes;
        std::unique_ptr<LazyStaggeredGridState> stateHolder;   // outlives the composition
        std::unique_ptr<LazyGridState> gridState;
        Owner owner;
        std::int64_t frameNs = 0;
        int measures = 0;
        LazyStaggeredGridState* state = nullptr;

        rt::State<std::vector<int>> data{ std::vector<int>{} };
        rt::State<std::map<int, float>> sizes{ std::map<int, float>{} };   // main-axis size by tag
        rt::State<int> cells{ 1 };
        rt::State<float> minSize{ 0.0f }, maxSize{ kContainer }, spacing{ 0.0f };
        std::map<int, anim::SpecPtr> specs;   // by tag; missing: Linear()
        std::set<int> noAnim, fullLine;
        std::map<int, int> spans;              // regular grids: GridItemSpan by tag
        bool regular = false;                  // LazyVerticalGrid / LazyHorizontalGrid
        rt::State<std::optional<Arrangement>> arrangement{ std::nullopt };   // regular grids: main-axis arrangement
        std::optional<float> crossSize;
        float startPadding = 0, endPadding = 0;
        bool vertical = true, reverse = false;
        int startIndex = 0;
        bool twoChildren = false;      // each item also has a child tagged tag + 1
        std::set<int> secondNoAnim;    // ... without animateItem
        rt::Composition composition{ owner.Root(), rt::Dispatcher::Main() };

        Grid(bool vertical_, bool reverse_, bool regular_ = false) : regular(regular_), vertical(vertical_), reverse(reverse_) { owner.SetDensity({ 1, 1 }); }
        void Pump() { rt::Composition::RecomposeAll(); owner.MeasureAndLayout({ 400, 400 }); }
        void Frames(int n) { for (int i = 0; i < n; ++i) { frameNs += 16'000'000; rt::Dispatcher::Main().RunFrame(frameNs); Pump(); } }

        void Item(int tag) {
            Modifier m;
            if (!noAnim.count(tag)) {
                LazyItemAnimationSpecs s;
                s.fadeIn = nullptr;
                s.fadeOut = nullptr;
                auto it = specs.find(tag);
                s.placement = it != specs.end() ? it->second : Linear();
                m = AnimateItem(m, s);
            }
            const float size = sizes.Get().count(tag) ? sizes.Get().at(tag) : kItem;
            // requiredHeight: the main axis is unbounded, so Height gives the same size.
            Box(Tag(vertical ? Height(m, Dp(size)) : Width(m, Dp(size)), nodes, tag));
        }
        void Start(std::vector<int> d) {
            data.Set(std::move(d));
            stateHolder = std::make_unique<LazyStaggeredGridState>(startIndex);
            gridState = std::make_unique<LazyGridState>(startIndex);
            state = stateHolder.get();
            composition.SetContent([this] {
                LazyStaggeredGridState& st = *state;
                const std::vector<int> d = data.Get();
                const int n = cells.Get();
                Box({}, Alignment::TopStart(), false, [this, d, n, &st] {
                    LazyStaggeredGridOptions o;
                    o.reverseLayout = reverse;
                    o.mainAxisItemSpacing = Dp(spacing.Get());
                    o.contentPadding = vertical ? PaddingValues{ Dp(0), Dp(startPadding), Dp(0), Dp(endPadding) }
                                                : PaddingValues{ Dp(startPadding), Dp(0), Dp(endPadding), Dp(0) };
                    const Dp min(minSize.Get()), max(maxSize.Get());
                    const Dp cross(vertical ? crossSize.value_or(kItem * float(n)) : kItem * float(n));
                    Modifier m = vertical ? SizeIn({}, cross, min, cross, max, false) : SizeIn({}, min, cross, max, cross, false);
                    m = LayoutMod(m, [this](MeasureScope& scope, Measurable& inner, const Constraints& c) {
                        ++measures;
                        Placeable& p = inner.Measure(c);
                        return scope.Layout(p.Width(), p.Height(), [&p](PlacementScope& place) { place.Place(p, 0, 0); });
                    });
                    auto content = [this, d](LazyStaggeredGridScope& s) {
                        for (const int tag : d) {
                            s.Item([this, tag] {
                                Item(tag);
                                if (twoChildren) {
                                    if (secondNoAnim.count(tag)) noAnim.insert(tag + 1);
                                    Item(tag + 1);
                                }
                            }, rt::Key(tag + 1000), fullLine.count(tag) > 0);
                        }
                    };
                    if (regular) {
                        LazyGridOptions go;
                        go.reverseLayout = reverse;
                        go.contentPadding = o.contentPadding;
                        go.mainAxisArrangement = arrangement.Get();
                        if (!go.mainAxisArrangement && spacing.Get() != 0) go.mainAxisArrangement = Arrangement::SpacedBy(Dp(spacing.Get()));
                        auto cellsContent = [this, d](LazyGridScope& s) {
                            for (const int tag : d) {
                                kiln::Function<int(const GridItemSpanScope&)> span;
                                if (fullLine.count(tag)) span = [](const GridItemSpanScope& sc) { return sc.maxLineSpan; };
                                else if (spans.count(tag)) span = [n = spans.at(tag)](const GridItemSpanScope&) { return n; };
                                s.Item([this, tag] {
                                    Item(tag);
                                    if (twoChildren) {
                                        if (secondNoAnim.count(tag)) noAnim.insert(tag + 1);
                                        Item(tag + 1);
                                    }
                                }, rt::Key(tag + 1000), std::move(span));
                            }
                        };
                        if (vertical) LazyVerticalGrid(Tag(m, nodes, kContainerTag), GridCells::Fixed(n), *gridState, cellsContent, go);
                        else LazyHorizontalGrid(Tag(m, nodes, kContainerTag), GridCells::Fixed(n), *gridState, cellsContent, go);
                    } else if (vertical) LazyVerticalStaggeredGrid(Tag(m, nodes, kContainerTag), GridCells::Fixed(n), st, content, o);
                    else LazyHorizontalStaggeredGrid(Tag(m, nodes, kContainerTag), GridCells::Fixed(n), st, content, o);
                });
            });
            Pump();
        }
        void Change(std::vector<int> d) { data.Set(std::move(d)); }
        // onAnimationFrame: idle, one frame (the animations start), then every 16 ms to `ms`.
        template <class F> void OnAnimationFrame(F&& onFrame, int ms = 64) {
            Pump();
            Frames(1);
            for (int t = 0; t <= ms; t += 16) {
                onFrame(float(t) / float(ms));
                if (t < ms) Frames(1);
            }
        }
        LazyStateBase& Scrolling() { return regular ? static_cast<LazyStateBase&>(*gridState) : *state; }
        void ScrollBy(float px) { Scrolling().ScrollBy(px); Pump(); }
        void ScrollToItem(int index, int offset = 0) { if (regular) gridState->ScrollToItem(index, offset); else state->ScrollToItem(index, offset); }
        IntSize SizeOf(int tag) const { return nodes.at(tag)->Size(); }
        Offset Rel(int tag) const {
            const auto [x, y] = nodes.at(tag)->PositionInRoot();
            const auto [cx, cy] = nodes.at(kContainerTag)->PositionInRoot();
            return { float(RoundJava(x - cx)), float(RoundJava(y - cy)) };
        }
        // assertPositions: with reverseLayout the expected main-axis offsets count from the end.
        bool Positions(const Expect& expected, float fraction = -1, std::optional<bool> autoReverse = std::nullopt) {
            bool ok = true;
            for (const auto& [tag, c, m] : expected) {
                if (!nodes.count(tag) || !nodes.at(tag)->IsPlaced()) {
                    std::fprintf(stderr, "    tag %d is not placed (fraction %.3f, vertical %d, reverse %d)\n", tag, double(fraction), int(vertical), int(reverse));
                    ok = false;
                    continue;
                }
                int wantMain = int(std::lround(m));
                const int wantCross = int(std::lround(c));
                if (autoReverse.value_or(reverse)) {
                    const IntSize container = SizeOf(kContainerTag), item = SizeOf(tag);
                    wantMain = (vertical ? container.height - item.height : container.width - item.width) - wantMain;
                }
                const Offset at = Rel(tag);
                const int gotMain = int(vertical ? at.y : at.x), gotCross = int(vertical ? at.x : at.y);
                if (gotMain != wantMain || gotCross != wantCross) {
                    std::fprintf(stderr, "    tag %d at (%d, %d), want (%d, %d) (fraction %.3f, vertical %d, reverse %d)\n", tag, gotCross, gotMain,
                                 wantCross, wantMain, double(fraction), int(vertical), int(reverse));
                    ok = false;
                }
            }
            return ok;
        }
        // assertIsNotDisplayed: not placed, or outside the grid.
        bool Hidden(int tag) const {
            if (!nodes.count(tag) || !nodes.at(tag)->IsPlaced()) return true;
            const IntSize container = SizeOf(kContainerTag), item = SizeOf(tag);
            const Offset at = Rel(tag);
            const float main = vertical ? at.y : at.x;
            const int size = vertical ? item.height : item.width, length = vertical ? container.height : container.width;
            return main >= float(length) || main + float(size) <= 0;
        }
        // assertDoesNotExist.
        bool Absent(int tag) const { return !nodes.count(tag); }
        // visibleItemsInfo keys and offsets, as (cross, main).
        std::vector<std::tuple<int, int, int>> LayoutInfo() const {
            std::vector<std::tuple<int, int, int>> out;
            for (const auto& i : regular ? gridState->LayoutInfo().visibleItemsInfo : state->LayoutInfo().visibleItemsInfo)
                for (const int tag : data.Peek())
                    if (rt::Key(tag + 1000) == i.key) out.emplace_back(tag, vertical ? i.offset.x : i.offset.y, vertical ? i.offset.y : i.offset.x);
            return out;
        }
    };

    using Info = std::vector<std::tuple<int, int, int>>;

    // Staggered grids; with `both`, regular grids too (the cases the two suites share).
    template <class Body> void ForGridVariants(Body&& body, bool both = true) {
        for (bool regular : { false, true }) {
            if (regular && !both) continue;
            for (bool vertical : { true, false })
                for (bool reverse : { false, true }) body(vertical, reverse, regular);
        }
    }

    // `expected` with the entries whose main offset passes `visible`; the others must be hidden.
    struct Visible {
        Grid& g;
        Expect out;
        bool ok = true;
        void Add(int tag, float cross, float main, bool visible) {
            if (visible) out.emplace_back(tag, cross, main);
            else if (!g.Hidden(tag)) {
                std::fprintf(stderr, "    tag %d should not be displayed\n", tag);
                ok = false;
            }
        }
        bool Check(float fraction) { return g.Positions(out, fraction) && ok; }
    };
}

TEST(LazyStaggeredPlacementReordersItems) {
    ForGridVariants([](bool vertical, bool reverse, bool regular) {
        {   // reorderTwoItems
            Grid g(vertical, reverse, regular);
            g.Start({ 0, 1 });
            CHECK(g.Positions({ { 0, 0, 0 }, { 1, 0, kItem } }));
            g.Change({ 1, 0 });
            g.OnAnimationFrame([&](float f) { CHECK(g.Positions({ { 0, 0, kItem * f }, { 1, 0, kItem - kItem * f } }, f)); });
        }
        {   // reorderTwoByTwoItems
            Grid g(vertical, reverse, regular);
            g.cells.Set(2);
            g.Start({ 0, 1, 2, 3 });
            CHECK(g.Positions({ { 0, 0, 0 }, { 1, kItem, 0 }, { 2, 0, kItem }, { 3, kItem, kItem } }));
            g.Change({ 3, 2, 1, 0 });
            g.OnAnimationFrame([&](float f) {
                const float inc = kItem * f, dec = kItem - kItem * f;
                CHECK(g.Positions({ { 0, inc, inc }, { 1, dec, inc }, { 2, inc, dec }, { 3, dec, dec } }, f));
            });
        }
        {   // reorderTwoItems_layoutInfoHasFinalPositions
            Grid g(vertical, reverse, regular);
            g.cells.Set(2);
            g.Start({ 0, 1, 2, 3 });
            const int s = int(kItem);
            CHECK(g.LayoutInfo() == (Info{ { 0, 0, 0 }, { 1, s, 0 }, { 2, 0, s }, { 3, s, s } }));
            g.Change({ 3, 2, 1, 0 });
            g.OnAnimationFrame([&](float) { CHECK(g.LayoutInfo() == (Info{ { 3, 0, 0 }, { 2, s, 0 }, { 1, 0, s }, { 0, s, s } })); });
        }
        {   // reorderFirstAndLastItems
            Grid g(vertical, reverse, regular);
            g.Start({ 0, 1, 2, 3, 4 });
            CHECK(g.Positions({ { 0, 0, 0 }, { 1, 0, kItem }, { 2, 0, kItem * 2 }, { 3, 0, kItem * 3 }, { 4, 0, kItem * 4 } }));
            g.Change({ 4, 1, 2, 3, 0 });
            g.OnAnimationFrame([&](float f) {
                CHECK(g.Positions({ { 0, 0, kItem * 4 * f }, { 1, 0, kItem }, { 2, 0, kItem * 2 }, { 3, 0, kItem * 3 }, { 4, 0, kItem * 4 - kItem * 4 * f } }, f));
            });
        }
        {   // moveFirstItemToEndCausingAllItemsToAnimate
            Grid g(vertical, reverse, regular);
            g.cells.Set(2);
            g.Start({ 0, 1, 2, 3, 4, 5 });
            CHECK(g.Positions({ { 0, 0, 0 }, { 1, kItem, 0 }, { 2, 0, kItem }, { 3, kItem, kItem }, { 4, 0, kItem * 2 }, { 5, kItem, kItem * 2 } }));
            g.Change({ 1, 2, 3, 4, 5, 0 });
            g.OnAnimationFrame([&](float f) {
                const float inc = kItem * f, dec = kItem - kItem * f;
                CHECK(g.Positions({ { 0, inc, kItem * 2 * f }, { 1, dec, 0 }, { 2, inc, kItem - kItem * f }, { 3, dec, kItem },
                                    { 4, inc, kItem * 2 - kItem * f }, { 5, dec, kItem * 2 } }, f));
            });
        }
        {   // onlyItemsWithModifierAnimates
            Grid g(vertical, reverse, regular);
            g.noAnim = { 0, 2, 4 };
            g.Start({ 0, 1, 2, 3, 4 });
            g.Change({ 1, 2, 3, 4, 0 });
            g.OnAnimationFrame([&](float f) {
                CHECK(g.Positions({ { 0, 0, kItem * 4 }, { 1, 0, kItem - kItem * f }, { 2, 0, kItem }, { 3, 0, kItem * 3 - kItem * f }, { 4, 0, kItem * 3 } }, f));
            });
        }
        {   // animationsWithDifferentDurations
            Grid g(vertical, reverse, regular);
            g.specs = { { 1, Linear(128) }, { 3, Linear(128) } };
            g.Start({ 0, 1, 2, 3, 4 });
            g.Change({ 1, 2, 3, 4, 0 });
            g.OnAnimationFrame([&](float f) {
                const float s = std::min(1.0f, f * 2);
                CHECK(g.Positions({ { 0, 0, kItem * 4 * s }, { 1, 0, kItem - kItem * f }, { 2, 0, kItem * 2 - kItem * s }, { 3, 0, kItem * 3 - kItem * f },
                                    { 4, 0, kItem * 4 - kItem * s } }, f));
            }, 128);
        }
        {   // multipleChildrenPerItem
            Grid g(vertical, reverse, regular);
            g.twoChildren = true;
            g.Start({ 0, 2 });
            CHECK(g.Positions({ { 0, 0, 0 }, { 1, 0, 0 }, { 2, 0, kItem }, { 3, 0, kItem } }));
            g.Change({ 2, 0 });
            g.OnAnimationFrame([&](float f) {
                CHECK(g.Positions({ { 0, 0, kItem * f }, { 1, 0, kItem * f }, { 2, 0, kItem - kItem * f }, { 3, 0, kItem - kItem * f } }, f));
            });
        }
        {   // multipleChildrenPerItemSomeDoNotAnimate
            Grid g(vertical, reverse, regular);
            g.twoChildren = true;
            g.secondNoAnim = { 0, 2 };
            g.Start({ 0, 2 });
            g.Change({ 2, 0 });
            g.OnAnimationFrame([&](float f) {
                CHECK(g.Positions({ { 0, 0, kItem * f }, { 1, 0, kItem }, { 2, 0, kItem - kItem * f }, { 3, 0, 0 } }, f));
            });
        }
    });
}

TEST(LazyStaggeredPlacementSizeChanges) {
    ForGridVariants([](bool vertical, bool reverse, bool regular) {
        {   // itemSizeChangeAnimatesNextItems
            Grid g(vertical, reverse, regular);
            g.minSize.Set(kItem * 5);
            g.maxSize.Set(kItem * 5);
            g.Start({ 0, 1, 2, 3 });
            g.sizes.Set({ { 1, kItem * 2 } });
            g.Frames(1);   // the change lands on this frame
            CHECK_EQ(vertical ? g.SizeOf(1).height : g.SizeOf(1).width, int(kItem * 2));
            g.OnAnimationFrame([&](float f) {
                CHECK(g.Positions({ { 0, 0, 0 }, { 1, 0, kItem }, { 2, 0, kItem * 2 + kItem * f }, { 3, 0, kItem * 3 + kItem * f } }, f));
            });
        }
        if (!regular) {   // animateSpacingChange
            Grid g(vertical, reverse, regular);
            g.minSize.Set(kContainer);
            g.Start({ 0, 1 });
            CHECK(g.Positions({ { 0, 0, 0 }, { 1, 0, kItem } }));
            g.spacing.Set(kSpacing);
            g.Frames(1);   // the change lands on this frame
            g.OnAnimationFrame([&](float f) { CHECK(g.Positions({ { 0, 0, 0 }, { 1, 0, kItem + kSpacing * f } }, f)); });
        }
        {   // moveItemToEndCausingNextItemsToAnimate_withContentPadding
            Grid g(vertical, reverse, regular);
            g.startPadding = 8;
            g.endPadding = 12;
            g.Start({ 0, 1, 2, 3, 4 });
            const float start = reverse ? 12 : 8;
            CHECK(g.Positions({ { 0, 0, start }, { 1, 0, start + kItem }, { 2, 0, start + kItem * 2 }, { 3, 0, start + kItem * 3 }, { 4, 0, start + kItem * 4 } }));
            g.Change({ 0, 2, 3, 4, 1 });
            g.OnAnimationFrame([&](float f) {
                CHECK(g.Positions({ { 0, 0, start }, { 1, 0, start + kItem + kItem * 3 * f }, { 2, 0, start + kItem * 2 - kItem * f },
                                    { 3, 0, start + kItem * 3 - kItem * f }, { 4, 0, start + kItem * 4 - kItem * f } }, f));
            });
        }
        {   // noAnimationWhenParentSizeShrinks
            Grid g(vertical, reverse, regular);
            g.maxSize.Set(kItem * 3);
            g.Start({ 0, 1, 2 });
            g.maxSize.Set(kItem * 2);
            g.OnAnimationFrame([&](float f) {
                CHECK(g.Positions({ { 0, 0, 0 }, { 1, 0, kItem } }, f));
                CHECK(g.Hidden(2));
            });
        }
        {   // noAnimationWhenParentSizeExpands
            Grid g(vertical, reverse, regular);
            g.maxSize.Set(kItem * 2);
            g.Start({ 0, 1, 2 });
            g.maxSize.Set(kItem * 3);
            g.OnAnimationFrame([&](float f) { CHECK(g.Positions({ { 0, 0, 0 }, { 1, 0, kItem }, { 2, 0, kItem * 2 } }, f)); });
        }
        if (!regular) {   // columnCountChange: no animation (upstream: todo, when removal is supported). Upstream
            // asserts item 1's stale bounds: it stays composed, no longer placed. Here it must not
            // be displayed or slide anywhere either.
            Grid g(vertical, reverse, regular);
            g.cells.Set(2);
            g.maxSize.Set(kItem);
            g.crossSize = kItem * 2;
            g.Start({ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 });
            CHECK(g.Positions({ { 0, 0, 0 }, { 1, kItem, 0 } }));
            g.cells.Set(1);
            g.OnAnimationFrame([&](float f) {
                CHECK(g.Positions({ { 0, 0, 0 } }, f));
                CHECK(g.Hidden(1));
            });
        }
        {   // interruptedSizeChange
            Grid g(vertical, reverse, regular);
            const auto spec = anim::Spring(1, anim::spring::StiffnessMedium, 1);
            g.specs = { { 0, spec }, { 1, spec } };
            g.minSize.Set(kContainer);
            g.Start({ 0, 1 });
            g.sizes.Set({ { 0, kItem2 } });
            constexpr std::int64_t frame = 16'000'000;
            const anim::Vec from{ kItem }, to{ kItem2 }, zero{};
            auto value = [&](int f, anim::Vec a, anim::Vec b, anim::Vec velocity = {}) { return spec->ValueAt(f * frame, a, b, velocity, 1)[0]; };
            g.OnAnimationFrame([&](float f) { CHECK(g.Positions({ { 0, 0, 0 }, { 1, 0, value(int(f), from, to) } }, f)); }, 16);
            g.sizes.Set({ { 0, 0 } });
            g.Frames(1);   // the old spring advances once more before this frame's measure
            const float at = value(2, from, to);
            const auto velocity = spec->VelocityAt(2 * frame, from, to, zero, 1);
            CHECK(g.Positions({ { 0, 0, 0 }, { 1, 0, at } }, 0));
            g.Frames(1);
            CHECK(g.Positions({ { 0, 0, 0 }, { 1, 0, value(1, { float(std::lround(at)) }, zero, velocity) } }, 1));
        }
    });
}

TEST(LazyStaggeredPlacementMovesOutOfBounds) {
    ForGridVariants([](bool vertical, bool reverse, bool regular) {
        {   // moveItemToTheBottomOutsideOfBounds
            Grid g(vertical, reverse, regular);
            const float size = kItem * 3;
            g.cells.Set(2);
            g.maxSize.Set(size);
            g.Start({ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 });
            CHECK(g.Positions({ { 0, 0, 0 }, { 1, kItem, 0 }, { 2, 0, kItem }, { 3, kItem, kItem }, { 4, 0, kItem * 2 }, { 5, kItem, kItem * 2 } }));
            g.Change({ 0, 8, 2, 3, 4, 5, 6, 7, 1, 9, 10, 11 });
            g.OnAnimationFrame([&](float f) {
                const float item1 = size * f, item8 = size - size * f;
                Visible v{ g };
                v.Add(0, 0, 0, true);
                v.Add(1, kItem, item1, item1 < size);
                v.Add(2, 0, kItem, true);
                v.Add(3, kItem, kItem, true);
                v.Add(4, 0, kItem * 2, true);
                v.Add(5, kItem, kItem * 2, true);
                v.Add(8, kItem, item8, item8 < size);
                CHECK(v.Check(f));
            });
        }
        {   // moveItemToTheTopOutsideOfBounds
            Grid g(vertical, reverse, regular);
            g.cells.Set(2);
            g.maxSize.Set(kItem * 3);
            g.startIndex = 6;
            g.Start({ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 });
            CHECK(g.Positions({ { 6, 0, 0 }, { 7, kItem, 0 }, { 8, 0, kItem }, { 9, kItem, kItem }, { 10, 0, kItem * 2 }, { 11, kItem, kItem * 2 } }));
            g.Change({ 0, 8, 2, 3, 4, 5, 6, 7, 1, 9, 10, 11 });
            g.OnAnimationFrame([&](float f) {
                const float item8 = kItem - kItem * 2 * f, item1 = -kItem + kItem * 2 * f;
                Visible v{ g };
                v.Add(1, 0, item1, item1 > -kItem);
                v.Add(6, 0, 0, true);
                v.Add(7, kItem, 0, true);
                v.Add(8, 0, item8, item8 > -kItem);
                v.Add(9, kItem, kItem, true);
                v.Add(10, 0, kItem * 2, true);
                v.Add(11, kItem, kItem * 2, true);
                CHECK(v.Check(f));
            });
        }
        {   // moveFirstItemToEndCausingAllItemsToAnimate_withSpacing
            Grid g(vertical, reverse, regular);
            g.cells.Set(2);
            g.spacing.Set(kSpacing);
            g.Start({ 0, 1, 2, 3, 4, 5, 6, 7 });
            g.Change({ 1, 2, 3, 4, 5, 6, 7, 0 });
            g.OnAnimationFrame([&](float f) {
                const float inc = f * kItem, dec = kItem - kItem * f, s = kItemSpacing;
                CHECK(g.Positions({ { 0, inc, s * 3 * f }, { 1, dec, 0 }, { 2, inc, s - s * f }, { 3, dec, s }, { 4, inc, s * 2 - s * f }, { 5, dec, s * 2 },
                                    { 6, inc, s * 3 - s * f }, { 7, dec, s * 3 } }, f));
            });
        }
        {   // moveItemToTheBottomOutsideOfBounds_withSpacing
            Grid g(vertical, reverse, regular);
            const float size = kItem * 3 + kSpacing * 2, s = kItemSpacing;
            g.cells.Set(2);
            g.maxSize.Set(size);
            g.spacing.Set(kSpacing);
            g.Start({ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 });
            CHECK(g.Positions({ { 0, 0, 0 }, { 1, kItem, 0 }, { 2, 0, s }, { 3, kItem, s }, { 4, 0, s * 2 }, { 5, kItem, s * 2 } }));
            g.Change({ 0, 8, 2, 3, 4, 5, 6, 7, 1, 9 });
            const float after = kItem * 3 + kSpacing * 3;
            g.OnAnimationFrame([&](float f) {
                const float item1 = after * f, item8 = after - after * f;
                Expect e{ { 0, 0, 0 }, { 2, 0, s }, { 3, kItem, s }, { 4, 0, s * 2 }, { 5, kItem, s * 2 } };
                if (item1 < size) e.emplace_back(1, kItem, item1);
                if (item8 < size) e.emplace_back(8, kItem, item8);
                CHECK(g.Positions(e, f));
            });
        }
        {   // moveItemToTheTopOutsideOfBounds_withSpacing
            Grid g(vertical, reverse, regular);
            const float s = kItemSpacing;
            g.cells.Set(2);
            g.maxSize.Set(kItem * 3 + kSpacing * 2);
            g.spacing.Set(kSpacing);
            g.startIndex = 4;
            g.Start({ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 });
            CHECK(g.Positions({ { 4, 0, 0 }, { 5, kItem, 0 }, { 6, 0, s }, { 7, kItem, s }, { 8, 0, s * 2 }, { 9, kItem, s * 2 } }));
            g.Change({ 0, 8, 2, 3, 4, 5, 6, 7, 1, 9, 10, 11 });
            g.OnAnimationFrame([&](float f) {
                const float item1 = -s + s * 3 * f, item8 = s * 2 - s * 3 * f;
                Expect e{ { 4, 0, 0 }, { 5, kItem, 0 }, { 6, 0, s }, { 7, kItem, s }, { 9, kItem, s * 2 } };
                if (item1 > -kItem) e.emplace_back(1, 0, item1);
                if (item8 > -kItem) e.emplace_back(8, 0, item8);
                CHECK(g.Positions(e, f));
            });
        }
        if (!regular) {   // moveItemToTheTopOutsideOfBounds_differentSizes
            Grid g(vertical, reverse, regular);
            g.cells.Set(2);
            g.maxSize.Set(kItem2 * 2);
            g.startIndex = 6;
            g.sizes.Set({ { 2, kItem3 }, { 6, kItem2 }, { 9, kItem2 }, { 7, kItem3 } });
            g.Start({ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 });
            CHECK(g.Positions({ { 6, 0, 0 }, { 7, kItem, 0 }, { 8, kItem, kItem3 }, { 9, 0, kItem2 } }));
            g.Change({ 0, 1, 8, 3, 4, 5, 6, 7, 2, 9, 10, 11 });
            g.OnAnimationFrame([&](float f) {
                CHECK(g.Absent(3));
                CHECK(g.Absent(4));
                CHECK(g.Absent(5));
                const float item2 = -kItem3 + (kItem3 + kItem3) * f, item8 = kItem3 - (kItem3 + kItem) * f;
                Visible v{ g };
                v.Add(8, kItem, item8, item8 > -kItem);
                v.Add(6, 0, 0, true);
                v.Add(7, kItem, 0, true);
                v.Add(2, kItem, item2, item2 > -kItem3);
                v.Add(9, 0, kItem2, true);
                CHECK(v.Check(f));
            });
        }
        if (!regular) {   // moveItemToTheBottomOutsideOfBounds_differentSizes
            Grid g(vertical, reverse, regular);
            g.cells.Set(2);
            g.maxSize.Set(kItem2 * 2);
            g.sizes.Set({ { 0, kItem2 }, { 3, kItem2 }, { 1, kItem3 }, { 2, kItem }, { 8, kItem3 } });
            g.Start({ 0, 1, 2, 3, 4, 5, 6, 7, 8 });
            CHECK(g.Positions({ { 0, 0, 0 }, { 1, kItem, 0 }, { 2, kItem, kItem3 }, { 3, 0, kItem2 } }));
            g.Change({ 0, 1, 8, 3, 4, 5, 6, 7, 2, 9, 10, 11 });
            const float after = kItem2 * 3;
            g.OnAnimationFrame([&](float f) {
                const float item2 = kItem3 + (after - kItem3) * f, item8 = after - (after - kItem3) * f;
                Visible v{ g };
                v.Add(0, 0, 0, true);
                v.Add(1, kItem, 0, true);
                v.Add(8, kItem, item8, item8 < after);
                v.Add(3, 0, kItem2, true);
                v.Add(2, kItem, item2, item2 < after);
                CHECK(v.Check(f));
            });
        }
        if (!regular) {   // animatingItemWithPreviousIndexLargerThanTheNewItemCount
            Grid g(vertical, reverse, regular);
            const float size = kItem * 2;
            g.maxSize.Set(size);
            g.Start({ 0, 1, 2, 3, 4, 5, 6, 7 });
            CHECK(g.LayoutInfo() == (Info{ { 0, 0, 0 }, { 1, 0, int(kItem) } }));
            g.Change({ 0, 6 });
            g.OnAnimationFrame([&](float f) {
                const float item6 = size - (size - kItem) * f;
                Visible v{ g };
                v.Add(0, 0, 0, true);
                v.Add(6, 0, item6, item6 < size);
                CHECK(v.Check(f));
            });
        }
        {   // animatingItemsWithPreviousIndexLargerThanTheNewItemCount_differentSpans
            Grid g(vertical, reverse, regular);
            const float size = kItem * 2;
            g.cells.Set(2);
            g.maxSize.Set(size);
            g.fullLine = { 6 };
            g.Start({ 0, 1, 2, 3, 4, 5, 6 });
            const int s = int(kItem);
            CHECK(g.LayoutInfo() == (Info{ { 0, 0, 0 }, { 1, s, 0 }, { 2, 0, s }, { 3, s, s } }));
            g.Change({ 0, 4, 6 });
            g.OnAnimationFrame([&](float f) {
                const float item4 = size - size * f, item6 = size + kItem - size * f;
                Visible v{ g };
                v.Add(0, 0, 0, true);
                v.Add(4, kItem, item4, item4 < size);
                v.Add(6, 0, item6, item6 < size);
                CHECK(v.Check(f));
            });
        }
        {   // itemWithSpecsIsMovingOut
            Grid g(vertical, reverse, regular);
            const float size = kItem * 2;
            g.maxSize.Set(size);
            g.noAnim = { 0, 2, 3 };
            g.Start({ 0, 1, 2, 3 });
            g.Change({ 0, 2, 3, 1 });
            g.OnAnimationFrame([&](float f) {
                const float item1 = kItem + (size - kItem) * f;
                Visible v{ g };
                v.Add(0, 0, 0, true);
                v.Add(1, 0, item1, item1 < size);
                CHECK(v.Check(f));
            });
        }
        {   // moveTwoItemsToTheTopOutsideOfBounds
            Grid g(vertical, reverse, regular);
            g.maxSize.Set(kItem * 3);
            g.startIndex = 3;
            g.Start({ 0, 1, 2, 3, 4, 5 });
            CHECK(g.Positions({ { 3, 0, 0 }, { 4, 0, kItem }, { 5, 0, kItem * 2 } }));
            g.Change({ 0, 4, 5, 3, 1, 2 });
            g.OnAnimationFrame([&](float f) {
                const float item2 = -kItem + kItem * 3 * f, item5 = kItem * 2 - kItem * 3 * f;
                const float item1 = -kItem * 2 + kItem * 3 * f, item4 = kItem - kItem * 3 * f;
                Visible v{ g };
                v.Add(1, 0, item1, item1 > -kItem);
                v.Add(2, 0, item2, item2 > -kItem);
                v.Add(3, 0, 0, true);
                v.Add(4, 0, item4, item4 > -kItem);
                v.Add(5, 0, item5, item5 > -kItem);
                CHECK(v.Check(f));
            });
        }
        {   // moveTwoItemsToTheTopOutsideOfBounds_withReordering
            Grid g(vertical, reverse, regular);
            g.maxSize.Set(kItem * 3);
            g.startIndex = 3;
            g.Start({ 0, 1, 2, 3, 4, 5 });
            g.Change({ 0, 5, 4, 3, 2, 1 });
            g.OnAnimationFrame([&](float f) {
                const float item2 = -kItem + kItem * 2 * f, item4 = kItem - kItem * 2 * f;
                const float item1 = -kItem * 2 + kItem * 4 * f, item5 = kItem * 2 - kItem * 4 * f;
                Visible v{ g };
                v.Add(1, 0, item1, item1 > -kItem);
                v.Add(2, 0, item2, item2 > -kItem);
                v.Add(3, 0, 0, true);
                v.Add(4, 0, item4, item4 > -kItem);
                v.Add(5, 0, item5, item5 > -kItem);
                CHECK(v.Check(f));
            });
        }
        {   // moveTwoItemsToTheTopOutsideOfBounds_itemsOfDifferentLanes
            Grid g(vertical, reverse, regular);
            g.cells.Set(2);
            g.maxSize.Set(kItem * 2);
            g.startIndex = 2;
            g.Start({ 0, 1, 2, 3, 4, 5 });
            CHECK(g.Positions({ { 2, 0, 0 }, { 3, kItem, 0 }, { 4, 0, kItem }, { 5, kItem, kItem } }));
            g.Change({ 4, 5, 2, 3, 0, 1 });
            g.OnAnimationFrame([&](float f) {
                const float items01 = -kItem + kItem * 2 * f, items45 = kItem - kItem * 2 * f;
                Visible v{ g };
                v.Add(0, 0, items01, items01 > -kItem);
                v.Add(1, kItem, items01, items01 > -kItem);
                v.Add(2, 0, 0, true);
                v.Add(3, kItem, 0, true);
                v.Add(4, 0, items45, items45 > -kItem);
                v.Add(5, kItem, items45, items45 > -kItem);
                CHECK(v.Check(f));
            });
        }
        {   // moveTwoItemsToTheBottomOutsideOfBounds
            Grid g(vertical, reverse, regular);
            const float size = kItem * 3;
            g.maxSize.Set(size);
            g.Start({ 0, 1, 2, 3, 4 });
            CHECK(g.Positions({ { 0, 0, 0 }, { 1, 0, kItem }, { 2, 0, kItem * 2 } }));
            g.Change({ 0, 3, 4, 1, 2 });
            g.OnAnimationFrame([&](float f) {
                const float item1 = kItem + (size - kItem) * f, item3 = size - (size - kItem) * f;
                const float item2 = kItem * 2 + (size - kItem) * f, item4 = size + kItem - (size - kItem) * f;
                Visible v{ g };
                v.Add(0, 0, 0, true);
                v.Add(1, 0, item1, item1 < size);
                v.Add(2, 0, item2, item2 < size);
                v.Add(3, 0, item3, item3 < size);
                v.Add(4, 0, item4, item4 < size);
                CHECK(v.Check(f));
            });
        }
        {   // moveTwoItemsToTheBottomOutsideOfBounds_withReordering
            Grid g(vertical, reverse, regular);
            const float size = kItem * 3;
            g.maxSize.Set(size);
            g.Start({ 0, 1, 2, 3, 4 });
            g.Change({ 0, 4, 3, 2, 1 });
            g.OnAnimationFrame([&](float f) {
                const float item2 = kItem * 2 + (size - kItem * 2) * f, item3 = size - (size - kItem * 2) * f;
                const float item1 = kItem + size * f, item4 = size + kItem - size * f;
                Visible v{ g };
                v.Add(0, 0, 0, true);
                v.Add(1, 0, item1, item1 < size);
                v.Add(2, 0, item2, item2 < size);
                v.Add(3, 0, item3, item3 < size);
                v.Add(4, 0, item4, item4 < size);
                CHECK(v.Check(f));
            });
        }
        {   // moveTwoItemsToTheBottomOutsideOfBounds_itemsOfDifferentLanes
            Grid g(vertical, reverse, regular);
            const float size = kItem * 2;
            g.cells.Set(2);
            g.maxSize.Set(size);
            g.Start({ 0, 1, 2, 3, 4, 5 });
            CHECK(g.Positions({ { 0, 0, 0 }, { 1, kItem, 0 }, { 2, 0, kItem }, { 3, kItem, kItem } }));
            g.Change({ 0, 1, 4, 5, 2, 3 });
            g.OnAnimationFrame([&](float f) {
                const float items45 = size - (size - kItem) * f, items23 = kItem + (size - kItem) * f;
                Visible v{ g };
                v.Add(0, 0, 0, true);
                v.Add(1, kItem, 0, true);
                v.Add(2, 0, items23, items23 < size);
                v.Add(3, kItem, items23, items23 < size);
                v.Add(4, 0, items45, items45 < size);
                v.Add(5, kItem, items45, items45 < size);
                CHECK(v.Check(f));
            });
        }
    });
}

TEST(LazyStaggeredPlacementScrolling) {
    ForGridVariants([](bool vertical, bool reverse, bool regular) {
        const float h = kItem / 2;
        auto eight = std::vector<int>{ 0, 1, 2, 3, 4, 5, 6, 7 };
        {   // noAnimationWhenScrolledToOtherPosition
            Grid g(vertical, reverse, regular);
            g.maxSize.Set(kItem * 3);
            g.Start(eight);
            g.ScrollToItem(0, int(h));
            g.OnAnimationFrame([&](float f) { CHECK(g.Positions({ { 0, 0, -h }, { 1, 0, h }, { 2, 0, kItem * 3 / 2 }, { 3, 0, kItem * 5 / 2 } }, f)); });
        }
        {   // noAnimationWhenScrollForwardBySmallOffset
            Grid g(vertical, reverse, regular);
            g.maxSize.Set(kItem * 3);
            g.Start(eight);
            g.ScrollBy(h);
            g.OnAnimationFrame([&](float f) { CHECK(g.Positions({ { 0, 0, -h }, { 1, 0, h }, { 2, 0, kItem * 3 / 2 }, { 3, 0, kItem * 5 / 2 } }, f)); });
        }
        {   // noAnimationWhenScrollBackwardBySmallOffset
            Grid g(vertical, reverse, regular);
            g.maxSize.Set(kItem * 3);
            g.startIndex = 2;
            g.Start(eight);
            g.ScrollBy(-h);
            g.OnAnimationFrame([&](float f) { CHECK(g.Positions({ { 1, 0, -h }, { 2, 0, h }, { 3, 0, kItem * 3 / 2 }, { 4, 0, kItem * 5 / 2 } }, f)); });
        }
        {   // noAnimationWhenScrollForwardByLargeOffset
            Grid g(vertical, reverse, regular);
            g.maxSize.Set(kItem * 3);
            g.Start(eight);
            g.ScrollBy(kItem * 2.5f);
            g.OnAnimationFrame([&](float f) { CHECK(g.Positions({ { 2, 0, -h }, { 3, 0, h }, { 4, 0, kItem * 3 / 2 }, { 5, 0, kItem * 5 / 2 } }, f)); });
        }
        {   // noAnimationWhenScrollBackwardByLargeOffset
            Grid g(vertical, reverse, regular);
            g.maxSize.Set(kItem * 3);
            g.startIndex = 3;
            g.Start(eight);
            g.ScrollBy(-kItem * 2.5f);
            g.OnAnimationFrame([&](float f) { CHECK(g.Positions({ { 0, 0, -h }, { 1, 0, h }, { 2, 0, kItem * 3 / 2 }, { 3, 0, kItem * 5 / 2 } }, f)); });
        }
        {   // noAnimationWhenScrollForwardByLargeOffset_differentSizes
            Grid g(vertical, reverse, regular);
            g.maxSize.Set(kItem * 3);
            g.sizes.Set({ { 1, kItem2 }, { 3, kItem2 }, { 5, kItem2 }, { 7, kItem2 } });
            g.Start(eight);
            g.ScrollBy(kItem + kItem2 + h);
            g.OnAnimationFrame([&](float f) {
                CHECK(g.Positions({ { 2, 0, -h }, { 3, 0, h }, { 4, 0, kItem2 + h }, { 5, 0, kItem2 + kItem * 3 / 2 } }, f));
            });
        }
        {   // noAnimationWhenScrollBackwardByLargeOffset_differentSizes
            Grid g(vertical, reverse, regular);
            g.maxSize.Set(kItem * 3);
            g.startIndex = 3;
            g.sizes.Set({ { 1, kItem2 }, { 3, kItem2 }, { 5, kItem2 }, { 7, kItem2 } });
            g.Start(eight);
            g.ScrollBy(-(kItem + kItem2 + h));
            g.OnAnimationFrame([&](float f) {
                CHECK(g.Positions({ { 0, 0, -h }, { 1, 0, h }, { 2, 0, kItem2 + h }, { 3, 0, kItem2 + kItem * 3 / 2 } }, f));
            });
        }
        std::vector<int> twenty;
        for (int i = 0; i < 20; ++i) twenty.push_back(i);
        {   // noAnimationWhenScrollForwardByLargeOffset_multipleCells
            Grid g(vertical, reverse, regular);
            g.cells.Set(3);
            g.maxSize.Set(kItem * 2);
            g.Start(twenty);
            CHECK(g.Positions({ { 0, 0, 0 }, { 1, kItem, 0 }, { 2, kItem * 2, 0 }, { 3, 0, kItem }, { 4, kItem, kItem }, { 5, kItem * 2, kItem } }));
            g.ScrollBy(kItem * 2.5f);
            g.OnAnimationFrame([&](float f) {
                Expect e;
                for (int i = 6; i <= 14; ++i) e.emplace_back(i, kItem * float(i % 3), -h + kItem * float((i - 6) / 3));
                CHECK(g.Positions(e, f));
            });
        }
        {   // noAnimationWhenScrollBackwardByLargeOffset_multipleCells
            Grid g(vertical, reverse, regular);
            g.cells.Set(3);
            g.maxSize.Set(kItem * 2);
            g.startIndex = 9;
            g.Start(twenty);
            CHECK(g.Positions({ { 9, 0, 0 }, { 10, kItem, 0 }, { 11, kItem * 2, 0 }, { 12, 0, kItem }, { 13, kItem, kItem }, { 14, kItem * 2, kItem } }));
            g.ScrollBy(-kItem * 2.5f);
            g.OnAnimationFrame([&](float f) {
                Expect e;
                for (int i = 0; i <= 8; ++i) e.emplace_back(i, kItem * float(i % 3), -h + kItem * float(i / 3));
                CHECK(g.Positions(e, f));
            });
        }
        std::vector<int> ten;
        for (int i = 0; i < 10; ++i) ten.push_back(i);
        if (!regular) {   // noAnimationWhenScrollForwardByLargeOffset_differentSpans
            Grid g(vertical, reverse, regular);
            g.cells.Set(2);
            g.maxSize.Set(kItem * 2);
            g.fullLine = { 6 };
            g.Start(ten);
            CHECK(g.Positions({ { 0, 0, 0 }, { 1, kItem, 0 }, { 2, 0, kItem }, { 3, kItem, kItem } }));
            g.ScrollBy(kItem * 2.5f);
            g.OnAnimationFrame([&](float f) {
                CHECK(g.Positions({ { 4, 0, -h }, { 5, kItem, -h }, { 6, 0, h }, { 7, 0, kItem * 3 / 2 }, { 8, kItem, kItem * 3 / 2 } }, f));
            });
        }
        if (!regular) {   // noAnimationWhenScrollBackwardByLargeOffset_differentSpans
            Grid g(vertical, reverse, regular);
            g.cells.Set(2);
            g.maxSize.Set(kItem * 2);
            g.fullLine = { 2 };
            g.Start(ten);
            g.ScrollBy(kItem * 3);
            CHECK(g.Positions({ { 5, 0, 0 }, { 6, kItem, 0 }, { 7, 0, kItem }, { 8, kItem, kItem } }));
            g.ScrollBy(-kItem * 2.5f);
            g.OnAnimationFrame([&](float f) {
                CHECK(g.Positions({ { 0, 0, -h }, { 1, kItem, -h }, { 2, 0, h }, { 3, 0, kItem * 3 / 2 }, { 4, kItem, kItem * 3 / 2 } }, f));
            });
        }
        {   // scrollIsAffectingItemsMovingWithinViewport
            Grid g(vertical, reverse, regular);
            g.maxSize.Set(kItem * 2);
            g.Start({ 0, 1, 2, 3 });
            g.Change({ 0, 2, 1, 3 });
            const float d = kSpacing;
            g.OnAnimationFrame([&](float f) {
                if (f == 0) {
                    CHECK(g.Positions({ { 0, 0, 0 }, { 1, 0, kItem }, { 2, 0, kItem * 2 } }, f));
                    g.ScrollBy(d);
                }
                CHECK(g.Positions({ { 0, 0, -d }, { 1, 0, kItem - d + kItem * f }, { 2, 0, kItem * 2 - d - kItem * f } }, f));
            });
        }
        {   // scrollIsNotAffectingItemMovingToTheBottomOutsideOfBounds
            Grid g(vertical, reverse, regular);
            const float size = kItem * 2, d = kSpacing;
            g.maxSize.Set(size);
            g.Start({ 0, 1, 2, 3, 4 });
            g.Change({ 0, 4, 2, 3, 1 });
            g.OnAnimationFrame([&](float f) {
                if (f == 0) {
                    CHECK(g.Positions({ { 0, 0, 0 }, { 1, 0, kItem } }, f));
                    g.ScrollBy(d);
                }
                CHECK(g.Positions({ { 0, 0, -d }, { 1, 0, kItem + (size - kItem) * f } }, f));
            });
        }
        {   // scrollIsNotAffectingItemMovingToTheTopOutsideOfBounds
            Grid g(vertical, reverse, regular);
            const float d = -kSpacing;
            g.maxSize.Set(kItem * 2);
            g.startIndex = 2;
            g.Start({ 0, 1, 2, 3, 4 });
            g.Change({ 3, 0, 1, 2, 4 });
            g.OnAnimationFrame([&](float f) {
                if (f == 0) {
                    CHECK(g.Positions({ { 2, 0, 0 }, { 3, 0, kItem } }, f));
                    g.ScrollBy(d);
                }
                CHECK(g.Positions({ { 2, 0, -d }, { 3, 0, kItem - kItem * 2 * f } }, f));
            });
        }
        {   // afterScrollingEnoughToReachNewPositionScrollDeltasStartAffectingPosition
            Grid g(vertical, reverse, regular);
            const float d = kSpacing;
            g.maxSize.Set(kItem * 2);
            g.Start({ 0, 1, 2, 3, 4 });
            g.Change({ 0, 4, 2, 3, 1 });
            g.OnAnimationFrame([&](float f) {
                if (f == 0) {
                    CHECK(g.Positions({ { 0, 0, 0 }, { 1, 0, kItem } }, f));
                    g.ScrollBy(kItem * 2);
                    // The new position of item 1 is not reached yet: it still aims past the end.
                    CHECK(g.Positions({ { 2, 0, 0 }, { 3, 0, kItem }, { 1, 0, kItem } }, f));
                    g.ScrollBy(d);
                    // Now item 1 is visible, so its target is known and scrolls move it.
                    CHECK(g.Positions({ { 2, 0, -d }, { 3, 0, kItem - d }, { 1, 0, kItem - d } }, f));
                }
                CHECK(g.Positions({ { 2, 0, -d }, { 3, 0, kItem - d }, { 1, 0, kItem - d + kItem * f } }, f));
            });
        }
        {   // animationWhenTryingToStayInTheStart
            Grid g(vertical, reverse, regular);
            const float size = kItem * 2.5f;
            g.maxSize.Set(kItem * 3);
            g.Start({ 1, 2, 3, 4 });
            g.Change({ 0, 1, 2, 3 });
            g.ScrollToItem(0, 0);
            g.OnAnimationFrame([&](float f) {
                Visible v{ g };
                v.Add(0, 0, 0, true);
                v.Add(1, 0, kItem * f, true);
                v.Add(2, 0, kItem + kItem * f, true);
                const float item3 = kItem * 2 + kItem * f;
                if (item3 < size) v.Add(3, 0, item3, true);
                else CHECK(g.Hidden(4));
                CHECK(v.Check(f));
            });
        }
    });
}

TEST(LazyStaggeredPlacementFramesDoNotRemeasure) {   // reorderFirstAndLastItems_noNewLayoutInfoProduced
    ForGridVariants([](bool vertical, bool reverse, bool regular) {
        Grid g(vertical, reverse, regular);
        g.Start({ 0, 1, 2, 3, 4 });
        g.Change({ 4, 1, 2, 3, 0 });
        int start = 0;
        g.OnAnimationFrame([&](float f) {
            if (f == 0) start = g.measures;
        });
        g.Frames(1);
        CHECK(g.measures <= start + 2);
    });
}

// LazyGridItemPlacementAnimationTest cases without a staggered equivalent.
TEST(LazyGridPlacementCases) {
    ForGridVariants([](bool vertical, bool reverse, bool regular) {
        if (!regular) return;
        {   // animateArrangementChange
            Grid g(vertical, reverse, true);
            g.arrangement.Set(Arrangement::Center());
            g.minSize.Set(kItem * 5);
            g.maxSize.Set(kItem * 5);
            g.Start({ 1, 2, 3 });
            CHECK(g.Positions({ { 1, 0, kItem }, { 2, 0, kItem * 2 }, { 3, 0, kItem * 3 } }));
            g.arrangement.Set(Arrangement::SpaceBetween());
            g.Frames(1);   // the change lands on this frame
            g.OnAnimationFrame([&](float f) {
                CHECK(g.Positions({ { 1, 0, kItem - kItem * f }, { 2, 0, kItem * 2 }, { 3, 0, kItem * 3 + kItem * f } }, f));
            });
        }
        if (reverse) {   // noAnimationWhenParentSizeChanges_reverseLayout_itemsStayInPlace (b/548989579)
            Grid g(vertical, true, true);
            g.arrangement.Set(vertical ? Arrangement::Top() : Arrangement::Start());
            g.minSize.Set(kItem * 5);
            g.maxSize.Set(kItem * 5);
            g.Start({ 0, 1 });
            CHECK(g.Positions({ { 1, 0, 0 }, { 0, 0, kItem } }, -1, false));
            g.minSize.Set(kItem * 3);
            g.maxSize.Set(kItem * 3);
            g.Frames(1);
            g.OnAnimationFrame([&](float f) { CHECK(g.Positions({ { 1, 0, 0 }, { 0, 0, kItem } }, f, false)); });
        }
        {   // moveItemToTheTopOutsideOfBounds_differentSizes
            Grid g(vertical, reverse, true);
            g.cells.Set(2);
            g.maxSize.Set(kItem2 + kItem3 + kItem);
            g.startIndex = 6;
            std::map<int, float> sizes;
            for (int i = 0; i < 12; ++i) sizes[i] = i % 2 == 0 ? kItem : kItem3 / 2;
            sizes[2] = kItem3; sizes[3] = kItem3 / 2; sizes[6] = kItem2; sizes[7] = kItem2 / 2;
            g.sizes.Set(sizes);
            g.Start({ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 });
            const float line3 = kItem2, line4 = kItem;
            CHECK(g.Positions({ { 6, 0, 0 }, { 7, kItem, 0 }, { 8, 0, line3 }, { 9, kItem, line3 }, { 10, 0, line3 + line4 }, { 11, kItem, line3 + line4 } }));
            g.Change({ 0, 1, 8, 3, 4, 5, 6, 7, 2, 9, 10, 11 });
            g.OnAnimationFrame([&](float f) {
                CHECK(g.Absent(4));
                CHECK(g.Absent(5));
                const float item2 = -kItem3 + (kItem2 + kItem3) * f, item8 = line3 - (line3 + kItem) * f;
                Visible v{ g };
                v.Add(8, 0, item8, item8 > -line4);
                v.Add(6, 0, 0, true);
                v.Add(7, kItem, 0, true);
                v.Add(2, 0, item2, item2 > -kItem3);
                v.Add(9, kItem, line3, true);
                v.Add(10, 0, line3 + line4 - (kItem - kItem3) * f, true);
                v.Add(11, kItem, line3 + line4 - (kItem - kItem3) * f, true);
                CHECK(v.Check(f));
            });
        }
        {   // moveItemToTheBottomOutsideOfBounds_differentSizes
            Grid g(vertical, reverse, true);
            const float size = kItem2 + kItem3 + kItem;
            g.cells.Set(2);
            g.maxSize.Set(size);
            std::map<int, float> sizes;
            for (int i = 0; i < 12; ++i) sizes[i] = i % 2 == 0 ? kItem : kItem3 / 2;
            sizes[0] = kItem2; sizes[8] = kItem3;
            g.sizes.Set(sizes);
            g.Start({ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 });
            const float line0 = kItem2, line1 = kItem, line4 = kItem3;
            CHECK(g.Positions({ { 0, 0, 0 }, { 1, kItem, 0 }, { 2, 0, line0 }, { 3, kItem, line0 }, { 4, 0, line0 + line1 }, { 5, kItem, line0 + line1 } }));
            g.Change({ 0, 1, 8, 3, 4, 5, 6, 7, 2, 9, 10, 11 });
            g.OnAnimationFrame([&](float f) {
                const float item2 = line0 + (size - line0) * f, item8 = size - (size - line0) * f;
                Visible v{ g };
                v.Add(0, 0, 0, true);
                v.Add(1, kItem, 0, true);
                v.Add(8, 0, item8, item8 < size);
                v.Add(3, kItem, line0, true);
                v.Add(4, 0, line0 + line1 - (line1 - line4) * f, true);
                v.Add(5, kItem, line0 + line1 - (line1 - line4) * f, true);
                v.Add(2, 0, item2, item2 < size);
                CHECK(v.Check(f));
            });
        }
        std::vector<int> twenty;
        for (int i = 0; i < 20; ++i) twenty.push_back(i);
        const float h = kItem / 2;
        for (bool sized : { false, true }) {
            // noAnimationWhenScrollForwardByLargeOffset_differentSpans(AndDifferentSizes)
            Grid g(vertical, reverse, true);
            g.cells.Set(3);
            g.maxSize.Set(kItem * 2);
            g.spans = { { 9, 3 }, { 10, 2 } };
            if (sized) g.sizes.Set({ { 6, kItem2 }, { 7, kItem2 }, { 8, kItem2 }, { 9, kItem3 } });
            g.Start(twenty);
            CHECK(g.Positions({ { 0, 0, 0 }, { 1, kItem, 0 }, { 2, kItem * 2, 0 }, { 3, 0, kItem }, { 4, kItem, kItem }, { 5, kItem * 2, kItem } }));
            g.ScrollBy(kItem * 2.5f);
            const float l2 = sized ? kItem2 : kItem, l3 = sized ? kItem3 : kItem;
            g.OnAnimationFrame([&](float f) {
                CHECK(g.Positions({ { 6, 0, -h }, { 7, kItem, -h }, { 8, kItem * 2, -h }, { 9, 0, -h + l2 }, { 10, 0, -h + l2 + l3 }, { 11, kItem * 2, -h + l2 + l3 } }, f));
            });
        }
        for (bool sized : { false, true }) {
            // noAnimationWhenScrollBackwardByLargeOffset_differentSpans(AndDifferentSizes)
            Grid g(vertical, reverse, true);
            g.cells.Set(3);
            g.maxSize.Set(kItem * 2);
            g.startIndex = 6;
            g.spans = { { 3, 3 }, { 4, 2 } };
            if (sized) g.sizes.Set({ { 0, kItem2 }, { 1, kItem2 }, { 2, kItem2 }, { 3, kItem3 } });
            g.Start(twenty);
            CHECK(g.Positions({ { 6, 0, 0 }, { 7, kItem, 0 }, { 8, kItem * 2, 0 }, { 9, 0, kItem }, { 10, kItem, kItem }, { 11, kItem * 2, kItem } }));
            g.ScrollBy(sized ? -kItem - kItem3 - kItem2 / 2 : -kItem * 2.5f);
            const float start = sized ? -kItem2 / 2 : -h, l0 = sized ? kItem2 : kItem, l1 = sized ? kItem3 : kItem;
            g.OnAnimationFrame([&](float f) {
                CHECK(g.Positions({ { 0, 0, start }, { 1, kItem, start }, { 2, kItem * 2, start }, { 3, 0, start + l0 }, { 4, 0, start + l0 + l1 },
                                    { 5, kItem * 2, start + l0 + l1 } }, f));
            });
        }
        {   // moveTwoItemsToTheTopOutsideOfBounds_cellsOfTheSameLine
            Grid g(vertical, reverse, true);
            g.cells.Set(2);
            g.maxSize.Set(kItem * 2);
            g.startIndex = 3;
            g.Start({ 0, 1, 2, 3, 4, 5 });
            CHECK(g.Positions({ { 2, 0, 0 }, { 3, kItem, 0 }, { 4, 0, kItem }, { 5, kItem, kItem } }));
            g.Change({ 4, 5, 2, 3, 0, 1 });
            g.OnAnimationFrame([&](float f) {
                const float items01 = -kItem + kItem * 2 * f, items45 = kItem - kItem * 2 * f;
                Visible v{ g };
                v.Add(0, 0, items01, items01 > -kItem);
                v.Add(1, kItem, items01, items01 > -kItem);
                v.Add(2, 0, 0, true);
                v.Add(3, kItem, 0, true);
                v.Add(4, 0, items45, items45 > -kItem);
                v.Add(5, kItem, items45, items45 > -kItem);
                CHECK(v.Check(f));
            });
        }
        {   // moveTwoItemsToTheBottomOutsideOfBounds_cellsOfTheSameLine
            Grid g(vertical, reverse, true);
            const float size = kItem * 2;
            g.cells.Set(2);
            g.maxSize.Set(size);
            g.Start({ 0, 1, 2, 3, 4, 5 });
            CHECK(g.Positions({ { 0, 0, 0 }, { 1, kItem, 0 }, { 2, 0, kItem }, { 3, kItem, kItem } }));
            g.Change({ 0, 1, 4, 5, 2, 3 });
            g.OnAnimationFrame([&](float f) {
                const float items45 = size - (size - kItem) * f, items23 = kItem + (size - kItem) * f;
                Visible v{ g };
                v.Add(0, 0, 0, true);
                v.Add(1, kItem, 0, true);
                v.Add(2, 0, items23, items23 < size);
                v.Add(3, kItem, items23, items23 < size);
                v.Add(4, 0, items45, items45 < size);
                v.Add(5, kItem, items45, items45 < size);
                CHECK(v.Check(f));
            });
        }
        {   // animatingItemsWithPreviousIndexLargerThanTheNewItemCount
            Grid g(vertical, reverse, true);
            const float size = kItem * 2;
            g.cells.Set(2);
            g.maxSize.Set(size);
            g.Start({ 0, 1, 2, 3, 4, 5, 6, 7 });
            const int s = int(kItem);
            CHECK(g.LayoutInfo() == (Info{ { 0, 0, 0 }, { 1, s, 0 }, { 2, 0, s }, { 3, s, s } }));
            g.Change({ 0, 2, 4, 6 });
            g.OnAnimationFrame([&](float f) {
                const float item46 = size - (size - kItem) * f;
                Visible v{ g };
                v.Add(0, 0, 0, true);
                v.Add(2, kItem * f, kItem * (1 - f), true);
                v.Add(4, 0, item46, item46 < size);
                v.Add(6, kItem, item46, item46 < size);
                CHECK(v.Check(f));
            });
        }
    });
}
