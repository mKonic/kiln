// compose animation's AnimationModifierTest (androidDeviceTest), ported on ComposeUiTest.
// testInspectorValue is left out: kiln has no inspector info.
#include "Check.h"

#include "kiln/test/ComposeUiTest.h"
#include "kiln/animation/Easing.h"
#include "kiln/animation/Spec.h"
#include "kiln/foundation/AnimatedVisibility.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/ui/Locals.h"

#include <cmath>
#include <map>
#include <random>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::test;
using ui::Modifier;
using ui::Dp;

namespace {
    // TestModifier: records the size it measures (and the lookahead size).
    struct Measured {
        int width = 0, height = 0;
        std::optional<IntSize> lookaheadSize;
    };
    Modifier TestModifier(Modifier m, Measured* out) {
        return LayoutMod(std::move(m), [out](MeasureScope& s, Measurable& measurable, const Constraints& c) {
            Placeable& p = measurable.Measure(c);
            if (s.IsLookingAhead()) out->lookaheadSize = IntSize{ p.Width(), p.Height() };
            out->width = p.Width();
            out->height = p.Height();
            Placeable* pp = &p;
            return s.Layout(p.Width(), p.Height(), [pp](PlacementScope& place) { place.Place(*pp, 0, 0); });
        });
    }
    bool Near(float a, float b, float tolerance) { return std::abs(a - b) <= tolerance; }
    constexpr float TestDensity = 2;   // a device-like density, so dp and px differ
}

TEST(AnimateContentSizeAnimates) {
    const int startWidth = 100, endWidth = 150, startHeight = 400, endHeight = 200;
    rt::State<int> width(startWidth), height(startHeight);
    Measured measured;
    std::optional<IntSize> animationStartSize, animationEndSize;
    const int frameDuration = 16, animDuration = 10 * frameDuration;
    ComposeUiTestOptions options; options.density = TestDensity; ComposeUiTest rule(options);
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        Box(RequiredSize(AnimateContentSize(TestModifier(Modifier{}, &measured), anim::Tween(animDuration, 0, anim::LinearOutSlowIn()),
                                            Alignment::TopStart(), [&](IntSize start, IntSize end) {
                                                animationStartSize = start;
                                                animationEndSize = end;
                                            }),
                         Dp(float(width.Get())), Dp(float(height.Get()))));
    });
    width.Set(endWidth);
    height.Set(endHeight);
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    const anim::Easing easing = anim::LinearOutSlowIn();
    for (int i = 0; i <= animDuration; i += frameDuration) {
        const float fraction = easing.Transform(float(i) / float(animDuration));
        CHECK(Near(TestDensity * (startWidth * (1 - fraction) + endWidth * fraction), float(measured.width), 1));
        CHECK(Near(TestDensity * (startHeight * (1 - fraction) + endHeight * fraction), float(measured.height), 1));
        if (i == animDuration) {
            CHECK(animationStartSize.has_value());
            if (animationStartSize) {
                CHECK(Near(float(animationStartSize->width), startWidth * TestDensity, 1));
                CHECK(Near(float(animationStartSize->height), startHeight * TestDensity, 1));
            }
        } else {
            CHECK(!animationEndSize.has_value());
        }
        rule.MainClock().AdvanceTimeBy(frameDuration);
        rule.WaitForIdle();
    }
}

namespace {
    void AssertAlignmentInAnimateContentSize(ui::LayoutDirection layoutDirection) {
        const std::vector<Alignment> alignments{ Alignment::TopStart(), Alignment::Center(), Alignment::BottomEnd() };
        const int startWidth = 100, endWidth = 150, startHeight = 400, endHeight = 200;
        rt::State<int> width(startWidth), height(startHeight);
        const int frameDuration = 16, animDuration = 10 * frameDuration;
        std::map<int, Offset> positionInRoot;
        ComposeUiTestOptions options; options.density = TestDensity; ComposeUiTest rule(options);
        rule.MainClock().autoAdvance = false;
        rule.SetContent([&] {
            rt::Composition::Current()->Provide(ui::LocalLayoutDirection, layoutDirection, [&] {
                for (int index = 0; index < int(alignments.size()); ++index) {
                    Box(RequiredSize(OnPlaced(AnimateContentSize(Modifier{}, anim::Tween(animDuration, 0, anim::LinearOutSlowIn()), alignments[index]),
                                              [&, index](const LayoutCoordinates& co) { positionInRoot[index] = co.PositionInRoot(); }),
                                     Dp(float(width.Get())), Dp(float(height.Get()))));
                }
            });
        });
        width.Set(endWidth);
        height.Set(endHeight);
        rule.MainClock().AdvanceTimeByFrame();
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        const IntSize size{ int(std::lround(endWidth * TestDensity)), int(std::lround(endHeight * TestDensity)) };
        const anim::Easing easing = anim::LinearOutSlowIn();
        for (int i = 0; i <= animDuration; i += frameDuration) {
            const float fraction = easing.Transform(float(i) / float(animDuration));
            const float expectedWidth = TestDensity * (startWidth * (1 - fraction) + endWidth * fraction);
            const float expectedHeight = TestDensity * (startHeight * (1 - fraction) + endHeight * fraction);
            const IntSize space{ int(std::lround(expectedWidth)), int(std::lround(expectedHeight)) };
            for (int index = 0; index < int(alignments.size()); ++index) {
                const IntOffset expected = alignments[index].Align(size, space, layoutDirection);
                CHECK(positionInRoot.contains(index));
                CHECK(Near(float(expected.x), positionInRoot[index].x, 1));
                CHECK(Near(float(expected.y), positionInRoot[index].y, 1));
            }
            rule.MainClock().AdvanceTimeBy(frameDuration);
            rule.WaitForIdle();
        }
    }
}

TEST(AnimateContentSizeAlignmentUnderLtr) { AssertAlignmentInAnimateContentSize(ui::LayoutDirection::Ltr); }
TEST(AnimateContentSizeAlignmentUnderRtl) { AssertAlignmentInAnimateContentSize(ui::LayoutDirection::Rtl); }

TEST(AnimateContentSizeInLookahead) {
    std::vector<IntSize> lookaheadSizes;
    rt::State<IntSize> size(IntSize{ 400, 600 });
    ComposeUiTest rule;   // density 1
    rule.SetContent([&] {
        foundation::LookaheadScope([&](ui::LookaheadScope&) {
            Modifier m = LayoutMod(Modifier{}, [&](MeasureScope& s, Measurable& measurable, const Constraints& c) {
                Placeable& p = measurable.Measure(c);
                if (s.IsLookingAhead()) lookaheadSizes.push_back(IntSize{ p.Width(), p.Height() });
                Placeable* pp = &p;
                return s.Layout(p.Width(), p.Height(), [pp](PlacementScope& place) { place.Place(*pp, 0, 0); });
            });
            const IntSize sz = size.Get();
            Box(SizeMod(AnimateContentSize(m), Dp(float(sz.width)), Dp(float(sz.height))), Alignment::TopStart(), false,
                [] { Box(SizeMod(Modifier{}, Dp(20), Dp(20))); });
        });
    });
    std::mt19937 random(7);
    for (int r = 0; r < 8; ++r) {
        const IntSize next{ std::uniform_int_distribution<int>(200, 599)(random), std::uniform_int_distribution<int>(100, 799)(random) };
        size.Set(next);
        lookaheadSizes.clear();
        rule.RunOnIdle([&] {
            CHECK(!lookaheadSizes.empty());
            for (const IntSize& s : lookaheadSizes) CHECK(s == next);
        });
    }
}

TEST(AnimateContentSizeProperFinalStateAfterReAttach) {
    // animateContentSize ends at its proper target size after movable content re-attaches it
    // mid-animation.
    const int totalSizePx = 300, smallSizePx = 100, largeSizePx = 200;
    rt::State<bool> isExpanded(false), isAtContainerA(true);
    const int frameDuration = 16, animDuration = 10 * frameDuration;
    Measured measured;
    ComposeUiTest rule;   // density 1: px are dp
    rule.SetContent([&] {
        auto& c = *rt::Composition::Current();
        auto& animatedBox = c.Remember<rt::MovableContent<>>([&] {
            return rt::MovableContentOf<>(kiln::Function<void()>([&] {
                Box(AnimateContentSize(TestModifier(WrapContent(Modifier{}, Axis::Both), &measured), anim::Tween(animDuration, 0, anim::Linear())),
                    Alignment::TopStart(), false, [&] {
                        const float size = float(isExpanded.Get() ? largeSizePx : smallSizePx);
                        Box(RequiredSize(Modifier{}, Dp(size), Dp(size)));
                    });
            }));
        });
        Box(SizeMod(Modifier{}, Dp(float(totalSizePx)), Dp(float(totalSizePx))), Alignment::TopStart(), false, [&] {
            Box(OffsetMod(Modifier{}, [](const ui::Density&) { return IntOffset{ 0, 0 }; }), Alignment::TopStart(), false, [&] {
                if (isAtContainerA.Get()) animatedBox();
            });
            Box(OffsetMod(Modifier{}, [](const ui::Density&) { return IntOffset{ 100, 100 }; }), Alignment::TopStart(), false, [&] {
                if (!isAtContainerA.Get()) animatedBox();
            });
        });
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    isExpanded.Set(true);
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    // Halfway through the animation.
    rule.MainClock().AdvanceTimeBy(animDuration / 2);
    rule.WaitForIdle();
    CHECK_EQ(measured.width, 150);
    CHECK_EQ(measured.height, 150);
    // Moving the content re-attaches the node; left to run, it ends at the right size.
    isAtContainerA.Set(!isAtContainerA.Peek());
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK_EQ(measured.width, largeSizePx);
    CHECK_EQ(measured.height, largeSizePx);
}
