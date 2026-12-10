// Modifier.animateBounds, ported from AnimateBoundsTest (animatePosition, animateSize).
#include "Check.h"

#include "kiln/animation/Easing.h"
#include "kiln/foundation/AnimateBounds.h"
#include "kiln/foundation/Compose.h"
#include "kiln/test/ComposeUiTest.h"

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::ui;
using kiln::test::ComposeUiTest;

namespace {
    BoundsTransform LinearTween(int durationMillis) {
        return [durationMillis](const Rect&, const Rect&) { return anim::Tween(durationMillis, 0, anim::Linear()); };
    }
}

TEST(AnimateBoundsAnimatesThePosition) {
    kiln::test::RunComposeUiTest([](ComposeUiTest& test) {
        constexpr int frames = 14, durationMillis = frames * 16, rootSize = 100, boxSize = 20;
        IntOffset position{ -1, -1 };
        rt::State<bool> atStart{ true };
        test.SetContent([&] {
            // An outer Box: the test root's constraints are the window's, fixed.
            Box(Modifier{}, Alignment::TopStart(), false, [&] {
            Box(SizeMod({}, Dp(rootSize), Dp(rootSize)), Alignment::TopStart(), false, [&] {
                foundation::LookaheadScope([&](ui::LookaheadScope& scope) {
                    Modifier m = AlignInBox(Modifier{}, atStart.Get() ? Alignment::TopStart() : Alignment::BottomEnd());
                    m = AnimateBounds(SizeMod(m, Dp(boxSize), Dp(boxSize)), scope, {}, LinearTween(durationMillis));
                    m = OnGloballyPositioned(m, [&](const LayoutCoordinates& c) {
                        const Offset p = c.PositionInParent();
                        position = { RoundJava(p.x), RoundJava(p.y) };
                    });
                    Box(m);
                });
            });
            });
        });
        test.WaitForIdle();
        CHECK(position == (IntOffset{ 0, 0 }));

        test.MainClock().autoAdvance = false;
        atStart.Set(false);
        test.WaitForIdle();
        test.MainClock().AdvanceTimeByFrame();
        test.MainClock().AdvanceTimeByFrame();
        test.MainClock().AdvanceTimeBy(durationMillis / 2);
        const int mid = RoundJava((rootSize - boxSize) * 0.5f);
        CHECK(position == (IntOffset{ mid, mid }));

        test.MainClock().autoAdvance = true;
        test.WaitForIdle();
        CHECK(position == (IntOffset{ rootSize - boxSize, rootSize - boxSize }));
    });
}

TEST(AnimateBoundsAnimatesTheSize) {
    kiln::test::RunComposeUiTest([](ComposeUiTest& test) {
        constexpr int frameTime = 16, frames = 14, durationMillis = frames * frameTime, rootSize = 400;
        constexpr float small = rootSize * 0.25f, large = rootSize * 0.5f;
        IntSize size{};
        rt::State<bool> expanded{ false };
        test.SetContent([&] {
            Box(SizeMod({}, Dp(rootSize), Dp(rootSize)), Alignment::TopStart(), false, [&] {
                foundation::LookaheadScope([&](ui::LookaheadScope& scope) {
                    const float s = expanded.Get() ? large : small;
                    Modifier m = AnimateBounds(SizeMod(Modifier{}, Dp(s), Dp(s)), scope, {}, LinearTween(durationMillis));
                    m = OnGloballyPositioned(m, [&](const LayoutCoordinates& c) { size = c.Size(); });
                    Box(m);
                });
            });
        });
        test.WaitForIdle();
        const IntSize smallSize{ int(small), int(small) };
        CHECK(size == smallSize);

        test.MainClock().autoAdvance = false;
        expanded.Set(true);
        test.WaitForIdle();
        // The first animated frame, then about the middle of the animation.
        for (int i = 0; i < 60 && size == smallSize; ++i) {
            test.MainClock().AdvanceTimeByFrame();
            test.WaitForIdle();
        }
        test.MainClock().AdvanceTimeBy(durationMillis / 2 - frameTime);
        test.WaitForIdle();
        const int mid = RoundJava((large + small) * 0.5f);
        CHECK(size == (IntSize{ mid, mid }));

        test.MainClock().autoAdvance = true;
        test.WaitForIdle();
        CHECK(size == (IntSize{ int(large), int(large) }));
    });
}
