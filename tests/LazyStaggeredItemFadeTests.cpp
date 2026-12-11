// LazyStaggeredGridItemAppearanceAnimationTest and LazyStaggeredGridItemDisappearanceAnimationTest
// (compose/foundation lazy-tests): 64 ms linear fades (4 frames). Upstream reads the pixels;
// here the item's fade as drawn, and node positions. Items are 10 px along both axes.
#include "Check.h"
#include <kiln/Function.h>

#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Lazy.h"
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <set>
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

    constexpr float kItem = 10;
    anim::SpecPtr Linear(int ms = 64) { return anim::Tween(ms, 0, anim::Linear()); }
    bool Near(float a, float b) { return std::abs(a - b) < 0.02f; }

    struct Fades {
        std::map<int, LayoutNode*> nodes;
        std::map<int, kiln::Function<float()>> fades;
        Owner owner;
        std::int64_t frameNs = 0;
        std::unique_ptr<LazyStaggeredGridState> state;   // outlives the composition
        rt::State<std::vector<int>> data{ std::vector<int>{} };
        bool vertical = true, reverse = false;
        int lanes = 1;
        std::optional<float> mainSize = kItem * 2;   // null: wraps
        float crossSize = kItem;
        float afterPadding = 0;                       // bottom (end) padding
        anim::SpecPtr fadeIn, fadeOut;                // defaults per test
        std::set<int> noFadeIn, noFadeOut;
        rt::Composition composition{ owner.Root(), rt::Dispatcher::Main() };

        Fades(bool vertical_ = true) : vertical(vertical_) { owner.SetDensity({ 1, 1 }); }
        void Pump() { rt::Composition::RecomposeAll(); owner.MeasureAndLayout({ 400, 400 }); }
        void Frames(int n) { for (int i = 0; i < n; ++i) { frameNs += 16'000'000; rt::Dispatcher::Main().RunFrame(frameNs); Pump(); } }
        void Start(std::vector<int> d, int startIndex = 0) {
            data.Set(std::move(d));
            state = std::make_unique<LazyStaggeredGridState>(startIndex);
            composition.SetContent([this] {
                const std::vector<int> d = data.Get();
                Box({}, Alignment::TopStart(), false, [this, d] {
                    LazyStaggeredGridOptions o;
                    o.reverseLayout = reverse;
                    o.contentPadding = vertical ? PaddingValues{ Dp(0), Dp(0), Dp(0), Dp(afterPadding) }
                                                : PaddingValues{ Dp(0), Dp(0), Dp(afterPadding), Dp(0) };
                    const Dp cross(crossSize);
                    Modifier m;
                    if (mainSize) m = vertical ? SizeIn({}, cross, Dp(*mainSize), cross, Dp(*mainSize), false)
                                               : SizeIn({}, Dp(*mainSize), cross, Dp(*mainSize), cross, false);
                    else m = vertical ? Width({}, cross) : Height({}, cross);
                    m = Tag(m, nodes, -1);
                    auto content = [this, d](LazyStaggeredGridScope& s) {
                        for (const int id : d)
                            s.Item([this, id] {
                                fades[id] = LazyItemFadeReader();
                                LazyItemAnimationSpecs specs;
                                specs.fadeIn = noFadeIn.count(id) ? nullptr : fadeIn;
                                specs.placement = nullptr;
                                specs.fadeOut = noFadeOut.count(id) ? nullptr : fadeOut;
                                Box(Tag(SizeIn(AnimateItem(Modifier{}, specs), Dp(kItem), Dp(kItem), Dp(kItem), Dp(kItem), false), nodes, id));
                            }, rt::Key(id + 1000));
                    };
                    if (vertical) LazyVerticalStaggeredGrid(m, GridCells::Fixed(lanes), *state, content, o);
                    else LazyHorizontalStaggeredGrid(m, GridCells::Fixed(lanes), *state, content, o);
                });
            });
            Pump();
        }
        // onAnimationFrame: the change lands, then frames at 0, 16, ... 64 ms of the animation.
        void Change(std::vector<int> d) { data.Set(std::move(d)); Pump(); Frames(1); }
        float Fade(int id) { return nodes.count(id) && fades.count(id) && fades[id] ? fades[id]() : -1.0f; }
        Offset Rel(int id) const {
            const Offset a = nodes.at(id)->PositionInRoot(), c = nodes.at(-1)->PositionInRoot();
            return { a.x - c.x, a.y - c.y };
        }
        float Main(int id) const { return nodes.count(id) ? (vertical ? Rel(id).y : Rel(id).x) : -999.0f; }
        float Cross(int id) const { return nodes.count(id) ? (vertical ? Rel(id).x : Rel(id).y) : -999.0f; }
        int ContainerMain() const { const IntSize s = nodes.at(-1)->Size(); return vertical ? s.height : s.width; }
        bool Shown(int id) const { return nodes.count(id) && nodes.at(id)->IsPlaced(); }
    };
}

TEST(LazyStaggeredGridItemAppearanceAnimation) {
    for (bool vertical : { true, false }) {
        {   // oneItemAdded
            Fades f(vertical);
            f.fadeIn = Linear();
            f.mainSize = kItem;
            f.Start({});
            f.Change({ 0 });
            for (int i = 0; i <= 4; ++i) {
                CHECK(Near(f.Fade(0), float(i) / 4));
                if (i < 4) f.Frames(1);
            }
        }
        {   // noAnimationForInitialList
            Fades f(vertical);
            f.fadeIn = Linear();
            f.mainSize = kItem;
            f.Start({ 0 });
            CHECK_EQ(f.Fade(0), 1.0f);
        }
        {   // oneExistTwoAdded
            Fades f(vertical);
            f.fadeIn = Linear();
            f.mainSize = kItem * 3;
            f.Start({ 0 });
            f.Change({ 0, 1, 2 });
            for (int i = 0; i <= 4; ++i) {
                CHECK_EQ(f.Fade(0), 1.0f);
                CHECK(Near(f.Fade(1), float(i) / 4));
                CHECK(Near(f.Fade(2), float(i) / 4));
                CHECK_EQ(f.Main(1), kItem);
                CHECK_EQ(f.Main(2), kItem * 2);
                if (i < 4) f.Frames(1);
            }
        }
        {   // onlyItemWithSpecsIsAnimating
            Fades f(vertical);
            f.fadeIn = Linear();
            f.noFadeIn = { 0 };
            f.Start({});
            f.Change({ 0, 1 });
            for (int i = 0; i <= 4; ++i) {
                CHECK_EQ(f.Fade(0), 1.0f);
                CHECK(Near(f.Fade(1), float(i) / 4));
                if (i < 4) f.Frames(1);
            }
        }
        {   // itemAddedOutsideOfViewportIsNotAnimated
            Fades f(vertical);
            f.fadeIn = Linear();
            f.Start({ 0, 1, 2 });
            f.data.Set({ 0, 1, 3, 2 });   // 3 before 2, both beyond the end
            f.Pump();
            f.state->ScrollBy(kItem * 1.5f);
            f.Pump();
            f.Frames(1);
            for (int i = 0; i <= 4; ++i) {
                CHECK_EQ(f.Fade(3), 1.0f);
                CHECK_EQ(f.Main(1), -kItem / 2);
                CHECK_EQ(f.Main(3), kItem / 2);
                CHECK_EQ(f.Main(2), kItem * 3 / 2);
                if (i < 4) f.Frames(1);
            }
        }
        {   // animatedItemChangesTheContainerSize
            Fades f(vertical);
            f.fadeIn = Linear();
            f.mainSize.reset();
            f.Start({ 0 });
            CHECK_EQ(f.ContainerMain(), int(kItem));
            f.Change({ 0, 1 });
            for (int i = 0; i <= 4; ++i) {
                CHECK_EQ(f.ContainerMain(), int(kItem * 2));
                if (i < 4) f.Frames(1);
            }
        }
        {   // removeItemBeingAnimated: without a fade out it goes at once.
            Fades f(vertical);
            f.fadeIn = Linear();
            f.mainSize = kItem;
            f.Start({});
            f.Change({ 0 });
            f.Frames(2);
            CHECK(Near(f.Fade(0), 0.5f));
            f.Change({});
            CHECK(!f.Shown(0));
        }
        {   // scrollAwayFromAnimatedItem: scrolled out mid-fade, it comes back opaque.
            Fades f(vertical);
            f.fadeIn = Linear();
            f.Start({ 0, 2, 3, 4 });
            f.Change({ 0, 1, 2, 3, 4 });
            f.Frames(1);
            CHECK(Near(f.Fade(1), 0.25f));
            f.Frames(1);
            f.state->ScrollBy(kItem * 2);
            f.Pump();
            f.state->ScrollBy(kItem / 2);
            f.Pump();
            CHECK(!f.Shown(1));
            CHECK_EQ(f.Main(2), -kItem / 2);
            CHECK_EQ(f.Main(3), kItem / 2);
            f.Frames(1);
            f.state->ScrollBy(-kItem * 1.5f);
            f.Pump();
            CHECK_EQ(f.Main(1), 0.0f);
            CHECK_EQ(f.Fade(1), 1.0f);
            CHECK_EQ(f.Main(2), kItem);
        }
        {   // theWholeLineIsAdded
            Fades f(vertical);
            f.fadeIn = Linear();
            f.lanes = 2;
            f.crossSize = kItem * 2;
            f.Start({ 0, 1 });
            f.Change({ 0, 1, 2, 3 });
            for (int i = 0; i <= 4; ++i) {
                CHECK_EQ(f.Fade(0), 1.0f);
                CHECK_EQ(f.Fade(1), 1.0f);
                CHECK(Near(f.Fade(2), float(i) / 4));
                CHECK(Near(f.Fade(3), float(i) / 4));
                CHECK(f.Main(2) == kItem && f.Cross(2) == 0);
                CHECK(f.Main(3) == kItem && f.Cross(3) == kItem);
                if (i < 4) f.Frames(1);
            }
        }
        {   // snapToPosition_noAnimation
            Fades f(vertical);
            f.fadeIn = Linear();
            f.mainSize = kItem;
            std::vector<int> d;
            for (int i = 0; i < 200; ++i) d.push_back(i);
            f.Start(d);
            f.state->ScrollToItem(200);
            f.Pump();
            f.Frames(1);
            CHECK_EQ(f.Fade(199), 1.0f);
        }
    }
}

TEST(LazyStaggeredGridItemDisappearanceAnimation) {
    for (bool vertical : { true, false }) {
        {   // oneItemRemoved
            Fades f(vertical);
            f.fadeOut = Linear();
            f.mainSize = kItem;
            f.Start({ 0 });
            f.Change({});
            for (int i = 0; i < 4; ++i) {
                CHECK(Near(f.Fade(0), 1.0f - float(i) / 4));
                CHECK_EQ(f.Main(0), 0.0f);
                f.Frames(1);
            }
            f.Frames(1);
            CHECK(!f.Shown(0));
        }
        for (bool reverse : { false, true }) {
            // threeExistTwoRemoved / threeExistTwoRemoved_reverseLayout
            Fades f(vertical);
            f.fadeOut = Linear();
            f.reverse = reverse;
            f.mainSize = kItem * 3;
            f.Start({ 0, 1, 2 });
            f.Change({ 0 });
            for (int i = 0; i < 4; ++i) {
                CHECK_EQ(f.Fade(0), 1.0f);
                CHECK(Near(f.Fade(1), 1.0f - float(i) / 4));
                CHECK(Near(f.Fade(2), 1.0f - float(i) / 4));
                CHECK_EQ(f.Main(0), reverse ? kItem * 2 : 0.0f);
                CHECK_EQ(f.Main(1), kItem);
                CHECK_EQ(f.Main(2), reverse ? 0.0f : kItem * 2);
                f.Frames(1);
            }
        }
        {   // oneRemoved_reverseLayout_contentPadding: the end padding stays clear.
            Fades f(vertical);
            f.fadeOut = Linear();
            f.reverse = true;
            f.mainSize = kItem * 3;
            f.afterPadding = kItem;
            f.Start({ 0, 1 });
            f.Change({ 0 });
            for (int i = 0; i < 4; ++i) {
                CHECK(Near(f.Fade(1), 1.0f - float(i) / 4));
                CHECK_EQ(f.Main(1), 0.0f);
                CHECK_EQ(f.Main(0), kItem);
                f.Frames(1);
            }
        }
        {   // onlyItemWithSpecsIsAnimating
            Fades f(vertical);
            f.fadeOut = Linear();
            f.noFadeOut = { 0 };
            f.Start({ 0, 1 });
            f.Change({});
            for (int i = 0; i < 4; ++i) {
                CHECK(!f.Shown(0));
                CHECK(Near(f.Fade(1), 1.0f - float(i) / 4));
                CHECK_EQ(f.Main(1), kItem);
                f.Frames(1);
            }
        }
        {   // itemRemovedOutsideOfViewportIsNotAnimated
            Fades f(vertical);
            f.fadeOut = Linear();
            f.Start({ 0, 1, 2, 3 });
            f.data.Set({ 0, 1, 3 });
            f.Pump();
            f.state->ScrollBy(kItem / 2);
            f.Pump();
            f.Frames(1);
            for (int i = 0; i <= 4; ++i) {
                CHECK(!f.Shown(2));
                CHECK_EQ(f.Main(0), -kItem / 2);
                CHECK_EQ(f.Main(1), kItem / 2);
                CHECK_EQ(f.Main(3), kItem * 3 / 2);
                if (i < 4) f.Frames(1);
            }
        }
        for (bool reverse : { false, true }) {
            // itemsBeingRemovedAreAffectingTheContainerSizeForTheDurationOfAnimation (and reversed).
            Fades f(vertical);
            f.fadeOut = Linear();
            f.reverse = reverse;
            f.mainSize.reset();
            f.Start({ 0, 1 });
            CHECK_EQ(f.ContainerMain(), int(kItem * 2));
            CHECK_EQ(f.Main(1), reverse ? 0.0f : kItem);
            f.Change({ 0 });
            for (int i = 0; i <= 4; ++i) {
                const float fraction = float(i) / 4;
                CHECK_EQ(f.ContainerMain(), int(fraction < 1 ? kItem * 2 : kItem));
                if (fraction < 1) {
                    CHECK(Near(f.Fade(1), 1.0f - fraction));
                    CHECK_EQ(f.Main(0), reverse ? kItem : 0.0f);
                    CHECK_EQ(f.Main(1), reverse ? 0.0f : kItem);
                } else {
                    CHECK_EQ(f.Main(0), 0.0f);
                    CHECK(!f.Shown(1));
                }
                if (i < 4) f.Frames(1);
            }
        }
        {   // reAddItemBeingAnimated_withoutAppearanceAnimation: straight back to opaque.
            Fades f(vertical);
            f.fadeOut = Linear();
            f.mainSize = kItem;
            f.Start({ 0 });
            f.Change({});
            f.Frames(2);
            CHECK(Near(f.Fade(0), 0.5f));
            f.Change({ 0 });
            CHECK_EQ(f.Fade(0), 1.0f);
        }
        {   // reAddItemBeingAnimated_withAppearanceAnimation: fades back in from where it is.
            Fades f(vertical);
            f.fadeOut = Linear();
            f.mainSize = kItem;
            f.fadeIn = Linear(32);
            f.Start({ 0 });
            f.Change({});
            f.Frames(2);
            CHECK(Near(f.Fade(0), 0.5f));
            f.data.Set({ 0 });
            f.Pump();
            CHECK(Near(f.Fade(0), 0.5f));
            f.Frames(2);
            CHECK(Near(f.Fade(0), 0.75f));
            f.Frames(1);
            CHECK(Near(f.Fade(0), 1.0f));
        }
        {   // removeItemBeingAnimatedForAppearance: fades out from where the fade in got to.
            Fades f(vertical);
            f.fadeOut = Linear();
            f.mainSize = kItem;
            f.fadeIn = Linear();
            f.fadeOut = Linear(32);
            f.Start({});
            f.Change({ 0 });
            f.Frames(2);
            CHECK(Near(f.Fade(0), 0.5f));
            f.data.Set({});
            f.Pump();
            CHECK(Near(f.Fade(0), 0.5f));
            f.Frames(1);   // the fade out starts at the fade in's last frame (Animatable)
            CHECK(Near(f.Fade(0), 0.25f));
            f.Frames(1);   // fraction 1: alpha 1 - fraction = 0
            CHECK(!f.Shown(0) || Near(f.Fade(0), 0.0f));
            f.Frames(1);
            CHECK(!f.Shown(0));
        }
        {   // wholeLineRemoved
            Fades f(vertical);
            f.fadeOut = Linear();
            f.lanes = 2;
            f.mainSize = kItem;
            f.crossSize = kItem * 2;
            f.Start({ 0, 1 });
            f.Change({});
            for (int i = 0; i < 4; ++i) {
                CHECK(Near(f.Fade(0), 1.0f - float(i) / 4));
                CHECK(Near(f.Fade(1), 1.0f - float(i) / 4));
                CHECK(f.Main(0) == 0 && f.Cross(0) == 0);
                CHECK(f.Main(1) == 0 && f.Cross(1) == kItem);
                f.Frames(1);
            }
        }
    }
}
