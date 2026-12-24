// Placeable.placeWithLayer: a parent places a child inside a graphics layer; the layer moves
// what the child draws and where it is (bounds, hit testing), and placing it again without a
// layer removes it.
#include "Check.h"


#include "kiln/test/ComposeUiTest.h"

#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Gestures.h"
#include "kiln/foundation/Semantics.h"

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::test;
using ui::Modifier;

namespace {
    // Places its one child at (10, 0), in a layer while `layered` holds.
    void LayeredBox(rt::State<bool>& layered, kiln::Function<void()> content) {
        auto policy = std::make_shared<ui::LambdaMeasurePolicy>(
            [&layered](ui::MeasureScope& s, std::span<ui::Measurable* const> children, const ui::Constraints& c) {
                ui::Placeable& p = children[0]->Measure(ui::Constraints::Fixed(40, 20));
                const bool withLayer = layered.Get();
                return s.Layout(c.maxWidth, c.maxHeight, [&p, withLayer](ui::PlacementScope& place) {
                    if (!withLayer) {
                        place.Place(p, 10, 0);
                        return;
                    }
                    GraphicsLayerParams layer;
                    layer.translationX = 30;
                    layer.scaleX = 2;
                    layer.originX = 0;
                    layer.originY = 0;
                    place.PlaceWithLayer(p, 10, 0, PlacementLayer(layer));
                });
            });
        Layout(Modifier{}, policy, std::move(content));
    }
}

TEST(PlacementLayerTransformsTheChildAndGoesWhenPlacedWithoutIt) {
    ComposeUiTest t;
    rt::State<bool> layered{ true };
    t.SetContent([&] { LayeredBox(layered, [] { Box(TestTag(Modifier{}, "child")); }); });
    ui::Rect b = t.OnNodeWithTag("child").GetBoundsInRoot();
    CHECK_EQ(b.left, 40.0f);              // placed at 10, translated by 30
    CHECK_EQ(b.right - b.left, 80.0f);    // 40 wide, scaled by 2 about its left edge
    CHECK_EQ(b.bottom - b.top, 20.0f);
    layered.Set(false);
    t.WaitForIdle();
    b = t.OnNodeWithTag("child").GetBoundsInRoot();
    CHECK_EQ(b.left, 10.0f);
    CHECK_EQ(b.right - b.left, 40.0f);
}

// A layout modifier places what it wraps in a layer too (Modifier.layout { ... placeWithLayer }).
TEST(ALayerALayoutModifierPlacesInMovesAndCutsWhatItWraps) {
    ComposeUiTest t;
    rt::State<int> how{ 0 };
    int clicks = 0;
    const auto place = [&](Modifier m) {
        return LayoutMod(std::move(m), [&](ui::MeasureScope& s, ui::Measurable& child, const ui::Constraints& c) {
            ui::Placeable& p = child.Measure(c);
            const int now = how.Get();
            return s.Layout(p.Width(), p.Height(), [&p, now](ui::PlacementScope& scope) {
                if (now == 1) return scope.Place(p, 0, 0);
                GraphicsLayerParams layer;
                layer.translationX = 30;
                layer.clip = true;
                layer.alpha = now == 2 ? 0.0f : 1.0f;
                scope.PlaceWithLayer(p, 0, 0, PlacementLayer(layer));
            });
        });
    };
    t.SetContent([&] {
        Box(SizeMod(place({}), ui::Dp(40), ui::Dp(20)), ui::Alignment::TopStart(), false, [&] {
            // Twice as wide as the layer, which cuts it.
            Box(TestTag(Clickable(RequiredSize(OffsetMod({}, ui::Dp(20), ui::Dp(0)), ui::Dp(80), ui::Dp(20)), [&] { ++clicks; }), "wide"));
        });
    });
    ui::Rect b = t.OnNodeWithTag("wide").GetBoundsInRoot();
    CHECK_EQ(b.left, 30.0f);
    CHECK_EQ(b.right, 70.0f);
    const auto tap = [&](float x) {
        t.OnRoot().PerformTouchInput([&](TouchInjectionScope& s) { s.Click(ui::Offset{ x, 10 }); });
        t.WaitForIdle();
        return std::exchange(clicks, 0);
    };
    CHECK_EQ(tap(50), 1);
    CHECK_EQ(tap(100), 0);   // cut off there
    auto& reader = t.Owner().Accessibility();
    reader.SetEnabled(true);
    const auto important = [&] {
        for (const auto& [id, n] : reader.Nodes()) if (n.config.onClick) return n.important;
        return false;
    };
    CHECK(important());
    how.Set(2);
    t.WaitForIdle();
    CHECK(!important());
    how.Set(1);
    t.WaitForIdle();
    b = t.OnNodeWithTag("wide").GetBoundsInRoot();
    CHECK_EQ(b.left, 0.0f);
    CHECK_EQ(b.right, 80.0f);
}
