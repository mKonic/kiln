// LazyStaggeredGridInLookaheadTest and the lookahead cases of LazyGridTest and LazyListTest
// (compose/foundation lazy-tests), on both axes. Positions are
// recorded the way upstream's trackPositions does: in the lookahead pass, the lookahead position
// relative to the root; in the approach pass, the position in the root.
#include "Check.h"
#include <kiln/Function.h>

#include "kiln/foundation/AnimatedVisibility.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/Lazy.h"
#include "kiln/foundation/Overscroll.h"
#include <climits>
#include <cmath>
#include <string>
#include <cstdio>
#include <map>
#include <memory>
#include <algorithm>
#include <optional>
#include <set>
#include <random>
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

    Modifier RequiredHeight(Modifier m, Dp h) { return SizeIn(std::move(m), Dp::Unspecified(), h, Dp::Unspecified(), h, false); }
    Modifier RequiredWidth(Modifier m, Dp w) { return SizeIn(std::move(m), w, Dp::Unspecified(), w, Dp::Unspecified(), false); }
    Modifier FillMaxWidth(Modifier m) { return FillMax(std::move(m), Axis::Horizontal); }

    constexpr int kUnspecified = INT32_MIN;   // UnspecifiedOffset: only the other axis is checked
    using Positions = std::map<int, IntOffset>;
    IntOffset Round(Offset o) { return { int(std::lround(o.x)), int(std::lround(o.y)) }; }

    // Modifier.trackPositions.
    Modifier Track(Modifier m, Positions& lookahead, Positions& approach, ui::LookaheadScope& scope, int item) {
        return LayoutMod(std::move(m), [&lookahead, &approach, &scope, item](MeasureScope& s, Measurable& inner, const Constraints& c) {
            Placeable& p = inner.Measure(c);
            return s.Layout(p.Width(), p.Height(), [&p, &lookahead, &approach, &scope, item](PlacementScope& place) {
                const LayoutCoordinates* coords = place.Coordinates();
                if (coords) {
                    if (place.IsLookingAhead()) lookahead[item] = Round(scope.LocalLookaheadPositionOf(coords->FindRootCoordinates(), *coords));
                    else approach[item] = Round(coords->PositionInRoot());
                }
                place.Place(p, 0, 0);
            });
        });
    }

    struct Fixture {
        Owner owner;
        std::int64_t frameNs = 0;
        IntSize window{ 1000, 1000 };
        rt::Composition composition{ owner.Root(), rt::Dispatcher::Main() };
        Fixture() { owner.SetDensity({ 1, 1 }); }
        // The content at the window's top start, as in a test rule's host.
        kiln::Function<void()> body;
        void Content(kiln::Function<void()> content) {
            body = std::move(content);
            composition.SetContent([this] { Box({}, Alignment::TopStart(), false, [this] { body(); }); });
        }
        void Pump() { rt::Composition::RecomposeAll(); owner.MeasureAndLayout(window); }
        void Frames(int n) { for (int i = 0; i < n; ++i) { frameNs += 16'000'000; rt::Dispatcher::Main().RunFrame(frameNs); Pump(); } }
    };

    float Main(bool vertical, Offset o) { return vertical ? o.y : o.x; }
    int Main(bool vertical, IntOffset o) { return vertical ? o.y : o.x; }
    std::optional<int> MainOf(bool vertical, const Positions& p, int item) {
        auto it = p.find(item);
        if (it == p.end()) return std::nullopt;
        return Main(vertical, it->second);
    }

    // CHECK_EQ on an optional main-axis position, printing both on a mismatch.
    bool SameMain(std::optional<int> actual, std::optional<int> want, const char* what, int item, float fraction = -1) {
        if (actual == want) return true;
        auto str = [](std::optional<int> v) { return v ? std::to_string(*v) : std::string("null"); };
        std::printf("    %s %d: %s, want %s (fraction %.3f)\n", what, item, str(actual).c_str(), str(want).c_str(), fraction);
        return false;
    }
    bool OffsetEquals(std::optional<IntOffset> expected, std::optional<IntOffset> actual, const char* what, int item) {
        bool ok;
        if (!expected || !actual) ok = expected.has_value() == actual.has_value();
        else if (expected->x == kUnspecified || actual->x == kUnspecified) ok = expected->y == actual->y;
        else if (expected->y == kUnspecified || actual->y == kUnspecified) ok = expected->x == actual->x;
        else ok = *expected == *actual;
        if (!ok) {
            auto str = [](std::optional<IntOffset> o) {
                char b[48];
                if (!o) std::snprintf(b, sizeof b, "null");
                else std::snprintf(b, sizeof b, "(%d, %d)", o->x, o->y);
                return std::string(b);
            };
            std::printf("    %s %d: %s, want %s\n", what, item, str(actual).c_str(), str(expected).c_str());
        }
        return ok;
    }
    std::optional<IntOffset> Get(const Positions& p, int item) {
        auto it = p.find(item);
        return it == p.end() ? std::nullopt : std::optional{ it->second };
    }

    // (main, cross) as upstream writes each vertical case; horizontal ones swap the axes.
    std::optional<IntOffset> At(bool vertical, int cross, int main) {
        return vertical ? IntOffset{ cross, main } : IntOffset{ main, cross };
    }
    using Expected = std::vector<std::optional<IntOffset>>;

    enum class Kind { Staggered, Grid, List };
    const char* Name(Kind k) { return k == Kind::Staggered ? "staggered" : k == Kind::Grid ? "grid" : "list"; }

    // A lazy layout of `kind` along `vertical`: lanes (cells) apply to grids.
    template <class Item>
    void LazyOf(Kind kind, bool vertical, const Modifier& m, int lanes, const std::vector<int>& items, Item item, LazyStateBase& state) {
        switch (kind) {
        case Kind::Staggered: {
            auto content = [&](LazyStaggeredGridScope& s) { for (const int i : items) s.Item([item, i] { item(i); }, rt::Key(i)); };
            if (vertical) LazyVerticalStaggeredGrid(m, GridCells::Fixed(lanes), static_cast<LazyStaggeredGridState&>(state), content);
            else LazyHorizontalStaggeredGrid(m, GridCells::Fixed(lanes), static_cast<LazyStaggeredGridState&>(state), content);
            break;
        }
        case Kind::Grid: {
            auto content = [&](LazyGridScope& s) { for (const int i : items) s.Item([item, i] { item(i); }, rt::Key(i)); };
            if (vertical) LazyVerticalGrid(m, GridCells::Fixed(lanes), static_cast<LazyGridState&>(state), content);
            else LazyHorizontalGrid(m, GridCells::Fixed(lanes), static_cast<LazyGridState&>(state), content);
            break;
        }
        case Kind::List: {
            auto content = [&](LazyListScope& s) { for (const int i : items) s.Item([item, i] { item(i); }, rt::Key(i)); };
            if (vertical) LazyColumn(m, static_cast<LazyListState&>(state), content);
            else LazyRow(m, static_cast<LazyListState&>(state), content);
            break;
        }
        }
    }
    std::unique_ptr<LazyStateBase> StateOf(Kind kind, int first = 0) {
        if (kind == Kind::Staggered) return std::make_unique<LazyStaggeredGridState>(first);
        if (kind == Kind::Grid) return std::make_unique<LazyGridState>(first);
        return std::make_unique<LazyListState>(first);
    }

    // testLookaheadPositionWithPlacementAnimator.
    void LookaheadPositions(Kind kind, bool vertical, std::vector<int> initial, std::vector<int> target, int lanes, const Expected& initialExpected,
                            const Expected& targetExpected, int startingIndex = 0, std::optional<int> crossAxisSize = std::nullopt) {
        constexpr int itemSize = 100;
        rt::State<std::vector<int>> list{ initial };
        Positions lookahead, approach;
        const auto state = StateOf(kind, startingIndex);
        Fixture f;
        f.Content([&] {
            foundation::LookaheadScope([&](ui::LookaheadScope& scope) {
                const auto items = list.Get();
                const Dp main(float(itemSize * (int(items.size()) - startingIndex) / lanes));
                Modifier m = vertical ? RequiredHeight({}, main) : RequiredWidth({}, main);
                if (crossAxisSize) m = vertical ? RequiredWidth(m, Dp(float(*crossAxisSize))) : RequiredHeight(m, Dp(float(*crossAxisSize)));
                LazyOf(kind, vertical, m, lanes, items, [&](int item) {
                    LazyItemAnimationSpecs specs;
                    specs.fadeIn = nullptr;
                    specs.fadeOut = nullptr;
                    specs.placement = anim::Tween(160);
                    Box(RequiredSize(Track(AnimateItem({}, specs), lookahead, approach, scope, item), Dp(itemSize), Dp(itemSize)));
                }, *state);
            });
        });
        f.Pump();
        for (std::size_t i = 0; i < initial.size(); ++i) {
            CHECK(OffsetEquals(initialExpected[i], Get(lookahead, int(i)), "lookahead", int(i)));
            CHECK(OffsetEquals(initialExpected[i], Get(approach, int(i)), "approach", int(i)));
        }
        lookahead.clear();
        approach.clear();
        list.Set(target);
        f.Pump();
        for (int frame = 0; frame < 20; ++frame) {
            f.Frames(1);
            for (std::size_t i = 0; i < target.size(); ++i)
                CHECK(OffsetEquals(targetExpected[i], Get(lookahead, int(i)), "lookahead", int(i)));
        }
        for (std::size_t i = 0; i < target.size(); ++i) {
            const auto l = Get(lookahead, int(i));
            if (!l || Main(vertical, *l) + itemSize >= 0) CHECK(OffsetEquals(l, Get(approach, int(i)), "approach", int(i)));
        }
    }
}

TEST(LazyLookaheadPositions) {
    for (bool v : { true, false }) {
        // LazyListTest: the main axis only (lists have no cross-axis offset here).
        LookaheadPositions(Kind::List, v, { 0, 1, 2, 3 }, { 3, 2, 1, 0 }, 1, { At(v, 0, 0), At(v, 0, 100), At(v, 0, 200), At(v, 0, 300) },
                           { At(v, 0, 300), At(v, 0, 200), At(v, 0, 100), At(v, 0, 0) });
        LookaheadPositions(Kind::List, v, { 0, 1, 2, 3, 4 }, { 4, 3, 2, 1, 0 }, 1, { std::nullopt, At(v, 0, 0), At(v, 0, 100), At(v, 0, 200), At(v, 0, 300) },
                           { At(v, 0, 300), At(v, 0, 200), At(v, 0, 100), At(v, 0, 0), At(v, 0, -100) }, 1);
        LookaheadPositions(Kind::List, v, { 0, 1, 2, 3, 4, 5 }, { 5, 4, 2, 1, 3, 0 }, 1,
                           { std::nullopt, std::nullopt, At(v, 0, 0), At(v, 0, 100), At(v, 0, 200), At(v, 0, 300) },
                           { At(v, 0, 300), At(v, 0, 100), At(v, 0, 0), At(v, 0, 200), At(v, 0, -100), At(v, 0, -200) }, 2);
    }
    for (Kind k : { Kind::Staggered, Kind::Grid })
    for (bool v : { true, false }) {
        std::printf("    (%s, vertical %d)\n", Name(k), v);
        // testLookaheadPositionWithOnlyInBoundChanges
        LookaheadPositions(k, v, { 0, 1, 2, 3 }, { 3, 2, 1, 0 }, 1, { At(v, 0, 0), At(v, 0, 100), At(v, 0, 200), At(v, 0, 300) },
                           { At(v, 0, 300), At(v, 0, 200), At(v, 0, 100), At(v, 0, 0) });
        // testLookaheadPositionWithCustomStartingIndex: for items before the visible ones only
        // the main axis position is part of the contract.
        const int U = kUnspecified;
        LookaheadPositions(k, v, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 }, { 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 }, 2,
                           { std::nullopt, std::nullopt, At(v, 0, 0), At(v, 100, 0), At(v, 0, 100), At(v, 100, 100), At(v, 0, 200), At(v, 100, 200),
                             At(v, U, 300), At(v, U, 300) },
                           { At(v, 100, 300), At(v, 0, 300), At(v, 100, 200), At(v, 0, 200), At(v, 100, 100), At(v, 0, 100), At(v, 100, 0), At(v, 0, 0),
                             At(v, 0, -100), At(v, 100, -100) },
                           2, 200);
        // testLookaheadPositionWithTwoInBoundTwoOutBound
        LookaheadPositions(k, v, { 0, 1, 2, 3, 4, 5 }, { 5, 4, 2, 1, 3, 0 }, 1,
                           { std::nullopt, std::nullopt, At(v, 0, 0), At(v, 0, 100), At(v, 0, 200), At(v, 0, 300) },
                           { At(v, 0, 300), At(v, 0, 100), At(v, 0, 0), At(v, 0, 200), At(v, 0, -100), At(v, 0, -200) }, 2);
        // testLookaheadPositionWithFourInBoundFourOutBound
        LookaheadPositions(k, v, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 }, { 8, 9, 7, 6, 4, 5, 2, 1, 3, 0 }, 2,
                           { std::nullopt, std::nullopt, std::nullopt, std::nullopt, At(v, 0, 0), At(v, 100, 0), At(v, 0, 100), At(v, 100, 100),
                             At(v, 0, 200), At(v, 100, 200) },
                           { At(v, 100, 200), At(v, 100, 100), At(v, 0, 100), At(v, 0, 200), At(v, 0, 0), At(v, 100, 0), At(v, U, -100), At(v, U, -100),
                             At(v, U, -200), At(v, U, -200) },
                           4, 200);
    }
}

// animContentSizeWithPlacementAnimator and animVisibilityWithPlacementAnimator.
TEST(LazyStaggeredGridLookaheadWithContentAnimations) {
    constexpr int itemSize = 100;
    for (bool vertical : { true, false }) {
        {   // animContentSizeWithPlacementAnimator
            Positions lookahead, approach;
            rt::State<bool> large{ false }, animateSizeChange{ false };
            LazyStaggeredGridState state;
            Fixture f;
            f.Content([&] {
                foundation::LookaheadScope([&](ui::LookaheadScope& scope) {
                    const Modifier m = vertical ? RequiredWidth({}, Dp(200)) : RequiredHeight({}, Dp(200));
                    auto content = [&](LazyStaggeredGridScope& s) {
                        for (int item = 0; item < 8; ++item) {
                            s.Item([&, item] {
                                LazyItemAnimationSpecs specs;
                                specs.fadeIn = nullptr;
                                specs.fadeOut = nullptr;
                                specs.placement = anim::Tween(160, 0, anim::Linear());
                                Modifier im = Track(AnimateItem({}, specs), lookahead, approach, scope, item);
                                if (animateSizeChange.Get()) im = AnimateContentSize(im, anim::Tween(160));
                                const Dp size(large.Get() ? itemSize * 2.0f : float(itemSize));
                                Box(RequiredSize(im, size, size));
                            }, rt::Key(item));
                        }
                    };
                    if (vertical) LazyVerticalStaggeredGrid(m, GridCells::Fixed(2), state, content);
                    else LazyHorizontalStaggeredGrid(m, GridCells::Fixed(2), state, content);
                });
            });
            f.Pump();
            for (int i = 0; i < 8; ++i) {
                const IntOffset want = vertical ? IntOffset{ i % 2 * 100, i / 2 * itemSize } : IntOffset{ i / 2 * itemSize, i % 2 * 100 };
                CHECK(OffsetEquals(want, Get(lookahead, i), "lookahead", i));
                CHECK(OffsetEquals(want, Get(approach, i), "approach", i));
            }
            large.Set(true);
            f.Pump();
            f.Frames(1);   // upstream advances twice: its paused clock spends one frame recomposing
            for (int frame = 0; frame < 20; ++frame) {
                const float fraction = std::min(float(frame * 16) / 160.0f, 1.0f);
                for (int i = 0; i < 8; ++i) {
                    CHECK(SameMain(MainOf(vertical, lookahead, i), std::optional{ i / 2 * itemSize * 2 }, "lookahead", i));
                    CHECK(SameMain(MainOf(vertical, approach, i), std::optional{ int(std::lround(float(i / 2 * itemSize) * (1 + fraction))) }, "approach", i));
                }
                f.Frames(1);
            }
            animateSizeChange.Set(true);
            large.Set(false);
            f.Pump();
            f.Frames(1);   // upstream advances twice: its paused clock spends one frame recomposing
            for (int frame = 0; frame < 20; ++frame) {
                const float fraction = std::min(float(frame * 16) / 160.0f, 1.0f);
                for (int i = 0; i < 4; ++i) {
                    // The targets are not affected by animateContentSize.
                    CHECK(SameMain(MainOf(vertical, lookahead, i), std::optional{ i / 2 * itemSize }, "lookahead", i));
                    CHECK(SameMain(MainOf(vertical, approach, i), std::optional{ int(std::lround(float(i / 2) * (2 - fraction) * itemSize)) }, "approach", i));
                }
                f.Frames(1);
            }
        }
        {   // animVisibilityWithPlacementAnimator
            Positions lookahead, approach;
            rt::State<bool> visible{ false };
            LazyStaggeredGridState state;
            Fixture f;
            f.Content([&] {
                foundation::LookaheadScope([&](ui::LookaheadScope& scope) {
                    auto content = [&](LazyStaggeredGridScope& s) {
                        for (int item = 0; item < 4; ++item) {
                            s.Item([&, item] {
                                LazyItemAnimationSpecs specs;
                                specs.fadeIn = nullptr;
                                specs.fadeOut = nullptr;
                                specs.placement = anim::Tween(160, 0, anim::Linear());
                                const Modifier im = Track(AnimateItem({}, specs), lookahead, approach, scope, item);
                                auto body = [&] {
                                    Box(RequiredSize({}, Dp(itemSize), Dp(itemSize)));
                                    AnimatedVisibility(visible.Get(), Modifier{}, [] { Box(RequiredSize({}, Dp(itemSize), Dp(itemSize))); });
                                };
                                if (vertical) Column(im, body);
                                else Row(im, body);
                            }, rt::Key(item));
                        }
                    };
                    if (vertical) LazyVerticalStaggeredGrid({}, GridCells::Fixed(1), state, content);
                    else LazyHorizontalStaggeredGrid({}, GridCells::Fixed(1), state, content);
                });
            });
            f.Pump();
            for (int i = 0; i < 4; ++i) {
                CHECK(SameMain(MainOf(vertical, lookahead, i), std::optional{ i * itemSize }, "lookahead", i));
                CHECK(SameMain(MainOf(vertical, approach, i), std::optional{ i * itemSize }, "approach", i));
            }
            visible.Set(true);
            f.Pump();
            f.Frames(1);   // upstream advances twice: its paused clock spends one frame recomposing
            for (int frame = 0; frame < 20; ++frame) {
                const float fraction = std::min(float(frame * 16) / 160.0f, 1.0f);
                for (int i = 0; i < 4; ++i) {
                    CHECK(SameMain(MainOf(vertical, lookahead, i), std::optional{ i * itemSize * 2 }, "lookahead", i));
                    CHECK(SameMain(MainOf(vertical, approach, i), std::optional{ int(std::lround(float(i * itemSize) * (1 + fraction))) }, "approach", i));
                }
                f.Frames(1);
            }
        }
    }
}

namespace {
    // A lazy layout whose lookahead and approach constraints differ: lists 4 items, grids 8 in
    // 2 lanes, each 100 px square, recording both passes' positions.
    // What the composition writes into outlives it: bases are destroyed after Fixture.
    struct ResizingData {
        Kind kind;
        bool vertical;
        int lanes, count;
        Positions lookahead, approach;
        rt::State<int> lookaheadSize, approachSize;
        std::unique_ptr<LazyStateBase> state;
    };
    struct Resizing : ResizingData, Fixture {
        Resizing(Kind k, bool v, int la, int ap)
            : ResizingData{ k, v, k == Kind::List ? 1 : 2, k == Kind::List ? 4 : 8, {}, {}, rt::State<int>(la), rt::State<int>(ap), StateOf(k) } {
            Content([this] {
                foundation::LookaheadScope([this](ui::LookaheadScope& scope) {
                    const Modifier m = LayoutMod({}, [this](MeasureScope& s, Measurable& inner, const Constraints&) {
                        const int size = s.IsLookingAhead() ? lookaheadSize.Get() : approachSize.Get();
                        Placeable& p = inner.Measure(Constraints::Fixed(size, size));
                        return s.Layout(p.Width(), p.Height(), [&p](PlacementScope& place) { place.Place(p, 0, 0); });
                    });
                    std::vector<int> items(static_cast<std::size_t>(count));
                    for (int i = 0; i < count; ++i) items[std::size_t(i)] = i;
                    LazyOf(kind, vertical, m, lanes, items, [this, &scope](int item) {
                        Box(Track(RequiredSize({}, Dp(100), Dp(100)), lookahead, approach, scope, item));
                    }, *state);
                });
            });
            Pump();
        }
        std::optional<int> Line(int i) const { return i / lanes * 100; }
        // Items on the lines a viewport of `size` px shows.
        int PlacedIn(int size) const { return std::min(count, lanes * ((size + 99) / 100)); }
    };
}

TEST(LazyLookaheadResizesOnlyDuringApproach) {
    constexpr int itemSize = 100;
    for (Kind k : { Kind::List, Kind::Grid, Kind::Staggered })
    for (bool v : { true, false }) {
        std::printf("    (%s, vertical %d)\n", Name(k), v);
        // resizeLazyList / resizeLazyGridOnlyDuringApproach / resizeLazyStaggeredGridOnlyDuringApproach
        Resizing r(k, v, 4 * itemSize, itemSize * 2);
        for (int i = 0; i < r.count; ++i) {
            CHECK(SameMain(MainOf(v, r.lookahead, i), r.Line(i), "lookahead", i));
            CHECK(SameMain(MainOf(v, r.approach, i), i < r.PlacedIn(200) ? r.Line(i) : std::nullopt, "approach", i));
        }
        for (const float size : { 2.9f, 3.4f, 2.7f, 1.2f }) {   // growing, then shrinking
            r.approachSize.Set(int(size * itemSize));
            r.approach.clear();
            r.Pump();
            for (int i = 0; i < r.count; ++i) {
                CHECK(SameMain(MainOf(v, r.lookahead, i), r.Line(i), "lookahead", i));
                CHECK(SameMain(MainOf(v, r.approach, i), i < r.PlacedIn(int(size * itemSize)) ? r.Line(i) : std::nullopt, "approach", i));
            }
        }
    }
    for (Kind k : { Kind::List, Kind::Grid, Kind::Staggered })
    for (bool v : { true, false }) {
        std::printf("    (%s, vertical %d)\n", Name(k), v);
        // lookaheadSizeSmallerThanPostLookahead: staggered items past the lookahead viewport
        // only promise a position at or after their line.
        Resizing r(k, v, itemSize * 2, itemSize * 4);
        auto lookaheadOk = [&](int i) {
            const auto at = MainOf(v, r.lookahead, i);
            const bool ok = k == Kind::Staggered && i >= 4 ? at && *at >= *r.Line(i) : at == r.Line(i);
            if (!ok) std::printf("    lookahead %d: %s, want %d\n", i, at ? std::to_string(*at).c_str() : "null", *r.Line(i));
            return ok;
        };
        for (int i = 0; i < r.count; ++i) {
            CHECK(lookaheadOk(i));
            CHECK(SameMain(MainOf(v, r.approach, i), r.Line(i), "approach", i));
        }
        for (const float size : { 2.9f, 2.0f, 2.7f, 1.2f }) {
            r.approachSize.Set(int(size * itemSize));
            r.approach.clear();
            r.Pump();
            for (int i = 0; i < r.count; ++i) {
                CHECK(lookaheadOk(i));
                CHECK(SameMain(MainOf(v, r.approach, i), i < r.PlacedIn(int(size * itemSize)) ? r.Line(i) : std::nullopt, "approach", i));
            }
        }
    }
}

namespace {
    // Items 30 px square in a 300 px layout (lists 12 items, grids 24 in 2 lanes); `special`
    // measures lookaheadSize in the lookahead pass and approachSize in the approach.
    struct ComposedData {
        Kind kind;
        bool vertical;
        int count;
        std::map<int, LayoutNode*> nodes;
        rt::State<int> lookaheadSize{ 30 }, approachSize{ 30 };
        std::unique_ptr<LazyStateBase> state;
    };
    struct Composed : ComposedData, Fixture {
        Composed(Kind k, bool v, int special) : ComposedData{ k, v, k == Kind::List ? 12 : 24, {}, rt::State<int>(30), rt::State<int>(30), StateOf(k) } {
            Content([this, special] {
                foundation::LookaheadScope([this, special](ui::LookaheadScope&) {
                    std::vector<int> items(static_cast<std::size_t>(count));
                    for (int i = 0; i < count; ++i) items[std::size_t(i)] = i;
                    LazyOf(kind, vertical, RequiredSize({}, Dp(300), Dp(300)), 2, items, [this, special](int item) {
                        Modifier m = Tag({}, nodes, item);
                        if (item == special) {
                            m = LayoutMod(m, [this](MeasureScope& s, Measurable& inner, const Constraints& c) {
                                Placeable& p = inner.Measure(c);
                                const int size = s.IsLookingAhead() ? lookaheadSize.Get() : approachSize.Get();
                                return s.Layout(size, size, [&p](PlacementScope& place) { place.Place(p, 0, 0); });
                            });
                        } else {
                            m = SizeMod(m, Dp(30), Dp(30));
                        }
                        Box(m);
                    }, *state);
                });
            });
            Pump();
        }
        bool Placed(int i) const { return nodes.count(i) && nodes.at(i)->IsPlaced(); }
        bool Exists(int i) const { return nodes.count(i) > 0; }
    };
}

TEST(LazyLookaheadComposesWhatTheApproachNeeds) {
    for (Kind k : { Kind::List, Kind::Grid, Kind::Staggered })
    for (bool v : { true, false }) {
        std::printf("    (%s, vertical %d)\n", Name(k), v);
        const int filled = k == Kind::List ? 10 : 20;   // 30 px items filling 300 px
        {   // approachItemsComposed / postLookaheadItemsComposed: lookahead needs only the
            // first line, the approach the whole viewport.
            Composed c(k, v, 0);
            c.lookaheadSize.Set(300);
            c.approachSize.Set(30);
            c.Pump();
            for (int i = 0; i < c.count; ++i) CHECK(i < filled ? c.Placed(i) : !c.Exists(i));
        }
        {   // approachItemsComposedBasedOnScrollDelta / postLookaheadItemsComposedBasedOnScrollDelta
            const int special = k == Kind::List ? 2 : 4;
            Composed c(k, v, special);
            for (int i = 0; i < c.count; ++i) CHECK(i < filled ? c.Placed(i) : !c.Exists(i));
            c.lookaheadSize.Set(300);
            c.state->ScrollBy(60);
            c.Pump();
            for (int i = 0; i < c.count; ++i) CHECK_EQ(c.Placed(i), i >= special);
            c.approachSize.Set(300);
            c.Pump();
            for (int i = 0; i < c.count; ++i) {
                // Lists show the 300 px item alone, grids its line (4 and 5), staggered grids
                // the item in one lane and ten 30 px items in the other.
                const bool want = k == Kind::List ? i == 2 : k == Kind::Grid ? i == 4 || i == 5 : i >= 4 && i <= 14;
                if (c.Placed(i) != want) std::printf("    item %d placed %d, want %d\n", i, c.Placed(i), want);
                CHECK_EQ(c.Placed(i), want);
            }
        }
    }
}

TEST(LazyStaggeredGridDisposesItemsNeitherPassNeeds) {
    // testDisposeHappensAfterNoLongerNeededByEitherPass
    std::vector<bool> disposed(20, false);
    rt::State<int> lookaheadHeight{ 1000 }, approachHeight{ 1000 };
    LazyStaggeredGridState state;
    Fixture f;
    f.window = { 2000, 2000 };
    f.Content([&] {
        foundation::LookaheadScope([&](ui::LookaheadScope&) {
            const Modifier m = LayoutMod({}, [&](MeasureScope& s, Measurable& inner, const Constraints&) {
                const Constraints c = Constraints::Fixed(400, s.IsLookingAhead() ? lookaheadHeight.Get() : approachHeight.Get());
                Placeable& p = inner.Measure(c);
                return s.Layout(p.Width(), lookaheadHeight.Get(), [&p](PlacementScope& place) { place.Place(p, 0, 0); });
            });
            LazyVerticalStaggeredGrid(m, GridCells::Fixed(2), state, [&](LazyStaggeredGridScope& s) {
                s.Items(20, [&](int item) {
                    Box(FillMaxWidth(Height({}, Dp(100))));
                    rt::Composition::Current()->DisposableEffect(rt::Keys(0), [&disposed, item] {
                        return kiln::Function<void()>([&disposed, item] { disposed[std::size_t(item)] = true; });
                    });
                });
            });
        });
    });
    f.Pump();
    for (int i = 0; i < 20; ++i) CHECK(!disposed[std::size_t(i)]);
    approachHeight.Set(400);
    f.Pump();
    lookaheadHeight.Set(400);
    f.Pump();
    for (int i = 0; i < 20; ++i) CHECK_EQ(bool(disposed[std::size_t(i)]), i >= 8);
    lookaheadHeight.Set(300);
    f.Pump();
    for (int i = 0; i < 8; ++i) CHECK(!disposed[std::size_t(i)]);
}

TEST(LazyLookaheadSmallScroll) {
    // testSmallScrollWithLookaheadScope: 10 px items in a 15 px single-lane layout, scrolled 2 px.
    for (Kind k : { Kind::List, Kind::Grid, Kind::Staggered })
    for (bool vertical : { true, false }) {
        std::map<int, LayoutNode*> nodes;
        const auto state = StateOf(k);
        Fixture f;
        f.Content([&] {
            foundation::LookaheadScope([&](ui::LookaheadScope&) {
                std::vector<int> items(20);
                for (int i = 0; i < 20; ++i) items[std::size_t(i)] = i;
                LazyOf(k, vertical, vertical ? Height({}, Dp(15)) : Width({}, Dp(15)), 1, items,
                       [&](int i) { Box(Tag(SizeMod({}, Dp(10), Dp(10)), nodes, i)); }, *state);
            });
        });
        f.Pump();
        state->ScrollBy(2);
        f.Pump();
        CHECK(nodes.count(0) && nodes.count(1));
        if (!nodes.count(0) || !nodes.count(1)) continue;
        CHECK_EQ(Main(vertical, nodes.at(0)->PositionInRoot()), -2.0f);
        CHECK_EQ(Main(vertical, nodes.at(1)->PositionInRoot()), 8.0f);
    }
}

TEST(LazyListSmallScrollWithADifferentLookaheadSize) {
    // testSmallScrollWithLookaheadScope_lookaheadSizeIsDifferent: items 10 px in lookahead, 5 px
    // in the approach, in a 12 px list scrolled 7 px. Users see the approach sizes; item 0 is
    // out of view but, partly visible in lookahead, stays composed.
    for (bool vertical : { true, false }) {
        std::map<int, LayoutNode*> nodes;
        LazyListState state;
        Fixture f;
        f.Content([&] {
            foundation::LookaheadScope([&](ui::LookaheadScope&) {
                std::vector<int> items(20);
                for (int i = 0; i < 20; ++i) items[std::size_t(i)] = i;
                LazyOf(Kind::List, vertical, vertical ? Height({}, Dp(12)) : Width({}, Dp(12)), 1, items, [&](int i) {
                    Box(Tag(LayoutMod({}, [](MeasureScope& s, Measurable& inner, const Constraints&) {
                        const int size = s.IsLookingAhead() ? 10 : 5;
                        Placeable& p = inner.Measure(Constraints::Fixed(size, size));
                        return s.Layout(p.Width(), p.Height(), [&p](PlacementScope& place) { place.Place(p, 0, 0); });
                    }), nodes, i));
                }, state);
            });
        });
        f.Pump();
        CHECK(nodes.count(0) && nodes.count(1));
        if (!nodes.count(0) || !nodes.count(1)) continue;
        CHECK_EQ(Main(vertical, nodes.at(0)->PositionInRoot()), 0.0f);
        CHECK_EQ(Main(vertical, nodes.at(1)->PositionInRoot()), 5.0f);
        state.ScrollBy(7);
        f.Pump();
        CHECK(!nodes.count(0) || !nodes.at(0)->IsPlaced() || Main(vertical, nodes.at(0)->PositionInRoot()) + 5 <= 0);
        CHECK(nodes.count(1) && nodes.count(2));
        if (!nodes.count(1) || !nodes.count(2)) continue;
        CHECK_EQ(Main(vertical, nodes.at(1)->PositionInRoot()), -2.0f);
        CHECK_EQ(Main(vertical, nodes.at(2)->PositionInRoot()), 3.0f);
    }
}

TEST(LazyLookaheadReordering) {
    // reorderingInLookahead: 500 animated items in a two-item viewport, shuffled 20 times, a
    // frame each; nothing may crash or lose an item.
    for (Kind k : { Kind::List, Kind::Grid, Kind::Staggered })
    for (bool vertical : { true, false }) {
        std::vector<int> start(500);
        for (int i = 0; i < 500; ++i) start[std::size_t(i)] = i;
        rt::State<std::vector<int>> items{ start };
        std::map<int, LayoutNode*> nodes;
        const auto state = StateOf(k);
        Fixture f;
        f.Content([&] {
            foundation::LookaheadScope([&](ui::LookaheadScope&) {
                LazyOf(k, vertical, vertical ? Height({}, Dp(100)) : Width({}, Dp(100)), 1, items.Get(), [&](int i) {
                    const Modifier m = AnimateItem({});
                    Box(Tag(vertical ? Height(m, Dp(50)) : Width(m, Dp(50)), nodes, i), Alignment::TopStart(), false, [] { Box(SizeMod({}, Dp(10), Dp(10))); });
                }, *state);
            });
        });
        f.Pump();
        std::mt19937 random(42);
        for (int round = 0; round < 20; ++round) {
            auto next = items.Peek();
            std::shuffle(next.begin(), next.end(), random);
            items.Set(next);
            f.Frames(1);
        }
        f.Frames(30);
        // Upstream checks only that nothing crashes. Once settled, the first visible item (kept
        // by key through each shuffle) and the next one fill the viewport.
        const auto& last = items.Peek();
        const int first = state->FirstVisibleItemIndex(), offset = state->FirstVisibleItemScrollOffset();
        CHECK(first + 1 < int(last.size()));
        const int a = last[std::size_t(first)], b = last[std::size_t(first + 1)];
        CHECK(nodes.count(a) && nodes.count(b));
        if (nodes.count(a) && nodes.count(b)) {
            CHECK_EQ(Main(vertical, nodes.at(a)->PositionInRoot()), float(-offset));
            CHECK_EQ(Main(vertical, nodes.at(b)->PositionInRoot()), float(50 - offset));
        }
    }
}

TEST(LazyListLookaheadPlacementTargetMatchesNoLookahead) {
    // testLookaheadItemPlacementAnimatorTarget: item 1 grows while the container briefly
    // widens; the animated item's positions match the same list outside any LookaheadScope.
    for (bool vertical : { true, false }) {
        std::vector<IntOffset> offsets[2];
        rt::State<int> mutableSize{ 80 };
        rt::State<IntSize> containerSize{ IntSize{ 200, 200 } };
        LazyListState states[2];
        Fixture f[2];   // destroyed first: the compositions write into what's above
        for (int group = 0; group < 2; ++group) {
            f[group].Content([&, group] {
                auto list = [&, group] {
                    const IntSize size = containerSize.Get();
                    LazyListOptions o;   // upstream's beyondBoundsItemCount = 1 is internal API, left out of both groups
                    auto content = [&, group](LazyListScope& s) {
                        s.Item([] { Box(RequiredSize({}, Dp(40), Dp(40))); });
                        s.Item([&] { Box(RequiredSize({}, Dp(float(mutableSize.Get())), Dp(float(mutableSize.Get())))); });
                        s.Item([] { Box(RequiredSize({}, Dp(40), Dp(40))); });
                        s.Item([&, group] {
                            LazyItemAnimationSpecs specs;
                            specs.fadeIn = nullptr;
                            specs.fadeOut = nullptr;
                            specs.placement = anim::Tween(160, 0, anim::Linear());
                            const Modifier m = LayoutMod(AnimateItem({}, specs), [&, group](MeasureScope& s, Measurable& inner, const Constraints& c) {
                                Placeable& p = inner.Measure(c);
                                return s.Layout(p.Width(), p.Height(), [&p, &offsets, group](PlacementScope& place) {
                                    if (!place.IsLookingAhead() && place.Coordinates()) offsets[group].push_back(Round(place.Coordinates()->PositionInRoot()));
                                    place.Place(p, 0, 0);
                                });
                            });
                            Box(RequiredSize(m, Dp(80), Dp(80)));
                        });
                        s.Item([] { Box(RequiredSize({}, Dp(1), Dp(1))); });
                    };
                    const Modifier m = RequiredSize({}, Dp(float(size.width)), Dp(float(size.height)));
                    if (vertical) LazyColumn(m, states[group], content, o);
                    else LazyRow(m, states[group], content, o);
                };
                Box({}, Alignment::TopStart(), false, [&, group, list] {
                    if (group == 0) foundation::LookaheadScope([&](ui::LookaheadScope&) { list(); });
                    else list();
                });
            });
        }
        std::int64_t frameNs = 0;
        auto pump = [&] { for (auto& x : f) x.Pump(); };
        auto frames = [&](int n) {
            for (int i = 0; i < n; ++i) { frameNs += 16'000'000; rt::Dispatcher::Main().RunFrame(frameNs); pump(); }
        };
        pump();
        frames(30);
        containerSize.Set(vertical ? IntSize{ 300, 200 } : IntSize{ 200, 300 });
        mutableSize.Set(160);
        pump();
        frames(30);
        containerSize.Set(IntSize{ 200, 200 });
        pump();
        frames(30);
        CHECK_EQ(offsets[0].size(), offsets[1].size());
        CHECK(offsets[0] == offsets[1]);
        if (offsets[0] != offsets[1]) {
            for (std::size_t i = 0; i < std::max(offsets[0].size(), offsets[1].size()); ++i) {
                auto at = [&](int g) { return i < offsets[g].size() ? offsets[g][i] : IntOffset{ -1, -1 }; };
                std::printf("    %zu: lookahead (%d, %d), control (%d, %d)\n", i, at(0).x, at(0).y, at(1).x, at(1).y);
            }
        }
    }
}

TEST(LazyListLookaheadRetainsWhatTheMainPassRetains) {
    for (bool vertical : { true, false }) {
        {   // testRetainedItemsInLookahead: items grow (animateContentSize); the composed items
            // match a list outside any LookaheadScope (whose items grow 25 dp instead of 20).
            rt::State<bool> expanded{ false };
            std::vector<int> composed[2];
            LazyListState states[2];
            Fixture f[2];   // destroyed first
            for (int group = 0; group < 2; ++group) {
                f[group].Content([&, group] {
                    auto list = [&, group] {
                        auto content = [&, group](LazyListScope& s) {
                            s.Items(10, [&, group](int item) {
                                Box(AnimateContentSize({}), Alignment::TopStart(), false, [&, group, item] {
                                    Box(SizeMod({}, Dp(10), Dp(10)));
                                    if (expanded.Get()) Box(SizeMod({}, Dp(group == 0 ? 20.0f : 25.0f), Dp(group == 0 ? 20.0f : 25.0f)));
                                    rt::Composition::Current()->DisposableEffect(rt::Keys(0), [&composed, group, item] {
                                        composed[group].push_back(item);
                                        return kiln::Function<void()>([&composed, group, item] { std::erase(composed[group], item); });
                                    });
                                });
                            });
                        };
                        const Modifier m = SizeMod({}, Dp(40), Dp(40));
                        if (vertical) LazyColumn(m, states[group], content);
                        else LazyRow(m, states[group], content);
                    };
                    if (group == 0) foundation::LookaheadScope([&, list](ui::LookaheadScope&) { list(); });
                    else list();
                });
            }
            std::int64_t frameNs = 0;
            auto settle = [&] {
                for (int i = 0; i < 40; ++i) {
                    frameNs += 16'000'000;
                    rt::Dispatcher::Main().RunFrame(frameNs);
                    for (auto& x : f) x.Pump();
                }
            };
            for (auto& x : f) x.Pump();
            settle();
            CHECK(composed[0] == composed[1]);
            expanded.Set(true);
            settle();
            CHECK(composed[0] == composed[1]);
            CHECK_EQ(composed[0].size(), std::size_t(2));
        }
        {   // testRetainedItemsDuringScrolling: as many items stay composed while jumping back
            // through 50 items as without lookahead.
            std::set<int> composed[2];
            LazyListState states[2]{ LazyListState(40), LazyListState(40) };
            Fixture f[2];   // destroyed first
            for (int group = 0; group < 2; ++group) {
                f[group].Content([&, group] {
                    auto list = [&, group] {
                        auto content = [&, group](LazyListScope& s) {
                            s.Items(50, [&, group](int item) {
                                Box(SizeMod({}, Dp(10), Dp(10)));
                                rt::Composition::Current()->DisposableEffect(rt::Keys(item), [&composed, group, item] {
                                    composed[group].insert(item);
                                    return kiln::Function<void()>([&composed, group, item] { composed[group].erase(item); });
                                });
                            });
                        };
                        const Modifier m = SizeMod({}, Dp(40), Dp(40));
                        if (vertical) LazyColumn(m, states[group], content);
                        else LazyRow(m, states[group], content);
                    };
                    if (group == 0) foundation::LookaheadScope([&, list](ui::LookaheadScope&) { list(); });
                    else list();
                });
            }
            for (auto& x : f) x.Pump();
            CHECK_EQ(composed[0].size(), composed[1].size());
            for (int step = 0; step < 10; ++step) {
                const int index = 40 - step * 2;
                for (auto& st : states) st.ScrollToItem(index);
                for (auto& x : f) x.Pump();
                CHECK_EQ(composed[0].size(), composed[1].size());
            }
        }
    }
}

TEST(LazyStaggeredGridLookaheadWithoutOverscroll) {
    // testNoOverScrollWhenSpecified: with no overscroll effect, scrolling and flinging past
    // either end in a LookaheadScope never places item 0 below the top or item 29 above 400.
    LazyStaggeredGridState state;
    std::map<int, LayoutNode*> nodes;
    Fixture f;   // destroyed first
    f.window = { 400, 500 };
    f.Content([&] {
        rt::Composition::Current()->Provide(LocalOverscrollFactory, std::shared_ptr<const OverscrollFactory>{}, [&] {
            foundation::LookaheadScope([&](ui::LookaheadScope&) {
                LazyVerticalStaggeredGrid(RequiredHeight(FillMaxWidth({}), Dp(500)), GridCells::Fixed(2), state, [&](LazyStaggeredGridScope& s) {
                    s.Items(30, [&](int item) {
                        Box(Tag(AnimateItem(Height({}, Dp(100))), nodes, item));
                    });
                });
            });
        });
    });
    f.Pump();
    int violations = 0;
    auto check = [&] {
        if (nodes.count(0) && nodes.at(0)->IsPlaced() && nodes.at(0)->PositionInRoot().y > 0) ++violations;
        if (nodes.count(29) && nodes.at(29)->IsPlaced() && nodes.at(29)->PositionInRoot().y < 400) ++violations;
    };
    std::int64_t t = 0;
    auto swipe = [&](float fromY, float toY) {   // swipeUp / swipeDown(durationMillis = 50)
        auto touch = [&](PointerEventType type, float y, bool down) {
            RawPointerEvent e;
            e.type = type;
            e.uptimeMillis = t;
            e.pointers.push_back({ 1, { 200, y }, down, PointerType::Touch, {} });
            f.owner.ProcessPointer(e);
            rt::Dispatcher::Main().RunPending();
            f.Pump();
            check();
        };
        touch(PointerEventType::Press, fromY, true);
        for (int i = 1; i <= 5; ++i) { t += 10; touch(PointerEventType::Move, fromY + (toY - fromY) * float(i) / 5, true); }
        touch(PointerEventType::Release, toY, false);
        for (int i = 0; i < 120; ++i) { f.Frames(1); check(); }
    };
    for (int i = 0; i < 20; ++i) { state.ScrollBy(200); f.Pump(); check(); }
    CHECK_EQ(state.FirstVisibleItemIndex(), 20);
    state.ScrollToItem(14);
    f.Pump();
    swipe(450, 50);
    for (int i = 0; i < 20; ++i) { state.ScrollBy(-200); f.Pump(); check(); }
    CHECK_EQ(state.FirstVisibleItemIndex(), 0);
    state.ScrollToItem(7);
    f.Pump();
    swipe(50, 450);
    CHECK_EQ(violations, 0);
}
