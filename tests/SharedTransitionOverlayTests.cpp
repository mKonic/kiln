// SharedTransitionTest: configuration, skipping lookahead size and overlay display lists.
#include "SharedTransitionTest.h"
#include "kiln/foundation/SharedTransitionInternal.h"

#include <thread>

using namespace kiln::test::shared;

TEST(SharedTransitionObserveIsNotDoneOnNonUIThread) {
    rt::State<bool> enabled(false), show(true);
    const auto uiThread = std::this_thread::get_id();
    int observed = 0, applied = 0;
    bool onUi = true;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(RequiredSize({}, Dp(120), Dp(120)), [&](SharedTransitionScope& s) {
            SharedContentConfig cfg;
            cfg.isEnabled = [&](const auto&) {
                onUi &= uiThread == std::this_thread::get_id();
                ++observed;
                return enabled.Get();
            };
            Box(FillMax(s.SharedElementWithCallerManagedVisibility({}, s.RememberSharedContentState(rt::Key("box"), cfg), true), Axis::Both));
            if (show.Get()) Box(SizeMod(s.SharedElementWithCallerManagedVisibility({}, s.RememberSharedContentState(rt::Key("box")), false), Dp(110), Dp(110)));
        });
    });
    observed = 0;
    // kiln doesn't have mutable snapshots. Background writers submit changes to the UI
    // dispatcher, which owns all state reads and match observations.
    auto& main = rt::Dispatcher::Main();
    std::thread writer([&] {
        for (int i = 0; i < 100; ++i) main.PostFromAnyThread([&] { enabled.Set(!enabled.Peek()); ++applied; });
    });
    for (int i = 0; i < 10; ++i) {
        show.Set(!show.Peek());
        rule.WaitForIdle();
    }
    writer.join();
    rule.WaitForIdle();
    CHECK_EQ(applied, 100);
    CHECK(onUi && observed >= 10);
}

TEST(SharedTransitionNewlyAddedSharedElementWithCallerManagedVisibilityTriggersAnimation) {
    rt::State<bool> target(false);
    std::vector<IntSize> initial, incoming;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(FillMax({}, Axis::Both), [&](SharedTransitionScope& s) {
            AnimatedContent(rt::Key(int(target.Get())), FillMax({}, Axis::Both), [&](rt::Key k) {
                Box(FillMax({}, Axis::Both), Alignment::TopStart(), false, [&, av = AvScope(), big = k == rt::Key(1)] {
                    auto m = big ? Modifier{} : AlignInBox({}, Alignment::TopEnd());
                    auto& st = s.RememberSharedContentState(rt::Key("box"));
                    m = s.SharedElementWithCallerManagedVisibility(m, st, av.transition->TargetState() == EnterExitState::Visible, LinearBounds(160));
                    m = OnGloballyPositioned(m, [&, big](const LayoutCoordinates& c) { (big ? incoming : initial).push_back(c.Size()); });
                    const Dp d(big ? 160 : 60);
                    Box(Paint(SizeMod(m, d, d), Color::Blue()));
                });
            });
        });
    });
    target.Set(true);
    rule.WaitForIdle();
    auto it = std::ranges::find_if(incoming, [](IntSize s) { return s.width > 60; });
    CHECK(it != incoming.begin() && incoming.end() - it >= 10);
    if (it != incoming.begin() && incoming.end() - it >= 10) {
        for (int i = 0; i <= 10; ++i) CHECK_EQ(it[i - 1], (IntSize{ 60 + 10 * i, 60 + 10 * i }));
    }
}

namespace {
    struct SkipCase {
        rt::State<bool> visible, large{ false };
        SharedTransitionScope* scope = nullptr;
        IntSize size{}, expected{};
        std::optional<IntSize> other;
        Rule rule;
        explicit SkipCase(bool forceOff) : visible(forceOff) {
            rule.SetContent([this, forceOff] {
                SharedTransitionLayout(Scope100(), [this, forceOff](SharedTransitionScope& s) {
                    scope = &s;
                    AnimatedVisibility(visible.Get(), {}, [this, &s] {
                        auto m = s.SharedElement({}, s.RememberSharedContentState(rt::Key("child")), AvScope(), LinearBounds(100));
                        Box(FillMax(OnGloballyPositioned(m, [this](const LayoutCoordinates& c) { size = c.Size(); }), Axis::Both));
                    }, EnterTransition::None(), ExitTransition::None());
                    // Keep the outer box full-size but allow the inactive child's size to
                    // actually animate: fixed incoming minimums would pin it to 50 throughout.
                    auto container = FillMax({}, Axis::Both);
                    if (!forceOff) container = WrapContent(container, Axis::Both, Alignment::TopStart());
                    AnimatedVisibility(!visible.Get(), container, [this, &s, forceOff] {
                        auto m = s.SharedElement(Padding({}, Dp(25)), s.RememberSharedContentState(rt::Key("child")), AvScope(), LinearBounds(100),
                                                 PlaceholderSize::ContentSize(), true, 0, s.MakeOverlayClip(CircleShape()));
                        if (forceOff) {
                            m = s.SkipToLookaheadSize(m, [] { return false; });
                            m = OnGloballyPositioned(m, [this](const LayoutCoordinates& c) { other = c.Size(); });
                        } else {
                            m = OnGloballyPositioned(m, [this](const LayoutCoordinates& c) { size = c.Size(); });
                            m = OnSizeChanged(s.SkipToLookaheadSize(m), [this](IntSize v) { expected = v; });
                            const Dp d(large.Get() ? 50 : 10);
                            m = SizeMod(AnimateContentSize(m), d, d);
                        }
                        Box(Paint(m, Color::Blue()));
                    }, FadeIn(anim::Tween(100)), ExitTransition::None());
                });
            });
            rule.MainClock().autoAdvance = false;
        }
    };
}

TEST(SharedTransitionSkipToLookaheadParameter) {
    SkipCase c(true);
    CHECK(!c.scope->IsTransitionActive() && !c.other);
    c.visible.Set(false);
    WaitActive(c.rule, *c.scope);
    CHECK(c.scope->IsTransitionActive());
    for (int i = 0; i < 50 && c.scope->IsTransitionActive(); ++i) {
        CHECK(c.other == c.size);
        c.rule.Frame();
    }
    CHECK(!c.scope->IsTransitionActive());
}

TEST(SharedTransitionSkipToLookaheadDefaultNotSkipSizeWhenTransitionIsNotActive) {
    SkipCase c(false);
    CHECK_EQ(c.expected, (IntSize{ 10, 10 }));
    c.large.Set(true);
    for (int i = 0; i < 50 && c.expected.width == 10; ++i) c.rule.Frame();
    CHECK(c.expected.width > 10);
    for (int i = 0; i < 10; ++i) {
        CHECK(!c.scope->IsTransitionActive());
        CHECK_EQ(c.expected, c.size);
        c.rule.Frame();
    }
    c.rule.MainClock().autoAdvance = true;
    c.rule.WaitForIdle();
}

TEST(SharedTransitionRenderInSharedTransitionOverlayPlacementIsInvalidated) {
    rt::State<int> offset(0);
    rt::State<bool> overlay(false);
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(Scope100(), [&](SharedTransitionScope& s) {
            Box(OffsetMod({}, [&](const Density&) { return IntOffset{ offset.Get(), offset.Get() }; }), Alignment::TopStart(), false, [&] {
                auto m = s.RenderInSharedTransitionScopeOverlay({}, 0, [&] { return overlay.Get(); });
                Box(Paint(SizeMod(m, Dp(20), Dp(20)), Color::Red()));
            });
            AnimatedContent(rt::Key(0), {}, [&](rt::Key) {
                auto m = s.SharedBounds({}, s.RememberSharedContentState(rt::Key("key")), AvScope(), FadeIn(anim::Tween(500)), FadeOut(anim::Tween(500)));
                Box(FillMax(m, Axis::Both));
            }, [] { return TogetherWith(FadeIn(anim::Snap()), FadeOut(anim::Snap(500))); });
        });
    });
    overlay.Set(true);
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    CHECK(RectOf(rule.Draws(), Color::Red()) == (ui::Rect{ 0, 0, 20, 20 }));
    rule.Frame();
    offset.Set(10);
    rule.Frame();
    rule.WaitForIdle();
    CHECK(RectOf(rule.Draws(), Color::Red()) == (ui::Rect{ 10, 10, 30, 30 }));
}

TEST(SharedTransitionRenderInSharedTransitionOverlayInvalidationInTheSameFrameAsPlacementChange) {
    rt::State<int> offset(0);
    rt::State<bool> overlay(false);
    const Color red(0x80ff0000), white(0x80ffffff);
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(SizeMod({}, Dp(20), Dp(20)), [&](SharedTransitionScope& s) {
            Box(OffsetMod({}, [&](const Density&) { return IntOffset{ offset.Get(), offset.Get() }; }), Alignment::TopStart(), false, [&] {
                auto m = s.RenderInSharedTransitionScopeOverlay({}, 0, [&] { return overlay.Get(); });
                Box(Paint(SizeMod(m, Dp(1), Dp(1)), red));
            });
            Box(Paint(FillMax({}, Axis::Both), white));
        });
    });
    for (bool inOverlay : { false, true }) {
        overlay.Set(inOverlay);
        rule.WaitForIdle();
        for (int i = 0; i < 3; ++i) {
            offset.Set(offset.Peek() + 3);
            rule.WaitForIdle();
            const float v = float(offset.Peek());
            const auto draws = rule.Draws();
            CHECK(RectOf(draws, red) == (ui::Rect{ v, v, v + 1, v + 1 }));
            CHECK(draws.size() == 2 && (LastIndex(draws, red) > LastIndex(draws, white)) == inOverlay);
        }
    }
}

namespace {
    void CheckOverlayLayer(bool skipDraw) {
        rt::State<bool> enabled(false);
        SharedTransitionScope* scope = nullptr;
        Rule rule;
        rule.SetContent([&] {
            SharedTransitionLayout(SizeMod({}, Dp(20), Dp(20)), [&](SharedTransitionScope& s) {
                scope = &s;
                Modifier m;
                if (skipDraw) m = DrawWithContent(m, [](ContentDrawScope&) {});
                m = s.RenderInSharedTransitionScopeOverlay(m, 0, [&] { return enabled.Get(); });
                Box(Paint(SizeMod(m, Dp(10), Dp(10)), Color::Red()));
            });
        });
        CHECK(!scope->Root().HasRenderInOverlayLayer());
        for (bool on : { false, true, false }) {
            enabled.Set(on);
            rule.WaitForIdle();
            const auto red = RectOf(rule.Draws(), Color::Red());
            if (skipDraw) CHECK(!red);
            else CHECK(red == (ui::Rect{ 0, 0, 10, 10 }));
            CHECK_EQ(scope->Root().HasRenderInOverlayLayer(), on);
            if (skipDraw && on) break;
        }
    }
}

TEST(SharedTransitionLayerLazilyCreatedForRenderInSharedTransitionScopeOverlay) { CheckOverlayLayer(false); }
TEST(SharedTransitionLayerCreatedByOverlayWhenContentDrawIsSkipped) { CheckOverlayLayer(true); }
