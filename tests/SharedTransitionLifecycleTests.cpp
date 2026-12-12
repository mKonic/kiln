// SharedTransitionTest: placement, movable content, layer allocation and scope activeness.
#include "DrawInspection.h"
#include "SharedTransitionTest.h"
#include "kiln/foundation/Lazy.h"
#include "kiln/foundation/SharedTransitionInternal.h"
#include "kiln/runtime/SnapshotFlow.h"

using namespace kiln::test::shared;

namespace {
    Modifier Square(Modifier m, float size) { return SizeMod(m, Dp(size), Dp(size)); }
    void ManagedBox(SharedTransitionScope& s, int key, bool visible) {
        Box(s.SharedElementWithCallerManagedVisibility(Square({}, 100), s.RememberSharedContentState(rt::Key(key)), visible));
    }
}

namespace {
    // SharedTransitionTest.assertSharedBoundsScaleToBoundsFade. Vary the two
    // sizes as well so the captured layer bounds identify which layer faded.
    void SharedFade(bool onScaleLayer, bool veil) {
        rt::State<bool> first(true);
        SharedTransitionScope* scope = nullptr;
        Transition<EnterExitState>* fading = nullptr;
        Rule rule;
        rule.SetContent([&] {
            SharedTransitionLayout(Paint(Square({}, 100), Color::White()), [&](SharedTransitionScope& s) {
                scope = &s;
                for (bool incoming : { false, true }) {
                    AnimatedVisibility(first.Get() != incoming, {}, [&, incoming] {
                        const auto linear = anim::Tween(100, 0, anim::Linear());
                        const bool blue = incoming != veil;
                        if (blue) fading = AvScope().transition;
                        auto mode = ResizeMode::ScaleToBounds();
                        mode.fadeOnScaleLayer = onScaleLayer;
                        auto m = s.SharedBounds({}, s.RememberSharedContentState("child"), AvScope(),
                            blue && incoming ? FadeIn(linear) : EnterTransition::None(),
                            blue && !incoming ? FadeOut(linear) + VeilOut(linear, Color::Black()) : ExitTransition::None(),
                            LinearBounds(100), mode);
                        if (blue) m = Paint(m, Color::Blue());
                        Box(Square(m, blue ? 100 : 50));
                    }, EnterTransition::None(), ExitTransition::None());
                }
            });
        });
        CHECK(!scope->IsTransitionActive());
        rule.MainClock().autoAdvance = false;
        first.Set(false);
        WaitActive(rule, *scope);
        bool sampled = false;
        for (int frame = 0; frame < 15 && scope->IsTransitionActive(); ++frame) {
            const float f = float(fading->PlayTimeNanos()) / 100'000'000.f;
            if (f >= .3f && f <= .7f) {
                struct Layers : DrawInspection {
                    std::vector<float> widths;
                    void Layer(const gfx::Matrix&, ui::Rect bounds, float alpha) override {
                        if (alpha < 1) { layerAlphas.push_back(alpha); widths.push_back(bounds.Width()); }
                    }
                } draw;
                draw.Capture(rule);
                CHECK_EQ(draw.layerAlphas.size(), 1u);
                if (!draw.layerAlphas.empty()) {
                    CHECK_NEAR(draw.layerAlphas.front(), veil ? 1 - f : f, .001f);
                    if (onScaleLayer && !veil) CHECK_NEAR(draw.widths.front(), 100.f, .01f);
                    else CHECK(draw.widths.front() < 100 && draw.widths.front() > 50);
                }
                CHECK(std::ranges::any_of(draw.commands, [](const auto& cmd) { return cmd.color == Color::Blue(); }));
                if (veil) CHECK(std::ranges::any_of(draw.commands, [f](const auto& cmd) {
                    return cmd.color.WithAlpha(1) == Color::Black() && std::abs(cmd.color.Alpha() - f) < .01f;
                }));
                sampled = true;
            }
            rule.Frame();
        }
        CHECK(sampled);
    }
}

TEST(SharedTransitionScaleToBoundsFadeUsesEnterLayerByDefault) { SharedFade(false, false); }
TEST(SharedTransitionScaleToBoundsFadeCanUseStableSizeLayer) { SharedFade(true, false); }
TEST(SharedTransitionScaleToBoundsFadeKeepsVeilInsideExitLayer) { SharedFade(true, true); }

TEST(SharedTransitionAddingHiddenCallerManagedElementWithVisibleMatchDoesNotStartTransition) {
    rt::State<bool> showHidden(false);
    std::vector<bool> active;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout({}, [&](SharedTransitionScope& s) {
            rt::Composition::Current()->LaunchedEffect({}, [&] {
                return rt::SnapshotFlow<bool>([&s] { return s.IsTransitionActive(); }).Collect([&](bool v) { active.push_back(v); });
            });
            Column({}, [&] {
                ManagedBox(s, 1, true);
                if (showHidden.Get()) Box(s.SharedElementWithCallerManagedVisibility(Square({}, 50), s.RememberSharedContentState(1), false));
            });
        });
    });
    CHECK(active == std::vector<bool>{ false });
    rule.MainClock().autoAdvance = false;
    showHidden.Set(true);
    for (int i = 0; i < 10; ++i) rule.Frame();
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(active == std::vector<bool>{ false });
}

TEST(SharedTransitionIsTransitionActiveWithoutRemovingSharedElementEntriesInLazy) {
    rt::State<bool> show(false);
    SharedTransitionScope* scope = nullptr;
    LazyListState list;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout({}, [&](SharedTransitionScope& s) {
            scope = &s;
            LazyColumn({}, list, [&](LazyListScope& l) {
                l.Items(3, [&s](int id) {
                    Row(FillMax({}, Axis::Horizontal), [&s, id] {
                        ManagedBox(s, id, false);
                        Spacer(Square({}, 15));
                    });
                });
            });
            if (show.Get()) ManagedBox(s, 1, true);
        });
    });
    CHECK(!scope->IsTransitionActive());
    show.Set(true);
    rule.WaitForIdle();
    CHECK(!scope->IsTransitionActive());
    CHECK_EQ(scope->Root().SharedElementsFor(rt::Key(1))->EnabledEntries().size(), 2u);
}

TEST(SharedTransitionIsTransitionActiveWithSharedElementWithCallerManagedVisibility) {
    rt::State<bool> initial(false), show(false);
    SharedTransitionScope* scope = nullptr;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout({}, [&](SharedTransitionScope& s) {
            scope = &s;
            Row(FillMax({}, Axis::Horizontal), [&] {
                if (initial.Get()) ManagedBox(s, 1, false);
                Spacer(Square({}, 15));
            });
            if (show.Get()) ManagedBox(s, 1, true);
        });
    });
    CHECK(!scope->IsTransitionActive());
    initial.Set(true);
    rule.WaitForIdle();
    CHECK(!scope->IsTransitionActive());
    show.Set(true);
    rule.WaitForIdle();
    CHECK(!scope->IsTransitionActive());
}

namespace {
    void Reattach(bool moveParent) {
        rt::State<bool> show(false);
        SharedTransitionScope* scope = nullptr;
        std::vector<ui::Offset> positions;
        int active = 0;
        Rule rule;
        const auto offset = [] { return OffsetMod({}, [](const Density&) { return IntOffset{ 200, 100 }; }); };
        rule.SetContent([&] {
            SharedTransitionLayout({}, [&](SharedTransitionScope& s) {
                scope = &s;
                auto initial = rt::Composition::Current()->Remember<rt::MovableContent<>>([&] {
                    return rt::MovableContent<>([&] {
                        auto& st = s.RememberSharedContentState(rt::Key(1));
                        auto m = s.SharedElementWithCallerManagedVisibility(moveParent ? Modifier{} : offset(), st, !show.Get());
                        Box(OnGloballyPositioned(Square(m, 200), [&](const LayoutCoordinates& c) {
                            positions.push_back(c.PositionInRoot());
                            if (s.IsTransitionActive()) ++active;
                        }));
                    });
                });
                Box(FillMax({}, Axis::Both), Alignment::TopStart(), false, [&, initial] {
                    if (!show.Get()) {
                        if (moveParent) Box(offset(), Alignment::TopStart(), false, [initial] { initial(); });
                        else initial();
                    } else {
                        initial();
                        ManagedBox(s, 1, true);
                    }
                });
            });
        });
        CHECK(!scope->IsTransitionActive() && !positions.empty());
        for (auto p : positions) CHECK_EQ(p, (ui::Offset{ 200, 100 }));
        CHECK_EQ(active, 0);
        positions.clear();
        show.Set(true);
        rule.WaitForIdle();
        CHECK(std::ranges::count_if(positions, [](ui::Offset p) { return p.x > 0 && p.x < 200 && p.y > 0 && p.y < 100; }) >= 3);
        CHECK(active > 3);
        if (moveParent) CHECK(!positions.empty() && positions.back() == ui::Offset{});
        CHECK(!scope->IsTransitionActive());
    }
}

TEST(SharedTransitionDetachingSharedElementAndReattachingBeforeAnimating) { Reattach(false); }
TEST(SharedTransitionDetachingSharedElementAndReattachingInNewPositionBeforeAnimating) { Reattach(true); }

TEST(SharedTransitionRemoveSharedTransitionLayout) {
    rt::State<bool> remove(false);
    bool outside = false;
    Rule rule;
    rule.SetContent([&] {
        using Movable = rt::MovableContent<SharedTransitionScope*>;
        auto content = rt::Composition::Current()->Remember<Movable>([&] {
            return Movable([&](SharedTransitionScope* s) {
                AnimatedVisibility(true, {}, [&, s] {
                    auto m = FillMax({}, Axis::Both);
                    if (s) m = s->SharedElement(m, s->RememberSharedContentState(rt::Key("test")), AvScope());
                    else outside = true;
                    Box(Square(m, 100));
                });
            });
        });
        if (!remove.Get()) SharedTransitionLayout(FillMax({}, Axis::Both), [content](SharedTransitionScope& s) { content(&s); });
        else content(nullptr);
    });
    CHECK(!outside);
    remove.Set(true);
    rule.WaitForIdle();
    CHECK(outside);
}

namespace {
    void SkipPlacement(bool skipRoot) {
        rt::State<bool> detach(false);
        bool placed = false, composed = false;
        Rule rule;
        const auto skip = [](Modifier m) {
            return LayoutMod(m, [](MeasureScope& s, Measurable& mm, const Constraints& c) {
                auto& p = mm.Measure(c);
                return s.Layout(p.Width(), p.Height());
            });
        };
        rule.SetContent([&] {
            SharedTransitionLayout(skipRoot ? skip(Scope100()) : Scope100(), [&](SharedTransitionScope& s) {
                if (detach.Get()) return;
                AnimatedContent(rt::Key(0), skipRoot ? Modifier{} : skip({}), [&](rt::Key) {
                    composed = true;
                    auto m = s.SharedBounds({}, s.RememberSharedContentState(rt::Key("key")), AvScope(), FadeIn(anim::Tween(500)), FadeOut(anim::Tween(500)));
                    Box(FillMax(OnPlaced(m, [&](const LayoutCoordinates&) { placed = true; }), Axis::Both));
                }, [] { return TogetherWith(FadeIn(anim::Snap()), FadeOut(anim::Snap())); });
            });
        });
        detach.Set(true);
        rule.WaitForIdle();
        CHECK(composed && !placed);
    }
}

TEST(SharedTransitionSkipSharedTransitionPlacement) { SkipPlacement(true); }
TEST(SharedTransitionSkipSharedBoundsModifierPlacement) { SkipPlacement(false); }

TEST(SharedTransitionIsTransitionActiveWhenNoMatch) {
    rt::State<bool> transitioned(false);
    bool disposed = false;
    std::vector<bool> active;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout({}, [&](SharedTransitionScope& s) {
            Box(FillMax({}, Axis::Both), Alignment::TopStart(), false, [&] {
                AnimatedContent(rt::Key(int(transitioned.Get())), {}, [&](rt::Key k) {
                    Box(FillMax({}, Axis::Both), Alignment::TopStart(), false, [&, k, av = AvScope()] {
                        auto m = s.SharedElement({}, s.RememberSharedContentState(k), av);
                        if (k == rt::Key(1)) Box(AlignInBox(Paint(AspectRatio(m, 2), Color::Red()), Alignment::TopCenter()));
                        else {
                            Box(AlignInBox(Paint(SizeMod(m, Dp(200), Dp(300)), Color::Red()), Alignment::BottomEnd()));
                            rt::Composition::Current()->DisposableEffect({}, [&] { return [&] { disposed = true; }; });
                        }
                        active.push_back(s.IsTransitionActive());
                    });
                });
            });
        });
    });
    CHECK(!active.empty());
    rule.MainClock().autoAdvance = false;
    transitioned.Set(true);
    for (int i = 0; i < 30 && !disposed; ++i) rule.MainClock().AdvanceTimeBy(200);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(disposed && std::ranges::find(active, true) == active.end());
}

TEST(SharedTransitionNoLayerWhenConfigDisabled) {
    SharedTransitionScope* scope = nullptr;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout({}, [&](SharedTransitionScope& s) {
            scope = &s;
            Box(FillMax({}, Axis::Both), Alignment::TopStart(), false, [&] {
                SharedContentConfig cfg;
                cfg.isEnabled = [](const auto&) { return false; };
                Box(Square(s.SharedElementWithCallerManagedVisibility({}, s.RememberSharedContentState(rt::Key("box"), cfg), false), 200));
                Box(Square(s.SharedElementWithCallerManagedVisibility({}, s.RememberSharedContentState(rt::Key("box")), true), 100));
            });
        });
    });
    const auto element = scope->Root().SharedElementsFor(rt::Key("box"));
    CHECK_EQ(element->AllEntries().size(), 2u);
    CHECK_EQ(element->EnabledEntries().size(), 1u);
    for (auto* entry : element->AllEntries()) CHECK(!entry->Layer());
}

TEST(SharedTransitionLayerOnlyCreatedForOverlayRenderingEntry) {
    rt::State<bool> show(false);
    SharedTransitionScope* scope = nullptr;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout({}, [&](SharedTransitionScope& s) {
            scope = &s;
            auto outgoing = rt::Composition::Current()->Remember<rt::MovableContent<>>([&] {
                return rt::MovableContent<>([&] {
                    Box(Square(s.SharedElementWithCallerManagedVisibility({}, s.RememberSharedContentState(rt::Key("box")), !show.Get()), 200));
                });
            });
            Box(FillMax({}, Axis::Both), Alignment::TopStart(), false, [&, outgoing] {
                if (!show.Get()) outgoing();
                else {
                    outgoing();
                    Box(Square(s.SharedElementWithCallerManagedVisibility({}, s.RememberSharedContentState(rt::Key("box")), true), 100));
                }
            });
        });
    });
    show.Set(true);
    rule.MainClock().autoAdvance = false;
    for (int i = 0; i < 5; ++i) rule.Frame();
    const auto element = scope->Root().SharedElementsFor(rt::Key("box"));
    CHECK_EQ(element->EnabledEntries().size(), 2u);
    layer::GraphicsLayerPtr incoming;
    for (auto* e : element->EnabledEntries()) {
        if (e->Target()) incoming = e->layer;
        else CHECK(!e->Layer());
    }
    CHECK(incoming && !incoming->IsReleased());
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    show.Set(false);
    rule.WaitForIdle();
    CHECK(incoming && incoming->IsReleased());
}

TEST(SharedTransitionLayerCreatedByOverlayInFirstFrame) {
    rt::State<bool> show(false);
    SharedContentState* target = nullptr;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout({}, [&](SharedTransitionScope& s) {
            Box(FillMax({}, Axis::Both), Alignment::TopStart(), false, [&] {
                auto& first = s.RememberSharedContentState(rt::Key("box"));
                Box(Paint(Square(s.SharedElementWithCallerManagedVisibility({}, first, !show.Get()), 200), Color::Red()));
                target = &s.RememberSharedContentState(rt::Key("box"));
                auto m = DrawWithContent({}, [&](ContentDrawScope& d) { if (!show.Get()) d.DrawContent(); });
                Box(Paint(Square(s.SharedElementWithCallerManagedVisibility(m, *target, show.Get()), 100), Color::Blue()));
            });
        });
    });
    rule.MainClock().autoAdvance = false;
    show.Set(true);
    for (int i = 0; i < 3; ++i) {
        rule.Frame();
        CHECK(target->InternalState()->Layer());
        CHECK(!rule.Drew(Color::Blue()));
    }
}

TEST(SharedTransitionSharedElementRenderedInOverlayAboveOtherContent) {
    rt::State<bool> enabled(false), visible(false);
    SharedTransitionScope* scope = nullptr;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(Scope100(), [&](SharedTransitionScope& s) {
            scope = &s;
            SharedContentConfig cfg;
            cfg.isEnabled = [&](const auto&) { return enabled.Get(); };
            for (bool second : { false, true }) {
                auto& st = s.RememberSharedContentState(rt::Key("box"), cfg);
                Box(Paint(RequiredSize(s.SharedElementWithCallerManagedVisibility({}, st, visible.Get() == second), Dp(100), Dp(100)), Color::Blue()));
            }
            Box(Paint(RequiredSize({}, Dp(50), Dp(50)), Color::Red()));
        });
    });
    const auto element = scope->Root().SharedElementsFor(rt::Key("box"));
    CHECK_EQ(element->AllEntries().size(), 2u);
    for (auto* e : element->AllEntries()) CHECK(!e->Layer());
    CHECK(rule.TopAt({ 25, 25 }) == Color::Red());
    rule.MainClock().autoAdvance = false;
    enabled.Set(true);
    rule.Frame();
    visible.Set(true);
    WaitActive(rule, *scope);
    CHECK(scope->IsTransitionActive());
    CHECK(rule.TopAt({ 25, 25 }) == Color::Blue());
    CHECK(std::ranges::any_of(element->EnabledEntries(), [](auto* e) { return e->Target() && e->Layer(); }));
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
}

TEST(SharedTransitionNoLayerWhenRenderInOverlayDuringTransitionFalse) {
    rt::State<bool> show(false);
    SharedTransitionScope* scope = nullptr;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout({}, [&](SharedTransitionScope& s) {
            scope = &s;
            AnimatedContent(rt::Key(int(show.Get())), {}, [&](rt::Key k) {
                auto m = s.SharedElement({}, s.RememberSharedContentState(rt::Key("box")), AvScope(), {}, PlaceholderSize::ContentSize(), false);
                Box(Square(m, k == rt::Key(1) ? 100 : 200));
            });
        });
    });
    show.Set(true);
    rule.MainClock().autoAdvance = false;
    for (int i = 0; i < 5; ++i) rule.Frame();
    const auto element = scope->Root().SharedElementsFor(rt::Key("box"));
    CHECK_EQ(element->EnabledEntries().size(), 2u);
    for (auto* e : element->EnabledEntries()) CHECK(!e->Layer());
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
}

TEST(SharedTransitionRenderInOverlayFalseWithContainerScaleCalculatesCorrectPosition) {
    rt::State<bool> visible(true);
    SharedTransitionScope* scope = nullptr;
    Transition<EnterExitState>* exit = nullptr;
    ui::Offset position{ -1, -1 };
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(Scope100(), [&](SharedTransitionScope& s) {
            scope = &s;
            AnimatedVisibility(visible.Get(), {}, [&] {
                exit = AvScope().transition;
                auto m = s.SharedElement({}, s.RememberSharedContentState(rt::Key("child")), AvScope(), LinearBounds(100), PlaceholderSize::ContentSize(), false);
                m = OnGloballyPositioned(m, [&](const LayoutCoordinates& c) { position = c.PositionInRoot(); });
                Box(RequiredSize(m, Dp(50), Dp(50)));
            }, EnterTransition::None(), ScaleOut(anim::Tween(100, 0, anim::Linear()), .1f));
            AnimatedVisibility(!visible.Get(), OffsetMod({}, Dp(25), Dp(25)), [&] {
                auto m = s.SharedElement({}, s.RememberSharedContentState(rt::Key("child")), AvScope(), LinearBounds(100));
                Box(RequiredSize(m, Dp(50), Dp(50)));
            }, FadeIn(anim::Tween(100, 0, anim::Linear())), ExitTransition::None());
        });
    });
    CHECK(!scope->IsTransitionActive());
    rule.MainClock().autoAdvance = false;
    visible.Set(false);
    WaitActive(rule, *scope);
    CHECK(scope->IsTransitionActive());
    for (int i = 0; i < 30 && scope->IsTransitionActive(); ++i) {
        const float expected = 25 * std::clamp(float(exit->PlayTimeNanos()) / 100'000'000, 0.f, 1.f);
        CHECK(NearOffset(position, { expected, expected }, 2));
        rule.Frame();
    }
    CHECK(!scope->IsTransitionActive());
}

namespace {
    struct ActiveCase {
        rt::State<bool> expanded{ false }, hasElement{ true }, enabled{ true };
        SharedTransitionScope* scope = nullptr;
        Rule rule;
        explicit ActiveCase(bool multiple, bool disabled = false) {
            enabled.Set(!disabled);
            rule.SetContent([this, multiple] {
                SharedTransitionLayout({}, [this, multiple](SharedTransitionScope& s) {
                    scope = &s;
                    const int ms = multiple ? 300 : 500;
                    for (bool big : { false, true }) {
                        AnimatedVisibility(expanded.Get() == big, {}, [this, &s, multiple, ms, big] {
                            if (!hasElement.Get()) return;
                            const auto box = [this, &s, ms, big, av = AvScope()](const char* key) {
                                SharedContentConfig cfg;
                                if (!big) cfg.isEnabled = [this](const auto&) { return enabled.Get(); };
                                auto m = s.SharedElement({}, s.RememberSharedContentState(rt::Key(key), cfg), av, LinearBounds(ms));
                                const Dp d(big ? 100 : 40);
                                Box(RequiredSize(m, d, d));
                            };
                            if (multiple) Column({}, [box] { box("first"); box("second"); });
                            else box("box");
                        }, FadeIn(anim::Tween(ms, 0, anim::Linear())), FadeOut(anim::Tween(ms, 0, anim::Linear())), rt::Key(int(big)));
                    }
                });
            });
            CHECK(!scope->IsTransitionActive());
        }
        void Toggle(int time, bool expected) {
            rule.MainClock().autoAdvance = false;
            expanded.Set(!expanded.Peek());
            rule.MainClock().AdvanceTimeBy(time);
            rule.WaitForIdle();
            CHECK_EQ(scope->IsTransitionActive(), expected);
        }
        void Finish() {
            rule.MainClock().autoAdvance = true;
            rule.WaitForIdle();
            CHECK(!scope->IsTransitionActive());
        }
    };
}

TEST(SharedTransitionIsTransitionActiveLifecycleMultipleEntries) {
    ActiveCase c(true);
    c.Toggle(100, true);
    c.Finish();
}

TEST(SharedTransitionIsTransitionActiveModifierRemovedMidTransition) {
    ActiveCase c(false);
    c.Toggle(150, true);
    c.hasElement.Set(false);
    c.rule.Frame();
    CHECK(!c.scope->IsTransitionActive());
}

TEST(SharedTransitionIsTransitionActiveConfigDisabledEntry) {
    ActiveCase c(false, true);
    c.Toggle(150, false);
    c.Finish();
    c.enabled.Set(true);
    c.rule.WaitForIdle();
    c.Toggle(150, true);
    c.Finish();
}
