// Modifier.animateBounds, ported from AnimateBoundsTest (all 8 cases).
#include "Check.h"

#include "kiln/animation/Easing.h"
#include "kiln/foundation/AnimateBounds.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/Lazy.h"
#include "kiln/foundation/Scroll.h"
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

TEST(AnimateBoundsAnimatesTheBounds) {
    ComposeUiTest rule;   // density 1: px are dp
    constexpr int frames = 14, durationMillis = frames * 16, rootSize = 400;
    constexpr float small = rootSize * 0.25f, large = rootSize * 0.5f;
    const float finalPos = rootSize - large;
    Rect bounds{};
    rt::State<bool> toggle(false);
    rule.SetContent([&] {
        Box(SizeMod({}, Dp(rootSize), Dp(rootSize)), Alignment::TopStart(), false, [&] {
            foundation::LookaheadScope([&](ui::LookaheadScope& scope) {
                Modifier m = toggle.Get() ? SizeMod(AlignInBox(Modifier{}, Alignment::BottomEnd()), Dp(large), Dp(large))
                                          : SizeMod(AlignInBox(Modifier{}, Alignment::TopStart()), Dp(small), Dp(small));
                m = AnimateBounds(std::move(m), scope, {}, LinearTween(durationMillis));
                m = OnGloballyPositioned(std::move(m), [&](const LayoutCoordinates& c) { bounds = c.BoundsInParent(); });
                Box(m);
            });
        });
    });
    rule.WaitForIdle();
    CHECK(bounds == (Rect{ 0, 0, small, small }));
    rule.MainClock().autoAdvance = false;
    toggle.Set(true);
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(durationMillis / 2);
    rule.WaitForIdle();
    const float midSize = (large + small) * 0.5f, midPos = (rootSize - large) * 0.5f;
    CHECK(bounds == (Rect{ midPos, midPos, midPos + midSize, midPos + midSize }));
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(bounds == (Rect{ finalPos, finalPos, finalPos + large, finalPos + large }));
}

TEST(AnimateBoundsWithIntermediateModifier) {
    // A modifier given to animateBounds animates with it; one chained after it jumps.
    ComposeUiTest rule;
    constexpr int durationMillis = 10 * 16, rootWidth = 100, padding1 = 10, padding2 = 20;
    rt::State<bool> toggleAnimation(true);
    IntOffset positionA{ -1, -1 }, positionB{ -1, 1 };
    const auto applyPadding = [&](Modifier m) { return Padding(std::move(m), Dp(float(toggleAnimation.Get() ? padding1 : padding2)), Dp(0)); };
    const auto rounded = [](Offset o) { return IntOffset{ RoundJava(o.x), RoundJava(o.y) }; };
    rule.SetContent([&] {
        foundation::LookaheadScope([&](ui::LookaheadScope& scope) {
            Column(Width(Modifier{}, Dp(rootWidth)), [&] {
                Row(FillMax(Modifier{}, Axis::Horizontal), [&] {
                    Box(AnimateBounds(Modifier{}, scope, applyPadding(Modifier{}), LinearTween(durationMillis)), Alignment::TopStart(), false, [&] {
                        Box(OnGloballyPositioned(Modifier{}, [&](const LayoutCoordinates& c) { positionA = rounded(c.PositionInRoot()); }));
                    });
                });
                Row(FillMax(Modifier{}, Axis::Horizontal), [&] {
                    Box(applyPadding(AnimateBounds(Modifier{}, scope, {}, LinearTween(durationMillis))), Alignment::TopStart(), false, [&] {
                        Box(OnGloballyPositioned(Modifier{}, [&](const LayoutCoordinates& c) { positionB = rounded(c.PositionInRoot()); }));
                    });
                });
            });
        });
    });
    rule.WaitForIdle();
    CHECK(positionA == (IntOffset{ padding1, 0 }));
    CHECK(positionB == (IntOffset{ padding1, 0 }));
    rule.MainClock().autoAdvance = false;
    toggleAnimation.Set(!toggleAnimation.Peek());
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    // The first animated frame.
    rule.MainClock().AdvanceTimeByFrame();
    const float expectedA = padding1 + (padding2 - padding1) * (16.0f / durationMillis);
    CHECK(positionA == (IntOffset{ RoundJava(expectedA), 0 }));
    CHECK(positionB == (IntOffset{ padding2, 0 }));
}

TEST(AnimateBoundsUsingMovableContent) {
    ComposeUiTest rule;
    constexpr int frames = 14, durationMillis = frames * 16;
    constexpr int itemASize = 30, itemBSize = 50;
    const IntOffset itemAOffset{ 70, 70 }, itemBOffset{ 110, 110 };
    rt::State<bool> atSlotA(true);
    IntOffset boxPosition{};
    IntSize boxSize{};
    rule.SetContent([&] {
        auto& c = *rt::Composition::Current();
        auto& movableBox = c.Remember<rt::MovableContent<ui::LookaheadScope*>>([&] {
            return rt::MovableContentOf<ui::LookaheadScope*>(kiln::Function<void(ui::LookaheadScope*)>([&](ui::LookaheadScope* scope) {
                Modifier m = AnimateBounds(FillMax(Modifier{}, Axis::Both), *scope, {}, LinearTween(durationMillis));
                m = OnGloballyPositioned(std::move(m), [&](const LayoutCoordinates& co) {
                    const Offset p = co.PositionInRoot();
                    boxPosition = { RoundJava(p.x), RoundJava(p.y) };
                    boxSize = co.Size();
                });
                Box(m);
            }));
        });
        foundation::LookaheadScope([&](ui::LookaheadScope& scope) {
            Box(Modifier{}, Alignment::TopStart(), false, [&] {
                Box(SizeMod(OffsetMod(Modifier{}, [itemAOffset](const ui::Density&) { return itemAOffset; }), Dp(itemASize), Dp(itemASize)), Alignment::TopStart(), false, [&] {
                    if (atSlotA.Get()) movableBox(&scope);
                });
                Box(SizeMod(OffsetMod(Modifier{}, [itemBOffset](const ui::Density&) { return itemBOffset; }), Dp(itemBSize), Dp(itemBSize)), Alignment::TopStart(), false, [&] {
                    if (!atSlotA.Get()) movableBox(&scope);
                });
            });
        });
    });
    rule.WaitForIdle();
    CHECK(boxPosition == itemAOffset);
    CHECK(boxSize == (IntSize{ itemASize, itemASize }));
    rule.MainClock().autoAdvance = false;
    atSlotA.Set(false);
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeBy(durationMillis / 2);
    rule.WaitForIdle();
    const int half = (itemASize + itemBSize) / 2;
    // (itemAOffset + itemBOffset) / 2f, rounded.
    CHECK(boxPosition == (IntOffset{ RoundJava((itemAOffset.x + itemBOffset.x) / 2.0f), RoundJava((itemAOffset.y + itemBOffset.y) / 2.0f) }));
    CHECK(boxSize == (IntSize{ half, half }));
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(boxPosition == itemBOffset);
    CHECK(boxSize == (IntSize{ itemBSize, itemBSize }));
}

namespace {
    // A two-column grid of five animateBounds squares in a lookahead scope; `observe` sees item `id`.
    void BoundsGrid(rt::State<float>& width, int observedId, kiln::Function<void(const LayoutCoordinates&)> observe) {
        foundation::LookaheadScope([&width, observedId, observe](ui::LookaheadScope& scope) {
            auto& state = RememberLazyGridState();
            ui::LookaheadScope* sp = &scope;
            LazyVerticalGrid(Width(FillMax(Modifier{}, Axis::Vertical), Dp(width.Get())), GridCells::Fixed(2), state, [sp, observedId, observe](LazyGridScope& grid) {
                grid.Items(5, [sp, observedId, observe](int id) {
                    Modifier m = AnimateBounds(Modifier{}, *sp);
                    if (id == observedId) m = OnGloballyPositioned(std::move(m), observe);
                    Box(AspectRatio(FillMax(std::move(m), Axis::Horizontal), 1.0f));
                }, [](int i) { return rt::Key(std::int64_t(i)); });
            });
        });
    }
}

TEST(AnimateBoundsInLazyLayout) {
    // animateBounds reports a size within the incoming constraints, so the parent does not
    // center it.
    ComposeUiTest rule;
    rt::State<float> width(200);
    std::vector<Offset> positions;
    IntSize size{};
    rule.SetContent([&] {
        BoundsGrid(width, 0, [&](const LayoutCoordinates& c) { positions.push_back(c.PositionInRoot()); size = c.Size(); });
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    width.Set(400);
    CHECK(size == (IntSize{ 100, 100 }));
    for (int guard = 0; size != (IntSize{ 200, 200 }) && guard < 200; ++guard) {
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        CHECK(positions.back() == (Offset{ 0, 0 }));
    }
    CHECK(size == (IntSize{ 200, 200 }));
}

TEST(AnimateBoundsMotionFrameOfReferenceOfItemsInLazyGrid) {
    // An item keeps one motion frame of reference while the animation replaces its node.
    ComposeUiTest rule;
    rt::State<float> width(200);
    std::vector<Offset> mfrs;
    IntSize size{};
    rule.SetContent([&] {
        BoundsGrid(width, 1, [&](const LayoutCoordinates& c) {
            const LayoutCoordinates root = c.FindRootCoordinates();
            mfrs.push_back(root.LocalPositionOf(c, {}, true) - root.LocalPositionOf(c, {}, false));
            size = c.Size();
        });
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    width.Set(400);
    CHECK(size == (IntSize{ 100, 100 }));
    mfrs.clear();
    for (int guard = 0; size != (IntSize{ 200, 200 }) && guard < 200; ++guard) {
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        CHECK(!mfrs.empty());
        if (!mfrs.empty()) CHECK(mfrs.back() == (Offset{ 200, 0 }));
    }
    CHECK(size == (IntSize{ 200, 200 }));
}

TEST(AnimateBoundsScrollBehavior) {
    ComposeUiTest rule;
    constexpr float itemSize = 30, keyFrameOffset = itemSize * 5;
    rt::State<bool> animateScroll(false);
    ScrollState scrollState(0);
    IntOffset item0Position{ -1, -1 };
    rule.SetContent([&] {
        foundation::LookaheadScope([&](ui::LookaheadScope& scope) {
            Column(VerticalScroll(SizeMod(Modifier{}, Dp(itemSize), Dp(itemSize)), scrollState), [&] {
                for (int index = 0; index < 2; ++index) {
                    // The start is driven to a position the animation would show: without
                    // animateMotionFrameOfReference, scrolling never shows it.
                    BoundsTransform transform = [](const Rect& initial, const Rect&) {
                        return anim::Keyframes(anim::DefaultDurationMillis, { { 0, { 0, keyFrameOffset, initial.Width(), keyFrameOffset + initial.Height() }, anim::Linear() } });
                    };
                    Modifier m = AnimateBounds(SizeMod(Modifier{}, Dp(itemSize), Dp(itemSize)), scope, {}, std::move(transform), animateScroll.Get());
                    m = OnGloballyPositioned(std::move(m), [&, index](const LayoutCoordinates& c) {
                        if (index == 0) { const Offset p = c.PositionInRoot(); item0Position = { RoundJava(p.x), RoundJava(p.y) }; }
                    });
                    Box(m, Alignment::TopStart(), false, {}, rt::Key(std::int64_t(index)));
                }
            });
        });
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    scrollState.ScrollBy(itemSize);
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    // Not animating scroll: the position follows it at once.
    CHECK(item0Position == (IntOffset{ 0, -RoundJava(itemSize) }));
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();

    animateScroll.Set(true);
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    scrollState.ScrollBy(-itemSize);   // back to the start
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    // At the exaggerated keyframe.
    CHECK(item0Position == (IntOffset{ 0, RoundJava(keyFrameOffset) }));
}
