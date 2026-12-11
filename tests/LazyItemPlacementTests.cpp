// LazyListItemPlacementAnimationTest (compose/foundation lazy-tests), vertical lists, with and
// without reverseLayout. Item tags are node keys; positions are main-axis offsets in the list.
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

    constexpr float kItem = 40, kItem2 = 24, kItem3 = 16, kContainer = kItem * 5, kSpacing = 8;
    constexpr int kContainerTag = -1;

    anim::SpecPtr Linear(int ms = 64) { return anim::Tween(ms, 0, anim::Linear()); }

    // The upstream LazyList/Item helpers: requiredHeightIn(min, max), 40 px items with the 64 ms
    // linear placement spec (null: no animateItem).
    struct Placement {
        std::map<int, LayoutNode*> nodes;
        std::unique_ptr<LazyListState> stateHolder;   // outlives the composition
        Owner owner;
        rt::Composition composition{ owner.Root(), rt::Dispatcher::Main() };
        std::int64_t frameNs = 0;
        LazyListState* state = nullptr;

        rt::State<std::vector<int>> data{ std::vector<int>{} };
        rt::State<std::map<int, float>> sizes{ std::map<int, float>{} };      // main-axis size by tag
        rt::State<std::optional<Arrangement>> arrangement{ std::nullopt };
        rt::State<AlignmentH> crossAlign{ AlignmentH::Start() };
        rt::State<float> minSize{ 0.0f }, maxSize{ kContainer };
        std::map<int, anim::SpecPtr> specs;   // by tag; missing: Linear()
        std::set<int> noAnim;
        std::optional<float> crossSize;
        float startPadding = 0, endPadding = 0;
        bool reverse = false;
        int startIndex = 0;
        bool twoChildren = false;      // each item also has a child tagged tag + 1
        std::set<int> secondNoAnim;    // ... without animateItem
        std::optional<int> stickyHeader;   // tag of an item that is a sticky header
        bool emptyHeader = false;           // an empty stickyHeader {} before the items

        Placement() { owner.SetDensity({ 1, 1 }); }
        void Pump() { rt::Composition::RecomposeAll(); owner.MeasureAndLayout({ 400, 400 }); }
        void Frames(int n) { for (int i = 0; i < n; ++i) { frameNs += 16'000'000; rt::Dispatcher::Main().RunFrame(frameNs); Pump(); } }

        float SizeOf(int tag) const { auto it = sizes.Peek().find(tag); return it != sizes.Peek().end() ? it->second : kItem; }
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
            const float cross = crossSize ? *crossSize : size;
            Box(Tag(SizeIn(m, Dp(cross), Dp(size), Dp(cross), Dp(size), false), nodes, tag));
        }
        void Start(std::vector<int> d) {
            data.Set(std::move(d));
            stateHolder = std::make_unique<LazyListState>(startIndex);
            state = stateHolder.get();
            composition.SetContent([this] {
                LazyListState& st = *state;
                const std::vector<int> d = data.Get();
                Column(Modifier{}, [this, d, &st] {
                    LazyListOptions o;
                    o.reverseLayout = reverse;
                    o.arrangement = arrangement.Get() ? *arrangement.Get() : (reverse ? Arrangement::Bottom() : Arrangement::Top());
                    o.horizontalAlignment = crossAlign.Get();
                    o.contentPadding = PaddingValues{ Dp(0), Dp(startPadding), Dp(0), Dp(endPadding) };
                    Modifier m = SizeIn(Modifier{}, Dp(0), Dp(minSize.Get()), Dp(400), Dp(maxSize.Get()), false);
                    m = crossSize ? SizeIn(m, Dp(*crossSize), Dp(0), Dp(*crossSize), Dp(INFINITY), false) : FillMax(m, Axis::Horizontal);
                    LazyColumn(Tag(m, nodes, kContainerTag), st, [this, d](LazyListScope& s) {
                        if (emptyHeader) s.StickyHeader([](int) {});
                        for (const int tag : d) {
                            auto content = [this, tag] {
                                Item(tag);
                                if (twoChildren) {
                                    if (secondNoAnim.count(tag)) noAnim.insert(tag + 1);
                                    Item(tag + 1);
                                }
                            };
                            if (stickyHeader && *stickyHeader == tag) s.StickyHeader([content](int) { content(); }, rt::Key(tag + 1000));
                            else s.Item(content, rt::Key(tag + 1000));
                        }
                    }, o);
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
        int Container() { return nodes.count(kContainerTag) ? nodes[kContainerTag]->Size().height : -1; }
        int Main(int tag) {
            if (!nodes.count(tag)) return INT_MIN;
            return int(std::lround(nodes[tag]->PositionInRoot().y - nodes[kContainerTag]->PositionInRoot().y));
        }
        int Cross(int tag) {
            if (!nodes.count(tag)) return INT_MIN;
            return int(std::lround(nodes[tag]->PositionInRoot().x - nodes[kContainerTag]->PositionInRoot().x));
        }
        // assertPositions: with reverseLayout (autoReverse) the expected offsets count from the end.
        bool Positions(std::vector<std::pair<int, float>> expected, std::optional<bool> autoReverse = std::nullopt, float fraction = -1) {
            const bool rev = autoReverse.value_or(reverse);
            bool ok = true;
            for (const auto& [tag, e] : expected) {
                int want = int(std::lround(e));
                if (rev && nodes.count(tag)) want = Container() - nodes[tag]->Size().height - want;
                const int got = Main(tag);
                if (got != want) {
                    std::fprintf(stderr, "    tag %d at %d, want %d (fraction %.3f, reverse %d)\n", tag, got, want, double(fraction), int(reverse));
                    ok = false;
                }
            }
            return ok;
        }
        // assertIsNotDisplayed: not placed, or outside the list.
        bool Hidden(int tag) {
            if (!nodes.count(tag)) return true;
            const int at = Main(tag);
            return at >= Container() || at + nodes[tag]->Size().height <= 0;
        }
        std::vector<std::pair<int, int>> LayoutInfo() {
            std::vector<std::pair<int, int>> out;
            for (const auto& i : state->LayoutInfo().visibleItemsInfo)
                for (const int tag : data.Peek())
                    if (rt::Key(tag + 1000) == i.key) out.push_back({ tag, i.offset });
            return out;
        }
    };

    template <class Setup> void ForBothDirections(Setup&& setup) {
        for (const bool reverse : { false, true }) setup(reverse);
    }
}

TEST(LazyPlacementReordersItems) {
    ForBothDirections([](bool reverse) {
        {   // reorderTwoItems
            Placement p;
            p.reverse = reverse;
            p.Start({ 0, 1 });
            CHECK(p.Positions({ { 0, 0 }, { 1, kItem } }));
            p.Change({ 1, 0 });
            p.OnAnimationFrame([&](float f) { CHECK(p.Positions({ { 0, kItem * f }, { 1, kItem - kItem * f } }, std::nullopt, f)); });
        }
        {   // reorderTwoItems_layoutInfoHasFinalPositions
            Placement p;
            p.reverse = reverse;
            p.Start({ 0, 1 });
            CHECK(p.LayoutInfo() == (std::vector<std::pair<int, int>>{ { 0, 0 }, { 1, int(kItem) } }));
            p.Change({ 1, 0 });
            p.OnAnimationFrame([&](float) { CHECK(p.LayoutInfo() == (std::vector<std::pair<int, int>>{ { 1, 0 }, { 0, int(kItem) } })); });
        }
        {   // reorderFirstAndLastItems
            Placement p;
            p.reverse = reverse;
            p.Start({ 0, 1, 2, 3, 4 });
            CHECK(p.Positions({ { 0, 0 }, { 1, kItem }, { 2, kItem * 2 }, { 3, kItem * 3 }, { 4, kItem * 4 } }));
            p.Change({ 4, 1, 2, 3, 0 });
            p.OnAnimationFrame([&](float f) {
                CHECK(p.Positions({ { 0, kItem * 4 * f }, { 1, kItem }, { 2, kItem * 2 }, { 3, kItem * 3 }, { 4, kItem * 4 - kItem * 4 * f } }, std::nullopt, f));
            });
        }
        {   // moveFirstItemToEndCausingAllItemsToAnimate
            Placement p;
            p.reverse = reverse;
            p.Start({ 0, 1, 2, 3, 4 });
            p.Change({ 1, 2, 3, 4, 0 });
            p.OnAnimationFrame([&](float f) {
                CHECK(p.Positions({ { 0, kItem * 4 * f }, { 1, kItem - kItem * f }, { 2, kItem * 2 - kItem * f }, { 3, kItem * 3 - kItem * f },
                                    { 4, kItem * 4 - kItem * f } }, std::nullopt, f));
            });
        }
        {   // onlyItemsWithModifierAnimates
            Placement p;
            p.reverse = reverse;
            p.noAnim = { 0, 2, 4 };
            p.Start({ 0, 1, 2, 3, 4 });
            p.Change({ 1, 2, 3, 4, 0 });
            p.OnAnimationFrame([&](float f) {
                CHECK(p.Positions({ { 0, kItem * 4 }, { 1, kItem - kItem * f }, { 2, kItem }, { 3, kItem * 3 - kItem * f }, { 4, kItem * 3 } }, std::nullopt, f));
            });
        }
        {   // animationsWithDifferentDurations
            Placement p;
            p.reverse = reverse;
            p.specs = { { 1, Linear(128) }, { 3, Linear(128) } };
            p.Start({ 0, 1, 2, 3, 4 });
            p.Change({ 1, 2, 3, 4, 0 });
            p.OnAnimationFrame([&](float f) {
                const float s = std::min(1.0f, f * 2);
                CHECK(p.Positions({ { 0, kItem * 4 * s }, { 1, kItem - kItem * f }, { 2, kItem * 2 - kItem * s }, { 3, kItem * 3 - kItem * f },
                                    { 4, kItem * 4 - kItem * s } }, std::nullopt, f));
            }, 128);
        }
    });
}

TEST(LazyPlacementSizeAndArrangementChanges) {
    ForBothDirections([](bool reverse) {
        {   // itemSizeChangeAnimatesNextItems
            Placement p;
            p.reverse = reverse;
            p.minSize.Set(kItem * 5);
            p.Start({ 0, 1, 2, 3 });
            p.sizes.Set({ { 1, kItem * 2 } });
            p.Frames(1);   // the change lands on this frame
            CHECK_EQ(p.nodes[1]->Size().height, int(kItem * 2));
            p.OnAnimationFrame([&](float f) {
                CHECK(p.Positions({ { 0, 0 }, { 1, kItem }, { 2, kItem * 2 + kItem * f }, { 3, kItem * 3 + kItem * f } }, std::nullopt, f));
            });
        }
        {   // multipleChildrenPerItem
            Placement p;
            p.reverse = reverse;
            p.twoChildren = true;
            p.Start({ 0, 2 });
            CHECK(p.Positions({ { 0, 0 }, { 1, kItem }, { 2, kItem * 2 }, { 3, kItem * 3 } }));
            p.Change({ 2, 0 });
                p.OnAnimationFrame([&](float f) {
                    CHECK(p.Positions({ { 0, kItem * 2 * f }, { 1, kItem + kItem * 2 * f }, { 2, kItem * 2 - kItem * 2 * f }, { 3, kItem * 3 - kItem * 2 * f } }, std::nullopt, f));
                });
        }
        {   // multipleChildrenPerItemSomeDoNotAnimate
            Placement p;
            p.reverse = reverse;
            p.twoChildren = true;
            p.secondNoAnim = { 0, 2 };
            p.Start({ 0, 2 });
            p.Change({ 2, 0 });
                p.OnAnimationFrame([&](float f) {
                    CHECK(p.Positions({ { 0, kItem * 2 * f }, { 1, kItem * 3 }, { 2, kItem * 2 - kItem * 2 * f }, { 3, kItem } }, std::nullopt, f));
                });
        }
        {   // animateArrangementChange
            Placement p;
            p.reverse = reverse;
            p.arrangement.Set(Arrangement::Center());
            p.minSize.Set(kItem * 5);
            p.Start({ 1, 2, 3 });
            CHECK(p.Positions({ { 1, kItem }, { 2, kItem * 2 }, { 3, kItem * 3 } }));
            p.arrangement.Set(Arrangement::SpaceBetween());
            p.Frames(1);   // the change lands on this frame
            p.OnAnimationFrame([&](float f) {
                CHECK(p.Positions({ { 1, kItem - kItem * f }, { 2, kItem * 2 }, { 3, kItem * 3 + kItem * f } }, std::nullopt, f));
            });
        }
    });
    {   // noAnimationWhenParentSizeChanges_reverseLayout_itemsStayInPlace
        Placement p;
        p.reverse = true;
        p.arrangement.Set(Arrangement::Top());
        p.minSize.Set(kItem * 5);
        p.maxSize.Set(kItem * 5);
        p.Start({ 0, 1 });
        CHECK(p.Positions({ { 1, 0 }, { 0, kItem } }, false));
        p.minSize.Set(kItem * 3);
        p.maxSize.Set(kItem * 3);
        p.Frames(1);   // the change lands on this frame
        p.OnAnimationFrame([&](float f) { CHECK(p.Positions({ { 1, 0 }, { 0, kItem } }, false, f)); });
    }
    {   // noAnimationWhenLayoutShrinksWithItem_reverseLayout
        Placement p;
        p.reverse = true;
        p.Start({ 0, 1 });
        CHECK(p.Positions({ { 1, 0 }, { 0, kItem } }, false));
        p.sizes.Set({ { 0, kItem2 } });
        p.Frames(1);   // the change lands on this frame
        p.OnAnimationFrame([&](float f) { CHECK(p.Positions({ { 1, 0 }, { 0, kItem } }, false, f)); });
    }
}

TEST(LazyPlacementMovesOutOfBounds) {
    {   // moveItemToTheBottomOutsideOfBounds (+ _withSpacing)
        for (const float sp : { 0.0f, kSpacing }) {
            Placement p;
            const float step = kItem + sp, listSize = kItem * 3 + sp * 2, after = kItem * 3 + sp * 3;
            p.maxSize.Set(listSize);
            if (sp > 0) p.arrangement.Set(Arrangement::SpacedBy(Dp(sp)));
            p.Start({ 0, 1, 2, 3, 4, 5 });
            CHECK(p.Positions({ { 0, 0 }, { 1, step }, { 2, step * 2 } }));
            p.Change({ 0, 4, 2, 3, 1, 5 });
            const float edge = sp > 0 ? after : listSize;
            p.OnAnimationFrame([&](float f) {
                const float o1 = step + (edge - step) * f, o4 = edge - (edge - step) * f;
                std::vector<std::pair<int, float>> e{ { 0, 0 }, { 2, step * 2 } };
                if (o1 < edge) e.push_back({ 1, o1 }); else CHECK(p.Hidden(1));
                if (o4 < edge) e.push_back({ 4, o4 }); else CHECK(p.Hidden(4));
                CHECK(p.Positions(e, std::nullopt, f));
            });
        }
    }
    {   // moveItemToTheTopOutsideOfBounds (+ _withSpacing, _withStickyHeader)
        for (int variant = 0; variant < 3; ++variant) {
            const float sp = variant == 1 ? kSpacing : 0;
            const float step = kItem + sp;
            Placement p;
            p.maxSize.Set(variant == 2 ? kItem * 2 : kItem * 3 + sp * 2);
            p.startIndex = variant == 2 ? 4 : 3;
            p.emptyHeader = variant == 2;
            if (sp > 0) p.arrangement.Set(Arrangement::SpacedBy(Dp(sp)));
            std::vector<int> d = variant == 2 ? std::vector<int>{ 0, 1, 2, 3, 4 } : variant == 1 ? std::vector<int>{ 0, 1, 2, 3, 4, 5, 6, 7 } : std::vector<int>{ 0, 1, 2, 3, 4, 5 };
            p.Start(d);
            CHECK(p.Positions({ { 3, 0 }, { 4, step } }));
            std::vector<int> moved = variant == 2 ? std::vector<int>{ 2, 4, 0, 3, 1 } : variant == 1 ? std::vector<int>{ 2, 4, 0, 3, 1, 5, 6, 7 } : std::vector<int>{ 2, 4, 0, 3, 1, 5 };
            p.Change(moved);
            p.OnAnimationFrame([&](float f) {
                const float o1 = -step + step * 2 * f, o4 = step - step * 2 * f;
                std::vector<std::pair<int, float>> e{ { 3, 0 } };
                if (variant != 2) e.push_back({ 5, step * 2 });
                if (o4 > -kItem) e.push_back({ 4, o4 }); else CHECK(p.Hidden(4));
                if (o1 > -kItem) e.push_back({ 1, o1 }); else CHECK(p.Hidden(1));
                CHECK(p.Positions(e, std::nullopt, f));
            });
        }
    }
    {   // moveFirstItemToEndCausingAllItemsToAnimate_withSpacing
        Placement p;
        const float step = kItem + kSpacing;
        p.arrangement.Set(Arrangement::SpacedBy(Dp(kSpacing)));
        p.Start({ 0, 1, 2, 3 });
        p.Change({ 1, 2, 3, 0 });
        p.OnAnimationFrame([&](float f) {
            CHECK(p.Positions({ { 0, step * 3 * f }, { 1, step - step * f }, { 2, step * 2 - step * f }, { 3, step * 3 - step * f } }, std::nullopt, f));
        });
    }
}
