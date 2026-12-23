// LazyListItemPlacementAnimationTest (compose/foundation lazy-tests), LazyColumn and LazyRow
// with and without reverseLayout. Item tags are node keys; positions are offsets in the list.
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
        std::int64_t frameNs = 0;
        int measures = 0;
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
        bool reverse = false, horizontal = false, lookahead = false;
        int startIndex = 0;
        bool twoChildren = false;      // each item also has a child tagged tag + 1
        std::set<int> secondNoAnim;    // ... without animateItem
        std::optional<int> stickyHeader;   // tag of an item that is a sticky header
        bool emptyHeader = false;           // an empty stickyHeader {} before the items
        std::map<int, float> itemCross;      // cross-axis size by tag (default crossSize, else the main size)
        bool emptyChild = false;             // each item but the last also has an empty Box()
        std::vector<int> group;              // a single item holding these tags (items(1) { ... })
        bool rtl = false;
        rt::Composition composition{ owner.Root(), rt::Dispatcher::Main() };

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
            const float cross = itemCross.count(tag) ? itemCross.at(tag) : crossSize ? *crossSize : size;
            const Dp w(horizontal ? size : cross), h(horizontal ? cross : size);
            Box(Tag(SizeIn(m, w, h, w, h, false), nodes, tag));
        }
        void Start(std::vector<int> d) {
            data.Set(std::move(d));
            stateHolder = std::make_unique<LazyListState>(startIndex);
            state = stateHolder.get();
            composition.SetContent([this] {
                LazyListState& st = *state;
                const std::vector<int> d = data.Get();
                auto body = [this, d, &st] {
                    Column(Modifier{}, [this, d, &st] {
                        LazyListOptions o;
                        o.reverseLayout = reverse;
                        o.arrangement = arrangement.Get();
                        o.horizontalAlignment = crossAlign.Get();
                        o.verticalAlignment = AlignmentV{ crossAlign.Get().bias };
                        o.contentPadding = horizontal ? PaddingValues{ Dp(startPadding), Dp(0), Dp(endPadding), Dp(0) }
                                                      : PaddingValues{ Dp(0), Dp(startPadding), Dp(0), Dp(endPadding) };
                        const Dp min(minSize.Get()), max(maxSize.Get()), cross(crossSize.value_or(0));
                        Modifier m = horizontal ? SizeIn({}, min, cross, max, Dp(crossSize.value_or(400)), false)
                                                : SizeIn({}, cross, min, Dp(crossSize.value_or(400)), max, false);
                        if (!crossSize) m = FillMax(m, horizontal ? Axis::Vertical : Axis::Horizontal);
                        m = LayoutMod(m, [this](MeasureScope& scope, Measurable& inner, const Constraints& c) {
                            ++measures;
                            Placeable& p = inner.Measure(c);
                            return scope.Layout(p.Width(), p.Height(), [&p](PlacementScope& place) { place.Place(p, 0, 0); });
                        });
                        auto content = [this, d](LazyListScope& s) {
                            if (emptyHeader) s.StickyHeader([](int) {});
                            if (!group.empty()) s.Item([this] { for (const int tag : group) Item(tag); });
                            for (const int tag : d) {
                                auto item = [this, tag, last = d.back()] {
                                    Item(tag);
                                    if (emptyChild && tag != last) Box(Modifier{});
                                    if (twoChildren) {
                                        if (secondNoAnim.count(tag)) noAnim.insert(tag + 1);
                                        Item(tag + 1);
                                    }
                                };
                                if (stickyHeader && *stickyHeader == tag) s.StickyHeader([item](int) { item(); }, rt::Key(tag + 1000));
                                else s.Item(item, rt::Key(tag + 1000));
                            }
                        };
                        if (horizontal) LazyRow(Tag(m, nodes, kContainerTag), st, content, o);
                        else LazyColumn(Tag(m, nodes, kContainerTag), st, content, o);
                    });
                };
                auto themed = [&, body] {
                    if (rtl) rt::Composition::Current()->Provide(ui::LocalLayoutDirection, ui::LayoutDirection::Rtl, body);
                    else body();
                };
                if (lookahead) foundation::LookaheadScope([&, themed](ui::LookaheadScope&) { themed(); });
                else themed();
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
        int MainSize(int tag) const {
            const IntSize size = nodes.at(tag)->Size();
            return horizontal ? size.width : size.height;
        }
        int Container() const { return MainSize(kContainerTag); }
        int At(int tag, bool alongX) const {
            if (!nodes.count(tag)) return INT_MIN;
            const auto [x, y] = nodes.at(tag)->PositionInRoot();
            const auto [cx, cy] = nodes.at(kContainerTag)->PositionInRoot();
            return RoundJava(alongX ? x - cx : y - cy);
        }
        int Main(int tag) const { return At(tag, horizontal); }
        int Cross(int tag) const { return At(tag, !horizontal); }
        // assertPositions: with reverseLayout (autoReverse) the expected offsets count from the end.
        bool Positions(std::vector<std::pair<int, float>> expected, std::optional<bool> autoReverse = std::nullopt, float fraction = -1) {
            const bool rev = autoReverse.value_or(reverse) != (horizontal && rtl);
            bool ok = true;
            for (const auto& [tag, e] : expected) {
                int want = int(std::lround(e));
                if (rev && nodes.count(tag)) want = Container() - MainSize(tag) - want;
                const int got = Main(tag);
                if (got != want) {
                    std::fprintf(stderr, "    tag %d at %d, want %d (fraction %.3f, reverse %d, lookahead %d)\n", tag, got, want, double(fraction), int(reverse), int(lookahead));
                    ok = false;
                }
            }
            return ok;
        }
        bool Crosses(std::vector<std::pair<int, float>> expected, float fraction = -1) {
            bool ok = true;
            for (const auto& [tag, e] : expected) {
                const int want = int(std::lround(e)), got = Cross(tag);
                if (got != want) {
                    std::fprintf(stderr, "    tag %d cross at %d, want %d (fraction %.3f, reverse %d, lookahead %d)\n", tag, got, want, double(fraction), int(reverse), int(lookahead));
                    ok = false;
                }
            }
            return ok;
        }
        // assertIsNotDisplayed: not placed, or outside the list.
        bool Hidden(int tag) {
            if (!nodes.count(tag)) return true;
            const int at = Main(tag);
            return at >= Container() || at + MainSize(tag) <= 0;
        }
        std::vector<std::pair<int, int>> LayoutInfo() {
            std::vector<std::pair<int, int>> out;
            for (const auto& i : state->LayoutInfo().visibleItemsInfo)
                for (const int tag : data.Peek())
                    if (rt::Key(tag + 1000) == i.key) out.push_back({ tag, i.offset });
            return out;
        }
    };

    template <class Setup> void ForListVariants(Setup&& setup) {
        for (bool horizontal : { false, true })
            for (bool reverse : { false, true }) setup(reverse, horizontal, false);
        setup(false, false, true);
    }
}

TEST(LazyPlacementReordersItems) {
    ForListVariants([](bool reverse, bool horizontal, bool lookahead) {
        {   // reorderTwoItems
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            p.Start({ 0, 1 });
            CHECK(p.Positions({ { 0, 0 }, { 1, kItem } }));
            p.Change({ 1, 0 });
            p.OnAnimationFrame([&](float f) { CHECK(p.Positions({ { 0, kItem * f }, { 1, kItem - kItem * f } }, std::nullopt, f)); });
        }
        {   // reorderTwoItems_layoutInfoHasFinalPositions
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            p.Start({ 0, 1 });
            CHECK(p.LayoutInfo() == (std::vector<std::pair<int, int>>{ { 0, 0 }, { 1, int(kItem) } }));
            p.Change({ 1, 0 });
            p.OnAnimationFrame([&](float) { CHECK(p.LayoutInfo() == (std::vector<std::pair<int, int>>{ { 1, 0 }, { 0, int(kItem) } })); });
        }
        {   // reorderFirstAndLastItems
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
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
            p.horizontal = horizontal;
            p.lookahead = lookahead;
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
            p.horizontal = horizontal;
            p.lookahead = lookahead;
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
            p.horizontal = horizontal;
            p.lookahead = lookahead;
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
    ForListVariants([](bool reverse, bool horizontal, bool lookahead) {
        {   // itemSizeChangeAnimatesNextItems
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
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
            p.horizontal = horizontal;
            p.lookahead = lookahead;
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
            p.horizontal = horizontal;
            p.lookahead = lookahead;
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
            p.horizontal = horizontal;
            p.lookahead = lookahead;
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
    for (auto [horizontal, lookahead] : { std::pair{ false, false }, std::pair{ true, false }, std::pair{ false, true } }) {   // noAnimationWhenParentSizeChanges_reverseLayout_itemsStayInPlace
        Placement p;
        p.horizontal = horizontal;
        p.lookahead = lookahead;
        p.reverse = true;
        p.arrangement.Set(horizontal ? Arrangement::Start() : Arrangement::Top());
        p.minSize.Set(kItem * 5);
        p.maxSize.Set(kItem * 5);
        p.Start({ 0, 1 });
        CHECK(p.Positions({ { 1, 0 }, { 0, kItem } }, false));
        p.minSize.Set(kItem * 3);
        p.maxSize.Set(kItem * 3);
        p.Frames(1);   // the change lands on this frame
        p.OnAnimationFrame([&](float f) { CHECK(p.Positions({ { 1, 0 }, { 0, kItem } }, false, f)); });
    }
    for (auto [horizontal, lookahead] : { std::pair{ false, false }, std::pair{ true, false }, std::pair{ false, true } }) {   // noAnimationWhenLayoutShrinksWithItem_reverseLayout
        Placement p;
        p.horizontal = horizontal;
        p.lookahead = lookahead;
        p.reverse = true;
        p.Start({ 0, 1 });
        CHECK(p.Positions({ { 1, 0 }, { 0, kItem } }, false));
        p.sizes.Set({ { 0, kItem2 } });
        p.Frames(1);   // the change lands on this frame
        p.OnAnimationFrame([&](float f) { CHECK(p.Positions({ { 1, 0 }, { 0, kItem } }, false, f)); });
    }
}

TEST(LazyPlacementMovesOutOfBounds) {
    ForListVariants([](bool reverse, bool horizontal, bool lookahead) {
        {   // moveItemToTheBottomOutsideOfBounds (+ _withSpacing)
            for (const float sp : { 0.0f, kSpacing }) {
                Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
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
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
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
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            const float step = kItem + kSpacing;
            p.arrangement.Set(Arrangement::SpacedBy(Dp(kSpacing)));
            p.Start({ 0, 1, 2, 3 });
            p.Change({ 1, 2, 3, 0 });
            p.OnAnimationFrame([&](float f) {
                CHECK(p.Positions({ { 0, step * 3 * f }, { 1, step - step * f }, { 2, step * 2 - step * f }, { 3, step * 3 - step * f } }, std::nullopt, f));
            });
        }
    });
}

TEST(LazyPlacementMovesOutOfBoundsMore) {
    {   // moveItemToTheTop_itemWithMoreChildren_outsideBounds_shouldNotCrash (+ the
        // crossAxisAlignmentDefined variant of movingAwayItem_itemWithMoreChildren)
        for (const bool center : { false, true }) ForListVariants([&](bool reverse, bool horizontal, bool lookahead) {
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            p.maxSize.Set(kItem * 3);
            p.startIndex = 3;
            p.emptyChild = true;
            if (center) p.crossAlign.Set(AlignmentH::CenterHorizontally());
            p.Start({ 0, 1, 2, 3, 4, 5 });
            CHECK(p.Positions({ { 3, 0 }, { 4, kItem }, { 5, kItem * 2 } }));
            p.Change({ 5, 0, 1, 2, 3, 4 });
            p.OnAnimationFrame([&](float f) {
                if (f == 1.0f) CHECK(p.Positions({ { 2, 0 }, { 3, kItem }, { 4, kItem * 2 } }, std::nullopt, f));
            });
        });
    }
    {   // moveItemToTheTopOutsideOfBounds_differentSizes
        ForListVariants([](bool reverse, bool horizontal, bool lookahead) {
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            p.maxSize.Set(kItem2 + kItem3 + kItem);
            p.startIndex = 3;
            p.sizes.Set({ { 3, kItem2 }, { 1, kItem3 } });
            p.Start({ 0, 1, 2, 3, 4, 5 });
            const float item3 = kItem2, item4 = kItem, item1 = kItem3;
            CHECK(p.Positions({ { 3, 0 }, { 4, item3 }, { 5, item3 + item4 } }));
            p.Change({ 0, 4, 2, 3, 1, 5 });
            p.OnAnimationFrame([&](float f) {
                CHECK(!p.nodes.count(2));
                const float o1 = -item1 + (kItem2 + item1) * f, o4 = item3 - (item3 + item4) * f;
                std::vector<std::pair<int, float>> e{ { 3, 0 }, { 5, item3 + item4 - (item4 - item1) * f } };
                if (o4 > -item4) e.push_back({ 4, o4 }); else CHECK(p.Hidden(4));
                if (o1 > -item1) e.push_back({ 1, o1 }); else CHECK(p.Hidden(1));
                CHECK(p.Positions(e, std::nullopt, f));
            });
        });
    }
    {   // moveItemToTheBottomOutsideOfBounds_differentSizes
        ForListVariants([](bool reverse, bool horizontal, bool lookahead) {
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            const float listSize = kItem2 + kItem3 + kItem;
            p.maxSize.Set(listSize);
            p.sizes.Set({ { 0, kItem2 }, { 4, kItem3 } });
            p.Start({ 0, 1, 2, 3, 4, 5 });
            const float item0 = kItem2, item1 = kItem, item4 = kItem3, after = listSize;
            CHECK(p.Positions({ { 0, 0 }, { 1, item0 }, { 2, item0 + item1 } }));
            p.Change({ 0, 4, 2, 3, 1, 5 });
            p.OnAnimationFrame([&](float f) {
                const float o1 = item0 + (after - item0) * f, o4 = after - (after - item0) * f;
                std::vector<std::pair<int, float>> e{ { 0, 0 }, { 2, item0 + item1 - (item1 - item4) * f } };
                if (o1 < after) e.push_back({ 1, o1 }); else CHECK(p.Hidden(1));
                if (o4 < listSize) e.push_back({ 4, o4 }); else CHECK(p.Hidden(4));
                CHECK(p.Positions(e, std::nullopt, f));
            });
        });
    }
    {   // itemWithSpecsIsMovingOut
        ForListVariants([](bool reverse, bool horizontal, bool lookahead) {
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            const float listSize = kItem * 2;
            p.maxSize.Set(listSize);
            p.noAnim = { 0, 2, 3 };
            p.Start({ 0, 1, 2, 3 });
            p.Change({ 0, 2, 3, 1 });
            p.OnAnimationFrame([&](float f) {
                const float o1 = kItem + (listSize - kItem) * f;
                std::vector<std::pair<int, float>> e{ { 0, 0 } };
                if (o1 < listSize) e.push_back({ 1, o1 }); else CHECK(p.Hidden(1));
                CHECK(p.Positions(e, std::nullopt, f));
            });
        });
    }
    {   // moveTwoItemsToTheTopOutsideOfBounds (+ _withReordering)
        for (const bool reorder : { false, true }) ForListVariants([&](bool reverse, bool horizontal, bool lookahead) {
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            p.maxSize.Set(kItem * 3);
            p.startIndex = 3;
            p.Start({ 0, 1, 2, 3, 4, 5 });
            CHECK(p.Positions({ { 3, 0 }, { 4, kItem }, { 5, kItem * 2 } }));
            p.Change(reorder ? std::vector<int>{ 0, 5, 4, 3, 2, 1 } : std::vector<int>{ 0, 4, 5, 3, 1, 2 });
            p.OnAnimationFrame([&](float f) {
                std::map<int, float> o;
                if (!reorder) o = { { 2, -kItem + kItem * 3 * f }, { 5, kItem * 2 - kItem * 3 * f }, { 1, -kItem * 2 + kItem * 3 * f }, { 4, kItem - kItem * 3 * f } };
                else o = { { 2, -kItem + kItem * 2 * f }, { 4, kItem - kItem * 2 * f }, { 1, -kItem * 2 + kItem * 4 * f }, { 5, kItem * 2 - kItem * 4 * f } };
                std::vector<std::pair<int, float>> e{ { 3, 0 } };
                for (const auto& [tag, v] : o)
                    if (v > -kItem) e.push_back({ tag, v }); else CHECK(p.Hidden(tag));
                CHECK(p.Positions(e, std::nullopt, f));
            });
        });
    }
    {   // moveTwoItemsToTheBottomOutsideOfBounds (+ _withReordering)
        for (const bool reorder : { false, true }) ForListVariants([&](bool reverse, bool horizontal, bool lookahead) {
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            const float listSize = kItem * 3;
            p.maxSize.Set(listSize);
            p.Start({ 0, 1, 2, 3, 4 });
            CHECK(p.Positions({ { 0, 0 }, { 1, kItem }, { 2, kItem * 2 } }));
            p.Change(reorder ? std::vector<int>{ 0, 4, 3, 2, 1 } : std::vector<int>{ 0, 3, 4, 1, 2 });
            p.OnAnimationFrame([&](float f) {
                std::map<int, float> o;
                if (!reorder) o = { { 1, kItem + (listSize - kItem) * f }, { 3, listSize - (listSize - kItem) * f }, { 2, kItem * 2 + (listSize - kItem) * f }, { 4, listSize + kItem - (listSize - kItem) * f } };
                else o = { { 2, kItem * 2 + (listSize - kItem * 2) * f }, { 3, listSize - (listSize - kItem * 2) * f }, { 1, kItem + listSize * f }, { 4, listSize + kItem - listSize * f } };
                std::vector<std::pair<int, float>> e{ { 0, 0 } };
                for (const auto& [tag, v] : o)
                    if (v < listSize) e.push_back({ tag, v }); else CHECK(p.Hidden(tag));
                CHECK(p.Positions(e, std::nullopt, f));
            });
        });
    }
}

TEST(LazyPlacementAlignmentAndPadding) {
    {   // animateAlignmentChange
        ForListVariants([](bool reverse, bool horizontal, bool lookahead) {
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            p.crossSize = kItem;
            p.itemCross = { { 1, kItem }, { 2, kItem2 }, { 3, kItem3 } };
            p.sizes.Set({ { 1, kItem }, { 2, kItem }, { 3, kItem } });
            p.crossAlign.Set(AlignmentH::End());
            p.Start({ 1, 2, 3 });
            const float s2 = kItem - kItem2, s3 = kItem - kItem3, e2 = kItem / 2 - kItem2 / 2, e3 = kItem / 2 - kItem3 / 2;
            CHECK(p.Positions({ { 1, 0 }, { 2, kItem }, { 3, kItem * 2 } }));
            CHECK(p.Crosses({ { 1, 0 }, { 2, s2 }, { 3, s3 } }));
            p.crossAlign.Set(AlignmentH::CenterHorizontally());
            p.Frames(1);
            p.OnAnimationFrame([&](float f) {
                CHECK(p.Positions({ { 1, 0 }, { 2, kItem }, { 3, kItem * 2 } }, std::nullopt, f));
                CHECK(p.Crosses({ { 1, 0 }, { 2, s2 + (e2 - s2) * f }, { 3, s3 + (e3 - s3) * f } }, f));
            });
        });
    }
    {   // animateAlignmentChange_multipleChildrenPerItem
        ForListVariants([](bool reverse, bool horizontal, bool lookahead) {
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            p.crossSize = kItem * 2;
            p.itemCross = { { 1, kItem }, { 2, kItem2 }, { 3, kItem3 } };
            p.sizes.Set({ { 1, kItem }, { 2, kItem }, { 3, kItem } });
            p.group = { 1, 2, 3 };
            p.Start({});
            p.crossAlign.Set(AlignmentH::End());
            p.Frames(1);
            const float c = kItem * 2;
            p.OnAnimationFrame([&](float f) {
                CHECK(p.Positions({ { 1, 0 }, { 2, kItem }, { 3, kItem * 2 } }, std::nullopt, f));
                CHECK(p.Crosses({ { 1, (c - kItem) * f }, { 2, (c - kItem2) * f }, { 3, (c - kItem3) * f } }, f));
            });
        });
    }
    {   // animateAlignmentChange_rtl (vertical only upstream)
        for (auto [reverse, lookahead] : { std::pair{ false, false }, std::pair{ true, false }, std::pair{ false, true } }) {
            Placement p;
            p.reverse = reverse;
            p.lookahead = lookahead;
            p.rtl = true;
            p.crossSize = kItem;
            p.itemCross = { { 1, kItem }, { 2, kItem2 }, { 3, kItem3 } };
            p.sizes.Set({ { 1, kItem }, { 2, kItem }, { 3, kItem } });
            p.crossAlign.Set(AlignmentH::End());
            p.Start({ 1, 2, 3 });
            CHECK(p.Positions({ { 1, 0 }, { 2, kItem }, { 3, kItem * 2 } }));
            CHECK(p.Crosses({ { 1, 0 }, { 2, 0 }, { 3, 0 } }));
            p.crossAlign.Set(AlignmentH::CenterHorizontally());
            p.Frames(1);
            p.OnAnimationFrame([&](float f) {
                CHECK(p.Positions({ { 1, 0 }, { 2, kItem }, { 3, kItem * 2 } }, std::nullopt, f));
                CHECK(p.Crosses({ { 1, 0 }, { 2, (kItem / 2 - kItem2 / 2) * f }, { 3, (kItem / 2 - kItem3 / 2) * f } }, f));
            });
        }
    }
    {   // moveItemToEndCausingNextItemsToAnimate_withContentPadding
        ForListVariants([](bool reverse, bool horizontal, bool lookahead) {
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            p.startPadding = 8;
            p.endPadding = 12;
            p.Start({ 0, 1, 2, 3, 4 });
            const float sp = reverse ? 12.0f : 8.0f;
            CHECK(p.Positions({ { 0, sp }, { 1, sp + kItem }, { 2, sp + kItem * 2 }, { 3, sp + kItem * 3 }, { 4, sp + kItem * 4 } }));
            p.Change({ 0, 2, 3, 4, 1 });
            p.OnAnimationFrame([&](float f) {
                CHECK(p.Positions({ { 0, sp }, { 1, sp + kItem + kItem * 3 * f }, { 2, sp + kItem * 2 - kItem * f },
                                    { 3, sp + kItem * 3 - kItem * f }, { 4, sp + kItem * 4 - kItem * f } }, std::nullopt, f));
            });
        });
    }
    {   // removingItemsCauseOutOfBoundsItemToPopUp_withContentPadding
        ForListVariants([](bool reverse, bool horizontal, bool lookahead) {
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            p.maxSize.Set(kItem * 4);
            p.startPadding = 8;
            p.endPadding = 12;
            p.Start({ 0, 1, 2, 3, 4 });
            const float sp = reverse ? 12.0f : 8.0f;
            CHECK(p.Positions({ { 0, sp }, { 1, sp + kItem }, { 2, sp + kItem * 2 }, { 3, sp + kItem * 3 } }));
            p.Change({ 1, 2, 3, 4 });
            p.OnAnimationFrame([&](float f) {
                CHECK(p.Positions({ { 1, sp + kItem - kItem * f }, { 2, sp + kItem * 2 - kItem * f },
                                    { 3, sp + kItem * 3 - kItem * f }, { 4, sp + kItem * 4 - kItem * f } }, std::nullopt, f));
            });
        });
    }
}

TEST(LazyPlacementScrolling) {
    const std::vector<int> eight{ 0, 1, 2, 3, 4, 5, 6, 7 };
    struct Case { const char* name; int start; float scroll; int first; bool different; bool toItem; };
    for (const Case& c : { Case{ "noAnimationWhenScrolledToOtherPosition", 0, kItem / 2, 0, false, true },
                           Case{ "noAnimationWhenScrollForwardBySmallOffset", 0, kItem / 2, 0, false, false },
                           Case{ "noAnimationWhenScrollBackwardBySmallOffset", 2, -kItem / 2, 1, false, false },
                           Case{ "noAnimationWhenScrollForwardByLargeOffset", 0, kItem * 2.5f, 2, false, false },
                           Case{ "noAnimationWhenScrollBackwardByLargeOffset", 3, -kItem * 2.5f, 0, false, false },
                           Case{ "noAnimationWhenScrollForwardByLargeOffset_differentSizes", 0, kItem + kItem2 + kItem / 2, 2, true, false },
                           Case{ "noAnimationWhenScrollBackwardByLargeOffset_differentSizes", 3, -(kItem + kItem2 + kItem / 2), 0, true, false } })
        ForListVariants([&](bool reverse, bool horizontal, bool lookahead) {
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            p.maxSize.Set(kItem * 3);
            p.startIndex = c.start;
            if (c.different) p.sizes.Set({ { 1, kItem2 }, { 3, kItem2 }, { 5, kItem2 }, { 7, kItem2 } });
            p.Start(eight);
            if (c.toItem) p.state->ScrollToItem(0, int(c.scroll));
            else p.state->ScrollBy(c.scroll);
            const int a = c.first;
            const float sa1 = p.SizeOf(a + 1);
            p.OnAnimationFrame([&](float f) {
                const bool ok = p.Positions({ { a, -kItem / 2 }, { a + 1, kItem / 2 }, { a + 2, sa1 + kItem / 2 }, { a + 3, sa1 + kItem * 3 / 2 } }, std::nullopt, f);
                if (!ok) std::fprintf(stderr, "    %s\n", c.name);
                CHECK(ok);
            });
        });
    {   // noAnimationWhenScrollForwardBySmallOffsetAndThenLargeOffset
        ForListVariants([&](bool reverse, bool horizontal, bool lookahead) {
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            p.maxSize.Set(kItem * 2.2f);
            p.Start(eight);
            p.state->ScrollBy(kItem * 0.5f);
            p.state->ScrollBy(kItem * 1.0f);
            p.OnAnimationFrame([&](float f) {
                CHECK(p.Positions({ { 1, -kItem / 2 }, { 2, kItem / 2 }, { 3, kItem * 3 / 2 } }, std::nullopt, f));
            });
        });
    }
    {   // noAnimationWhenParentSizeShrinks / noAnimationWhenParentSizeExpands
        for (const bool shrink : { true, false }) ForListVariants([&](bool reverse, bool horizontal, bool lookahead) {
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            p.maxSize.Set(shrink ? kItem * 3 : kItem * 2);
            p.Start({ 0, 1, 2 });
            p.maxSize.Set(shrink ? kItem * 2 : kItem * 3);
            p.OnAnimationFrame([&](float f) {
                if (shrink) {
                    CHECK(p.Positions({ { 0, 0 }, { 1, kItem } }, std::nullopt, f));
                    CHECK(p.Hidden(2));
                } else {
                    CHECK(p.Positions({ { 0, 0 }, { 1, kItem }, { 2, kItem * 2 } }, std::nullopt, f));
                }
            });
        });
    }
    {   // scrollIsAffectingItemsMovingWithinViewport
        ForListVariants([](bool reverse, bool horizontal, bool lookahead) {
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            p.maxSize.Set(kItem * 2);
            p.Start({ 0, 1, 2, 3 });
            p.Change({ 0, 2, 1, 3 });
            const float d = kSpacing;
            p.OnAnimationFrame([&](float f) {
                if (f == 0) {
                    CHECK(p.Positions({ { 0, 0 }, { 1, kItem }, { 2, kItem * 2 } }, std::nullopt, f));
                    p.state->ScrollBy(d);
                    p.Pump();
                }
                CHECK(p.Positions({ { 0, -d }, { 1, kItem - d + kItem * f }, { 2, kItem * 2 - d - kItem * f } }, std::nullopt, f));
            });
        });
    }
    {   // scrollIsNotAffectingItemMovingToTheBottomOutsideOfBounds
        ForListVariants([](bool reverse, bool horizontal, bool lookahead) {
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            p.maxSize.Set(kItem * 2);
            p.Start({ 0, 1, 2, 3, 4 });
            p.Change({ 0, 4, 2, 3, 1 });
            const float d = kSpacing;
            p.OnAnimationFrame([&](float f) {
                if (f == 0) {
                    CHECK(p.Positions({ { 0, 0 }, { 1, kItem } }, std::nullopt, f));
                    p.state->ScrollBy(d);
                    p.Pump();
                }
                CHECK(p.Positions({ { 0, -d }, { 1, kItem + kItem * f } }, std::nullopt, f));
            });
        });
    }
    {   // scrollIsNotAffectingItemMovingToTheTopOutsideOfBounds
        ForListVariants([](bool reverse, bool horizontal, bool lookahead) {
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            p.maxSize.Set(kItem * 2);
            p.startIndex = 2;
            p.Start({ 0, 1, 2, 3, 4 });
            p.Change({ 3, 0, 1, 2, 4 });
            const float d = -kSpacing;
            p.OnAnimationFrame([&](float f) {
                if (f == 0) {
                    CHECK(p.Positions({ { 2, 0 }, { 3, kItem } }, std::nullopt, f));
                    p.state->ScrollBy(d);
                    p.Pump();
                }
                float moving = kItem - kItem * 2 * f;
                if (lookahead) {
                    // The newly composed leading item changes the lookahead target. An
                    // interrupted tween switches to the animator's medium-low spring.
                    static const auto spec = anim::Spring(1, anim::spring::StiffnessMediumLow, 1);
                    moving = spec->ValueAt(int(f * 4) * 16'000'000LL, { kItem }, { -2 * kItem - d }, {}, 1)[0];
                }
                CHECK(p.Positions({ { 2, -d }, { 3, moving } }, std::nullopt, f));
            });
        });
    }
    {   // afterScrollingEnoughToReachNewPositionScrollDeltasStartAffectingPosition
        ForListVariants([](bool reverse, bool horizontal, bool lookahead) {
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            p.maxSize.Set(kItem * 2);
            p.Start({ 0, 1, 2, 3, 4 });
            p.Change({ 0, 4, 2, 3, 1 });
            const float d = kSpacing;
            p.OnAnimationFrame([&](float f) {
                if (f == 0) {
                    CHECK(p.Positions({ { 0, 0 }, { 1, kItem } }, std::nullopt, f));
                    p.state->ScrollBy(kItem * 2);
                    p.Pump();
                    CHECK(p.Positions({ { 2, 0 }, { 3, kItem }, { 1, kItem } }, std::nullopt, f));
                    p.state->ScrollBy(d);
                    p.Pump();
                    CHECK(p.Positions({ { 2, -d }, { 3, kItem - d }, { 1, kItem - d } }, std::nullopt, f));
                }
                CHECK(p.Positions({ { 2, -d }, { 3, kItem - d }, { 1, kItem - d + kItem * f } }, std::nullopt, f));
            });
        });
    }
    {   // animationWhenTryingToStayInTheStart
        ForListVariants([](bool reverse, bool horizontal, bool lookahead) {
            Placement p;
            p.reverse = reverse;
            p.horizontal = horizontal;
            p.lookahead = lookahead;
            p.maxSize.Set(kItem * 3);
            const float listSize = kItem * 2.5f;
            p.Start({ 1, 2, 3, 4 });
            p.Change({ 0, 1, 2, 3 });
            p.state->ScrollToItem(0, 0);
            p.OnAnimationFrame([&](float f) {
                std::vector<std::pair<int, float>> e{ { 0, 0 }, { 1, kItem * f }, { 2, kItem + kItem * f } };
                const float o3 = kItem * 2 + kItem * f;
                if (o3 < listSize) e.push_back({ 3, o3 }); else CHECK(p.Hidden(4));
                CHECK(p.Positions(e, std::nullopt, f));
            });
        });
    }
}

TEST(LazyPlacementFramesDoNotRemeasure) {   // reorderFirstAndLastItems_noNewLayoutInfoProduced
    ForListVariants([](bool reverse, bool horizontal, bool lookahead) {
        Placement p;
        p.reverse = reverse;
        p.horizontal = horizontal;
        p.lookahead = lookahead;
        p.Start({ 0, 1, 2, 3, 4 });
        p.Change({ 4, 1, 2, 3, 0 });
        int start = 0;
        p.OnAnimationFrame([&](float f) {
            if (f == 0) start = p.measures;
            CHECK(p.Positions({ { 0, 4 * kItem * f }, { 4, 4 * kItem * (1 - f) } }, std::nullopt, f));
        });
        p.Frames(1);
        CHECK(p.measures <= start + 2);
    });
}

TEST(LazyPlacementInterruptedSizeChange) {
    ForListVariants([](bool reverse, bool horizontal, bool lookahead) {
        Placement p;
        p.reverse = reverse;
        p.horizontal = horizontal;
        p.lookahead = lookahead;
        const auto spec = anim::Spring(1, anim::spring::StiffnessMedium, 1);
        p.specs = { { 0, spec }, { 1, spec } };
        p.minSize.Set(kContainer);
        p.Start({ 0, 1 });
        p.sizes.Set({ { 0, kItem2 } });
        constexpr std::int64_t frame = 16'000'000;
        const anim::Vec from{ kItem }, to{ kItem2 }, zero{};
        auto value = [&](int f, anim::Vec a, anim::Vec b, anim::Vec velocity = {}) { return spec->ValueAt(f * frame, a, b, velocity, 1)[0]; };
        // Start, then advance the first spring by one frame.
        p.OnAnimationFrame([&](float f) {
            CHECK(p.Positions({ { 0, 0 }, { 1, value(int(f), from, to) } }, std::nullopt, f));
        }, 16);
        p.sizes.Set({ { 0, 0 } });
        p.Frames(1);   // the old spring advances once more before this frame's measure
        const float at = value(2, from, to);
        const auto velocity = spec->VelocityAt(2 * frame, from, to, zero, 1);
        // Like Animatable, the interrupted spring starts at the last sampled frame's time.
        CHECK(p.Positions({ { 0, 0 }, { 1, at } }, std::nullopt, 0));
        p.Frames(1);
        CHECK(p.Positions({ { 0, 0 }, { 1, value(1, { float(std::lround(at)) }, zero, velocity) } }, std::nullopt, 1));
    });
}

TEST(LazyPlacementUsesTheLookaheadTargetInApproach) {
    std::map<int, LayoutNode*> nodes;
    LazyListState state;
    Owner owner;
    owner.SetDensity({ 1, 1 });
    rt::Composition composition{ owner.Root(), rt::Dispatcher::Main() };
    composition.SetContent([&] {
        foundation::LookaheadScope([&](ui::LookaheadScope&) {
            auto m = LayoutMod({}, [](MeasureScope& s, Measurable& inner, const Constraints&) {
                const int width = s.IsLookingAhead() ? 60 : 100;
                Placeable& p = inner.Measure({ width, width, 40, 40 });
                return s.Layout(p.Width(), p.Height(), [&p](PlacementScope& place) { place.Place(p, 0, 0); });
            });
            LazyListOptions o;
            o.horizontalAlignment = AlignmentH::End();
            LazyColumn(Tag(m, nodes, 0), state, [&](LazyListScope& s) {
                s.Item([&] { Box(Tag(AnimateItem(RequiredSize({}, Dp(20), Dp(20))), nodes, 1)); });
            }, o);
        });
    });
    rt::Composition::RecomposeAll();
    owner.MeasureAndLayout({ 100, 40 });
    CHECK(nodes.count(0) && nodes.count(1));
    if (!nodes.count(0) || !nodes.count(1)) return;
    CHECK_EQ(nodes.at(0)->Size().width, 100);
    CHECK_EQ(state.LayoutInfo().viewportSize.width, 60);
    CHECK_EQ(nodes.at(1)->PositionInRoot().x - nodes.at(0)->PositionInRoot().x, 40.0f);
}
