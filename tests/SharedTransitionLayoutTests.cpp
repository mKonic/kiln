// SharedTransitionTest: interrupted lazy content, placement, measurement and overlay lifetime.
#include "SharedTransitionTest.h"

#include "kiln/foundation/Gestures.h"
#include "kiln/foundation/Lazy.h"
#include "kiln/foundation/SharedTransitionInternal.h"
#include "kiln/foundation/Subcompose.h"
#include "kiln/graphics/Matrix4.h"

#include <array>
#include <random>

using namespace kiln::test::shared;

TEST(SharedTransitionScaleTransitionInterruption) {
    rt::State<bool> showList(false);
    rt::State<int> selected(1);
    LazyListState list;
    ScaleFactor items[5]{}, detailScale{};
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout({}, [&](SharedTransitionScope& s) {
            AnimatedContent(rt::Key(int(showList.Get())), {}, [&](rt::Key k) {
                const auto bounds = [&, av = AvScope()](int id, bool item) {
                    auto& state = s.RememberSharedContentState(rt::Key(id));
                    auto m = s.SharedBounds({}, state, av, {}, {}, LinearBounds(160), ResizeMode::ScaleToBounds(ContentScale::Fit()));
                    if (item) m = Paint(SizeMod(m, Dp(200), Dp(50)), selected.Get() == id ? Color::Red() : Color::White());
                    else m = SizeMod(m, Dp(100), Dp(100));
                    Box(OnPlaced(m, [&, id, item](const LayoutCoordinates& c) {
                        gfx::Matrix4 matrix;
                        c.TransformFrom(c.node->Parent()->InnerCoordinates(), matrix);
                        (item ? items[id] : detailScale) = ScaleFactor{ matrix.values[gfx::Matrix4::ScaleX], matrix.values[gfx::Matrix4::ScaleY] };
                    }));
                };
                if (k == rt::Key(1)) {
                    LazyColumn({}, list, [bounds](LazyListScope& l) {
                        l.Items(5, [bounds](int id) {
                            Box(FillMax({}, Axis::Horizontal), Alignment::TopStart(), false, [bounds, id] { bounds(id, true); });
                        });
                    });
                } else {
                    Box(FillMax({}, Axis::Both), Alignment::TopStart(), false, [&, bounds] { bounds(selected.Get(), false); });
                }
            }, [] { return Using(TogetherWith(FadeIn(), FadeOut()), std::nullopt); });
        });
    });
    CHECK_EQ(detailScale.x, 1);
    CHECK_EQ(detailScale.y, 1);
    rule.MainClock().autoAdvance = false;
    const auto observe = [&](bool toList) {
        auto& item = items[selected.Peek()];
        showList.Set(toList);
        for (int i = 0; i < 30 && (toList ? detailScale : item).x == 1; ++i) rule.Frame();
        for (int i = 0; i < 6; ++i) {
            const float prevItem = item.x, prevDetail = detailScale.x;
            rule.Frame();
            CHECK_EQ(item.x, item.y);
            CHECK_EQ(detailScale.x, detailScale.y);
            const float itemDelta = (prevItem - item.x) * (toList ? 1 : -1);
            const float detailDelta = (detailScale.x - prevDetail) * (toList ? 1 : -1);
            CHECK(itemDelta > .05f && itemDelta < .2f);
            CHECK(detailDelta > .05f && detailDelta < .2f);
        }
    };
    observe(true);
    selected.Set(3);
    observe(false);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK_EQ(detailScale.x, 1);
    CHECK_EQ(detailScale.y, 1);
}

namespace {
    constexpr Color Colors[] = { Color(0xffff6f69), Color(0xffffcc5c), Color(0xff2a9d84), Color(0xff264653) };
    void ImageRow(SharedTransitionScope& s, int id, AnimatedVisibilityScope av) {
        Row(FillMax({}, Axis::Horizontal), [&s, id, av] {
            auto& st = s.RememberSharedContentState(rt::Key(id));
            Box(Paint(s.SharedElement(SizeMod({}, Dp(100), Dp(100)), st, av), Colors[id % 4]));
            Spacer(SizeMod({}, Dp(15), Dp(15)));
        });
    }
    void ImageDetail(SharedTransitionScope& s, int id, AnimatedVisibilityScope av) {
        Column(FillMax({}, Axis::Both), [&s, id, av] {
            auto& st = s.RememberSharedContentState(rt::Key(id));
            Box(Paint(FillMax(s.SharedElement({}, st, av), Axis::Horizontal), Colors[id % 4]));
        });
    }
}

TEST(SharedTransitionRandomScrollingWithInterruption) {
    rt::State<bool> details(false);
    LazyListState list;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(Height(FillMax({}, Axis::Horizontal), Dp(800)), [&](SharedTransitionScope& s) {
            AnimatedContent(rt::Key(int(details.Get())), {}, [&](rt::Key k) {
                if (k == rt::Key(0)) {
                    LazyColumn({}, list, [&s, av = AvScope()](LazyListScope& l) {
                        l.Items(50, [&s, av](int id) { ImageRow(s, id, av); });
                    });
                } else ImageDetail(s, 5, AvScope());
            }, [](AnimatedContentTransitionScope& t) {
                const int dir = t.initialState == rt::Key(0) ? 1 : -1;
                return TogetherWith(SlideInHorizontally([dir](int w) { return -dir * w; }) + FadeIn(),
                                    SlideOutHorizontally([dir](int w) { return dir * w; }) + FadeOut());
            });
        });
    });
    rule.MainClock().autoAdvance = false;
    details.Set(true);
    for (int i = 0; i < 3; ++i) rule.Frame();
    details.Set(false);
    rule.Frame();
    for (int n = 0; n < 3; ++n) {
        for (int i = 0; i < 5; ++i) rule.RunOnIdle([&] { list.ScrollToItem(40 - i * 10); });
        rule.MainClock().AdvanceTimeByFrame();
        for (int i = 0; i < 10; ++i) rule.RunOnIdle([&] { list.ScrollToItem(i * 5); });
        rule.MainClock().AdvanceTimeByFrame();
        rule.RunOnIdle([&] { list.ScrollToItem(0); });
        CHECK_EQ(list.FirstVisibleItemIndex(), 0);
    }
}

TEST(SharedTransitionVigorouslyScrollingSharedElementsInLazyList) {
    rt::State<int> selected(-1);
    LazyListState list;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(FillMax({}, Axis::Both), [&](SharedTransitionScope& s) {
            LazyColumn({}, list, [&](LazyListScope& l) {
                l.Items(50, [&](int id) {
                    AnimatedVisibility(selected.Get() != id, {}, [&s, id] { ImageRow(s, id, AvScope()); });
                });
            });
            AnimatedVisibility(selected.Get() >= 0, {}, [&] {
                int& item = rt::Composition::Current()->Remember<int>([] { return -1; });
                if (selected.Get() >= 0) item = selected.Get();
                ImageDetail(s, item, AvScope());
            });
        });
    });
    rule.MainClock().autoAdvance = false;
    selected.Set(5);
    for (int i = 0; i < 5; ++i) rule.Frame();
    selected.Set(-1);
    for (int i = 0; i < 3; ++i) rule.Frame();
    std::mt19937 random(7);
    for (int i = 0; i < 25; ++i) {
        const int id = i < 5 ? i + 1 : int(random() % 20);
        rule.RunOnIdle([&] { list.ScrollToItem(id); });
        rule.MainClock().AdvanceTimeByFrame();
        CHECK_EQ(list.FirstVisibleItemIndex(), id);
    }
}

TEST(SharedTransitionPlaceholderLogicSkippedWhenNoMatch) {
    IntSize parent{ -1, -1 };
    rt::State<IntSize> size;
    Rule rule;
    rule.SetContent([&] {
        AnimatedVisibility(true, {}, [&] {
            SharedTransitionLayout({}, [&](SharedTransitionScope& s) {
                auto& state = s.RememberSharedContentState(rt::Key("test"));
                auto m = OnSizeChanged({}, [&](IntSize v) { parent = v; });
                Box(s.SharedBounds(m, state, AvScope()), Alignment::TopStart(), false, [&] {
                    auto child = ApproachLayout({}, [](IntSize) { return true; }, {}, [&](ApproachMeasureScope& a, Measurable& mm, const Constraints& c) {
                        auto& p = mm.Measure(c);
                        auto v = size.Get();
                        return a.Layout(v.width, v.height, [&p](PlacementScope& place) { place.Place(p, 0, 0); });
                    });
                    Box(RequiredSize(child, Dp(40), Dp(40)));
                });
            });
        });
    });
    for (IntSize v : { IntSize{}, IntSize{ 20, 25 }, IntSize{ 35, 10 } }) {
        size.Set(v);
        rule.WaitForIdle();
        CHECK_EQ(parent, v);
    }
}

TEST(SharedTransitionUserModifierInSharedTransitionLayout) {
    SharedTransitionScope* scope = nullptr;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(OffsetMod({}, [](const Density&) { return IntOffset{ 65, 536 }; }), [&](SharedTransitionScope& s) {
            scope = &s;
            Box(FillMax({}, Axis::Both));
        });
    });
    CHECK(scope->Root().root && scope->Root().root->PositionInWindow() == (ui::Offset{ 65, 536 }));
}

TEST(SharedTransitionNoAdditionalPlacementWhenNoMatch) {
    LazyListState state, control;
    std::array<int, 20> placed{}, baseline{};
    Rule rule;
    const auto list = [&](SharedTransitionScope* s, AnimatedVisibilityScope av) {
        LazyColumn(SizeMod({}, Dp(100), Dp(100)), s ? state : control, [&, s, av](LazyListScope& l) {
            l.Items(20, [&, s, av](int id) {
                Modifier m;
                if (s) m = s->SharedElement({}, s->RememberSharedContentState(rt::Key(id)), av);
                m = OnPlaced(m, [&, s, id](const LayoutCoordinates&) { ++(s ? placed : baseline)[id]; });
                Box(Paint(SizeMod(m, Dp(10), Dp(10)), Color::Black()));
            }, [](int id) { return rt::Key(id); });
        });
    };
    rule.SetContent([&] {
        Row({}, [&] {
            AnimatedVisibility(true, {}, [&] { SharedTransitionLayout({}, [&](SharedTransitionScope& s) { list(&s, AvScope()); }); });
            list(nullptr, {});
        });
    });
    for (int i = 0; i < 20; ++i) {
        state.ScrollBy(5);
        control.ScrollBy(5);
    }
    rule.WaitForIdle();
    CHECK_EQ(control.FirstVisibleItemIndex(), 10);
    for (int i = 0; i < 20; ++i) CHECK_EQ(placed[i], baseline[i]);
}

TEST(SharedTransitionLookaheadPositionInSkipToLookaheadSize) {
    rt::State<bool> target(true);
    SharedTransitionScope* scope = nullptr;
    std::vector<ui::Offset> positions;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout({}, [&](SharedTransitionScope& s) {
            scope = &s;
            AnimatedContent(rt::Key(int(target.Get())), {}, [&](rt::Key k) {
                auto m = SizeIn({}, Dp::Unspecified(), Dp::Unspecified(), Dp(400), Dp(400), false);
                m = s.SharedBounds(m, s.RememberSharedContentState(rt::Key("test")), AvScope());
                m = LayoutMod(m, [&, k](MeasureScope& a, Measurable& mm, const Constraints& c) {
                    auto& p = mm.Measure(c);
                    return a.Layout(a.IsLookingAhead() ? p.Width() : 200, a.IsLookingAhead() ? p.Height() : 300, [&, k](PlacementScope& place) {
                        if (place.IsLookingAhead() && k == rt::Key(0) && !target.Get()) {
                            if (auto* co = place.Coordinates()) positions.push_back(co->PositionInParent());
                        }
                        place.Place(p, 0, 0);
                    });
                });
                Box(Paint(m, Color::Red()), Alignment::TopStart(), false, [] { Box(Paint(FillMax({}, Axis::Both), Color::Black())); });
            }, [] { return TogetherWith(EnterTransition::None(), ExitTransition::None()); });
        });
    });
    rule.MainClock().autoAdvance = false;
    target.Set(false);
    rule.Frame();
    rule.Frame();
    rule.WaitForIdle();
    CHECK(scope->IsTransitionActive());
    CHECK(!positions.empty());
    for (auto p : positions) CHECK_EQ(p, ui::Offset{});
}

TEST(SharedTransitionScaleToBoundsCaching) {
    // Kotlin caches objects by identity. The C++ mode is a plain inline value: no allocation
    // or reuse across callers, including for a nonstandard alignment or scale.
    static_assert(std::is_trivially_copyable_v<ResizeMode>);
    for (auto a : { Alignment::TopStart(), Alignment::TopCenter(), Alignment::TopEnd(), Alignment::CenterStart(), Alignment::Center(),
                    Alignment::CenterEnd(), Alignment::BottomStart(), Alignment::BottomCenter(), Alignment::BottomEnd(), Alignment{ .3f, .7f } }) {
        for (auto c : { ContentScale::FillWidth(), ContentScale::FillHeight(), ContentScale::FillBounds(), ContentScale::Fit(),
                        ContentScale::Crop(), ContentScale::None(), ContentScale::Inside(), ContentScale::FixedScale(1.5f) }) {
            auto mode = ResizeMode::ScaleToBounds(c, a);
            CHECK(mode.kind == ResizeMode::Kind::ScaleToBounds && mode.contentScale == c && mode.alignment == a);
        }
    }
}

TEST(SharedTransitionSharedElementsDroppedFromOverlayAfterTransition) {
    rt::State<bool> show(false);
    SharedTransitionScope* scope = nullptr;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(RequiredSize({}, Dp(120), Dp(120)), [&](SharedTransitionScope& s) {
            scope = &s;
            for (bool second : { false, true }) {
                auto& st = s.RememberSharedContentState(rt::Key("box"));
                auto m = s.SharedElementWithCallerManagedVisibility({}, st, second == show.Get(), [](auto, auto) { return anim::Tween(500); });
                Box(Paint(second ? SizeMod(m, Dp(110), Dp(110)) : FillMax(m, Axis::Both), Gray()));
            }
            Box(Paint(SizeMod(s.RenderInSharedTransitionScopeOverlay({}, 1), Dp(100), Dp(100)), Color::Black()));
        });
    });
    for (bool value : { true, false }) {
        rule.MainClock().autoAdvance = false;
        show.Set(value);
        for (int i = 0; i < 6; ++i) {
            rule.MainClock().AdvanceTimeBy(100);
            CHECK(rule.TopAt({ 50, 50 }) == Color::Black());
            if (i == 0) CHECK(scope->IsTransitionActive());
        }
        CHECK(!scope->IsTransitionActive());
        rule.MainClock().autoAdvance = true;
        rule.WaitForIdle();
    }
}

TEST(SharedTransitionScopeIsInvalidated) {
    rt::State<int> state(0);
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(Scope100(), [&](SharedTransitionScope& s) {
            // The extra AnimatedContent is required to trigger b/347520198.
            AnimatedContent(rt::Key(1), {}, [&](rt::Key) {
                AnimatedContent(rt::Key(state.Get()), {}, [&](rt::Key k) {
                    auto m = Clickable(TestTag({}, "click-target"), [&, k] { state.Set(k == rt::Key(2) ? 1 : 2); });
                    Box(FillMax(m, Axis::Both), Alignment::TopStart(), false, [&, k, av = AvScope()] {
                        const bool first = k == rt::Key(0);
                        auto& st = s.RememberSharedContentState(rt::Key(first ? "no match" : "matching key"));
                        auto b = s.SharedBounds({}, st, av, FadeIn(anim::Snap()), FadeOut(anim::Snap()));
                        Box(Paint(FillMax(b, Axis::Both), first ? Color::Green() : k == rt::Key(1) ? Color::Red() : Color::Blue()));
                    });
                }, [] { return TogetherWith(FadeIn(anim::Snap()), FadeOut(anim::Snap(500))); });
            });
        });
    });
    CHECK(rule.TopAt({ 50, 50 }) == Color::Green());
    for (Color color : { Color::Blue(), Color::Red() }) {
        rule.MainClock().autoAdvance = false;
        rule.OnNodeWithTag("click-target").PerformClick();
        rule.MainClock().AdvanceTimeByFrame();
        rule.MainClock().AdvanceTimeBy(250);
        CHECK(rule.TopAt({ 50, 50 }) == color);
        rule.MainClock().autoAdvance = true;
        rule.WaitForIdle();
    }
}

TEST(SharedTransitionFoundMatchedElementButNeverMeasured) {
    rt::State<bool> target(true);
    int composed = 0;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout({}, [&](SharedTransitionScope& s) {
            AnimatedContent(rt::Key(int(target.Get())), {}, [&](rt::Key) {
                SubcomposeLayout({}, [&, av = AvScope()](SubcomposeMeasureScope& sub, const Constraints&) {
                    sub.Subcompose(rt::Key(0), [&, av] {
                        ++composed;
                        auto m = s.SharedBounds({}, s.RememberSharedContentState(rt::Key("test")), av);
                        Box(Paint(SizeMod(m, Dp(200), Dp(200)), Color::Red()));
                    });
                    return sub.Layout(200, 200);
                });
                Box(Paint(SizeMod({}, Dp(200), Dp(200)), Color::Black()));
            });
        });
    });
    const int before = composed;
    rule.MainClock().autoAdvance = false;
    target.Set(false);
    rule.Frame();
    rule.WaitForIdle();
    CHECK(before > 0 && composed > before);
    CHECK(!rule.Drew(Color::Red()));
}

TEST(SharedTransitionIntrinsicsQueryComingFromAboveLookaheadRoot) {
    int width = 0;
    Rule rule;
    rule.SetContent([&] {
        auto policy = std::make_shared<ui::LambdaMeasurePolicy>([&](MeasureScope& a, std::span<Measurable* const> children, const Constraints& c) {
            width = children[0]->MaxIntrinsicWidth(c.maxHeight);
            auto& p = children[0]->Measure(c);
            return a.Layout(c.maxWidth, c.maxHeight, [&p](PlacementScope& place) { place.Place(p, 0, 0); });
        });
        Layout({}, policy, [] { SharedTransitionLayout({}, [](SharedTransitionScope& s) { Box(SizeMod(s.SkipToLookaheadSize({}), Dp(100), Dp(100))); }); });
    });
    CHECK_EQ(width, 100);
}
