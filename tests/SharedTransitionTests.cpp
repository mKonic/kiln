#include "SharedTransitionTest.h"

using namespace kiln::test::shared;

namespace {
    // transitionInterruption(SelfManagedVisibility): cat 200 and dog 50 in a column, swapping
    // places in a row; positions/sizes [0..1] are the column's, [2..3] the row's.
    struct Interruption {
        rt::State<bool> visible{ true };
        ui::Offset positions[4]{};
        IntSize sizes[4]{ { -1, -1 }, { -1, -1 }, {}, {} };
        SharedTransitionScope* scope = nullptr;
        void Compose(bool callerManaged) {
            auto self = this;
            SharedTransitionLayout(Modifier{}, [self, callerManaged](SharedTransitionScope& s) {
                self->scope = &s;
                const auto element = [self, &s, callerManaged](const char* key, bool visible, int i, float px, bool bounds) {
                    auto& st = s.RememberSharedContentState(rt::Key(key));
                    Modifier m;
                    if (callerManaged) {
                        m = bounds ? s.SharedBoundsWithCallerManagedVisibility(Modifier{}, st, visible, LinearBounds(500))
                                   : s.SharedElementWithCallerManagedVisibility(Modifier{}, st, visible, LinearBounds(500));
                    } else {
                        m = bounds ? s.SharedBounds(Modifier{}, st, AvScope(), std::nullopt, std::nullopt, LinearBounds(500))
                                   : s.SharedElement(Modifier{}, st, AvScope(), LinearBounds(500));
                    }
                    Box(SizeMod(Positioned(std::move(m), self->positions[i], self->sizes[i]), Dp(px), Dp(px)));
                };
                const bool v = self->visible.Get();
                const auto column = [element, v] {
                    Column(Modifier{}, [element, v] {
                        element("cat", v, 0, 200, false);
                        element("dog", v, 1, 50, true);
                    });
                };
                const auto row = [element, v] {
                    Row(Modifier{}, [element, v] {
                        element("dog", !v, 2, 50, false);
                        element("cat", !v, 3, 200, true);
                    });
                };
                if (callerManaged) {
                    column();
                    row();
                } else {
                    AnimatedVisibility(v, Modifier{}, column);
                    AnimatedVisibility(!v, Modifier{}, row);
                }
            });
        }
    };
    // Upstream asserts after each frame, or (self-managed) before advancing it.
    void CheckInterruption(Rule& rule, Interruption& k, bool assertBeforeFrame = false) {
        rule.WaitForIdle();
        CHECK(!k.scope->IsTransitionActive());
        CHECK(k.sizes[0] == (IntSize{ 200, 200 }));
        CHECK(k.sizes[1] == (IntSize{ 50, 50 }));
        CHECK(k.positions[0] == (ui::Offset{ 0, 0 }));
        CHECK(k.positions[1] == (ui::Offset{ 0, 200 }));
        rule.MainClock().autoAdvance = false;
        k.visible.Set(false);
        for (int i = 0; i < 20; ++i) rule.Frame();
        CHECK(NearOffset(k.positions[0], k.positions[3], 5));
        CHECK(NearOffset(k.positions[1], k.positions[2], 5));
        CHECK(NearSize(k.sizes[0], k.sizes[3], 5));
        CHECK(NearSize(k.sizes[1], k.sizes[2], 5));
        CHECK(k.scope->IsTransitionActive());
        // Interrupt.
        k.visible.Set(true);
        IntSize lastSizes[4];
        ui::Offset lastPositions[4];
        std::copy(std::begin(k.sizes), std::end(k.sizes), lastSizes);
        std::copy(std::begin(k.positions), std::end(k.positions), lastPositions);
        bool ok = true;
        int frames = 0;
        while (k.scope->IsTransitionActive() && frames++ < 200) {
            if (!assertBeforeFrame) rule.Frame();
            ok = ok && NearOffset(k.positions[0], k.positions[3], 5) && NearOffset(k.positions[1], k.positions[2], 5);
            ok = ok && NearSize(k.sizes[0], k.sizes[3], 5) && NearSize(k.sizes[1], k.sizes[2], 5);
            // The cat grows and the dog shrinks from the point of interruption, continuously.
            ok = ok && k.sizes[0].width >= lastSizes[0].width && k.sizes[0].height >= lastSizes[0].height && NearSize(k.sizes[0], lastSizes[0], 10);
            ok = ok && k.sizes[1].width <= lastSizes[1].width && k.sizes[1].height <= lastSizes[1].height && NearSize(k.sizes[1], lastSizes[1], 10);
            ok = ok && NearOffset(k.positions[0], lastPositions[0], 20) && NearOffset(k.positions[1], lastPositions[1], 40);
            ok = ok && k.positions[0].y == 0 && k.positions[1].x == 0;
            std::copy(std::begin(k.sizes), std::end(k.sizes), lastSizes);
            std::copy(std::begin(k.positions), std::end(k.positions), lastPositions);
            if (assertBeforeFrame) rule.Frame();
        }
        CHECK(ok);
        CHECK(!k.scope->IsTransitionActive());
        CHECK(k.sizes[0] == (IntSize{ 200, 200 }));
        CHECK(k.sizes[1] == (IntSize{ 50, 50 }));
        CHECK(k.positions[0] == (ui::Offset{ 0, 0 }));
        CHECK(k.positions[1] == (ui::Offset{ 0, 200 }));
    }
}

TEST(SharedTransitionInterruption) {
    Interruption k;
    Rule rule;
    rule.SetContent([&] { k.Compose(false); });
    CheckInterruption(rule, k);
}

TEST(SharedTransitionInterruptionSelfManagedVisibility) {
    Interruption k;
    Rule rule;
    rule.SetContent([&] { k.Compose(true); });
    CheckInterruption(rule, k, true);
}

TEST(SharedTransitionKeyMatch) {
    std::set<SharedContentState*> set;
    rt::State<bool> showRow(false), visible(true);
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(Modifier{}, [&](SharedTransitionScope& s) {
            const auto four = [&s, &set](bool v, float px) {
                const rt::Key keys[] = { rt::Key("key1"), rt::Key(std::int64_t(2)), rt::Key("cat"), rt::Key("unit") };
                for (int i = 0; i < 4; ++i) {
                    auto& st = s.RememberSharedContentState(keys[i]);
                    set.insert(&st);
                    Modifier m = i < 2 ? s.SharedElementWithCallerManagedVisibility(Modifier{}, st, v) : s.SharedBoundsWithCallerManagedVisibility(Modifier{}, st, v);
                    Box(SizeMod(std::move(m), Dp(px), Dp(px)));
                }
            };
            const bool v = visible.Get();
            Column(Modifier{}, [four, v] { four(v, 200); });
            if (showRow.Get()) Row(Modifier{}, [four, v] { four(!v, 50); });
        });
    });
    rule.WaitForIdle();
    CHECK_EQ(set.size(), 4u);
    for (auto* s : set) CHECK(!s->IsMatchFound());
    showRow.Set(true);
    rule.WaitForIdle();
    CHECK_EQ(set.size(), 8u);
    for (auto* s : set) CHECK(s->IsMatchFound());
    visible.Set(false);
    rule.WaitForIdle();
    for (auto* s : set) CHECK(s->IsMatchFound());
    set.clear();
    showRow.Set(false);
    rule.WaitForIdle();
    CHECK_EQ(set.size(), 4u);
    for (auto* s : set) CHECK(!s->IsMatchFound());
}

namespace {
    rt::Task<> AnimateSeekable(SeekableTransitionState<std::uint64_t>* s, std::uint64_t target) { co_await s->AnimateTo(target); }
}

TEST(SharedTransitionMatchFoundUpdatedPromptly) {
    std::set<SharedContentState*> set;
    SeekableTransitionState<std::uint64_t> seekable(1);
    rt::State<std::uint64_t> target(1);
    bool firstFrame = true;
    Rule rule;
    rule.SetContent([&] {
        auto* sp = &seekable;
        const std::uint64_t to = target.Get();
        rt::Composition::Current()->LaunchedEffect(rt::Keys(to), [sp, to]() -> rt::Task<> {
            if (sp->CurrentState() != to) return AnimateSeekable(sp, to);
            return [] () -> rt::Task<> { co_return; }();
        });
        auto& transition = UpdateTransition(seekable);
        SharedTransitionLayout(Modifier{}, [&](SharedTransitionScope& s) {
            auto& state1 = s.RememberSharedContentState(rt::Key("key1"));
            auto& state2 = s.RememberSharedContentState(rt::Key("key1"));
            SharedContentState* s1 = &state1;
            SharedContentState* s2 = &state2;
            AnimatedContent(transition, Modifier{}, [&s, &set, &firstFrame, s1, s2](rt::Key k) {
                auto* c = rt::Composition::Current();
                if (k.value == 1 || k.value == 2) {
                    SharedContentState* st = k.value == 1 ? s1 : s2;
                    const float px = k.value == 1 ? 200 : 600;
                    Box(SizeMod(s.SharedElement(Modifier{}, *st, AvScope()), Dp(px), Dp(px)), Alignment::TopStart(), false, [c, st, &set] {
                        c->DisposableEffect(rt::Keys(), [st, &set] {
                            set.insert(st);
                            return [st, &set] { set.erase(st); };
                        });
                    });
                } else {
                    Box(SizeMod(Modifier{}, Dp(200), Dp(200)), Alignment::TopStart(), false, [&firstFrame] { firstFrame = false; });
                }
            });
        });
    });
    rule.WaitForIdle();
    CHECK_EQ(set.size(), 1u);
    for (auto* s : set) CHECK(!s->IsMatchFound());
    rule.RunOnIdle([&] { target.Set(2); });
    rule.WaitUntil([&] { return set.size() == 2; });
    for (int i = 0; i < 5; ++i) rule.MainClock().AdvanceTimeByFrame();
    CHECK_EQ(set.size(), 2u);
    for (auto* s : set) CHECK(s->IsMatchFound());
    target.Set(3);
    rule.WaitUntil([&] { return !firstFrame; });
    CHECK_EQ(set.size(), 2u);
    for (auto* s : set) CHECK(!s->IsMatchFound());
    rule.MainClock().AdvanceTimeBy(50000);
}

namespace {
    // testBothContentShowing / testObserverScopeClearedAfterDisposing / testOnlyVisible...:
    // two AnimatedVisibility with no transitions of their own, red on the left half of the
    // incoming one and blue on the right half of the outgoing one.
    void Halves(SharedTransitionScope& s, bool visible, bool element, bool fadeVisible, Transition<EnterExitState>** enterT = nullptr,
                Transition<EnterExitState>** exitT = nullptr) {
        const auto half = [&s, element](Color c, Alignment a, Transition<EnterExitState>** out) {
            if (out) *out = AvScope().transition;
            auto& st = s.RememberSharedContentState(rt::Key("test"));
            Modifier m = element ? s.SharedElement(Modifier{}, st, AvScope())
                                 : s.SharedBounds(Modifier{}, st, AvScope(), FadeIn(anim::Tween(100, 0, anim::Linear())), FadeOut(anim::Tween(100, 0, anim::Linear())));
            Box(FillMax(std::move(m), Axis::Both), Alignment::TopStart(), false, [c, a] {
                Box(AlignInBox(Paint(FillMax(FillMax(Modifier{}, Axis::Vertical), Axis::Horizontal, 0.5f), c), a));
            });
        };
        AnimatedVisibility(visible, Modifier{}, [half, enterT] { half(Color::Red(), Alignment::CenterStart(), enterT); },
                           fadeVisible ? FadeIn(anim::Tween(100, 0, anim::Linear())) : EnterTransition::None(),
                           fadeVisible ? FadeOut(anim::Tween(100, 0, anim::Linear())) : ExitTransition::None());
        AnimatedVisibility(!visible, Modifier{}, [half, exitT] { half(Color::Blue(), Alignment::CenterEnd(), exitT); }, EnterTransition::None(),
                           ExitTransition::None());
    }
}

TEST(SharedTransitionBothContentShowing) {
    rt::State<bool> visible(false);
    SharedTransitionScope* scope = nullptr;
    Transition<EnterExitState>* enterT = nullptr;
    Transition<EnterExitState>* exitT = nullptr;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(Scope100(), [&](SharedTransitionScope& s) {
            scope = &s;
            Halves(s, visible.Get(), false, false, &enterT, &exitT);
        });
    });
    rule.WaitForIdle();
    CHECK(!scope->IsTransitionActive());
    rule.MainClock().autoAdvance = false;
    visible.Set(true);
    int frames = 0;
    while (!scope->IsTransitionActive() && frames++ < 50) rule.Frame();
    // Shared bounds: both contents draw in their halves, red fading in and blue out (a layer
    // at alpha 0 draws nothing here, white in upstream's pixels).
    bool both = true;
    frames = 0;
    while (scope->IsTransitionActive() && frames++ < 50) {
        const float fraction = std::clamp(float(exitT->PlayTimeNanos() / 1'000'000) / 100.0f, 0.0f, 1.0f);
        const float enterFraction = std::clamp(float(enterT->PlayTimeNanos() / 1'000'000) / 100.0f, 0.0f, 1.0f);
        const auto red = rule.TopAt({ 25, 50 }), blue = rule.TopAt({ 75, 50 });
        if (enterFraction > 0) both = both && red == Color::Red();
        else both = both && (!red || red == Color::Red());
        if (fraction < 1) both = both && blue == Color::Blue();
        else both = both && (!blue || blue == Color::Blue());
        rule.Frame();
    }
    CHECK(both);
}

TEST(SharedTransitionObserverScopeClearedAfterDisposing) {
    rt::State<bool> visible(false), shouldDispose(false);
    SharedTransitionScope* scope = nullptr;
    Rule rule;
    rule.SetContent([&] {
        if (shouldDispose.Get()) return;
        SharedTransitionLayout(Scope100(), [&](SharedTransitionScope& s) {
            scope = &s;
            Halves(s, visible.Get(), false, false);
        });
    });
    rule.WaitForIdle();
    CHECK(!scope->IsTransitionActive());
    visible.Set(true);
    rule.WaitForIdle();
    shouldDispose.Set(true);
    rule.WaitForIdle();
    CHECK(!rule.Drew(Color::Red()) && !rule.Drew(Color::Blue()));
}

TEST(SharedTransitionOnlyVisibleContentShowingInSharedElement) {
    rt::State<bool> visible(false);
    SharedTransitionScope* scope = nullptr;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(Scope100(), [&](SharedTransitionScope& s) {
            scope = &s;
            Halves(s, visible.Get(), true, true);
        });
    });
    rule.WaitForIdle();
    CHECK(!scope->IsTransitionActive());
    CHECK(!rule.TopAt({ 25, 50 }).has_value());
    CHECK(rule.TopAt({ 75, 50 }) == Color::Blue());
    rule.MainClock().autoAdvance = false;
    visible.Set(true);
    int frames = 0;
    while (!scope->IsTransitionActive() && frames++ < 50) rule.Frame();
    // Only the visible (incoming) content draws in a shared element.
    bool onlyRed = true;
    frames = 0;
    while (scope->IsTransitionActive() && frames++ < 50) {
        onlyRed = onlyRed && rule.TopAt({ 25, 50 }) == Color::Red() && !rule.TopAt({ 75, 50 }).has_value();
        rule.Frame();
    }
    CHECK(onlyRed);
}

TEST(SharedTransitionBoundsTransform) {
    SharedTransitionScope* scope = nullptr;
    rt::State<bool> visible(true);
    IntSize parentSize, childSize;
    ui::Offset parentPosition, childPosition;
    Transition<EnterExitState>* exitTransition = nullptr;
    bool sameBounds = true;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(RequiredSize(Modifier{}, Dp(100), Dp(100)), [&](SharedTransitionScope& s) {
            scope = &s;
            AnimatedVisibility(visible.Get(), Modifier{}, [&] {
                auto& st = s.RememberSharedContentState(rt::Key("test"));
                Box(FillMax(s.SharedBounds(Modifier{}, st, AvScope()), Axis::Both), Alignment::Center(), false, [&] {
                    auto& child = s.RememberSharedContentState(rt::Key("child"));
                    Box(s.SharedElement(FillMax(Modifier{}, Axis::Both, 0.5f), child, AvScope()));
                });
            }, EnterTransition::None(), ExitTransition::None());
            AnimatedVisibility(!visible.Get(), OffsetMod(FillMax(Modifier{}, Axis::Both, 0.5f), Dp(25), Dp(25)), [&] {
                exitTransition = AvScope().transition;
                auto& st = s.RememberSharedContentState(rt::Key("test"));
                Box(Positioned(s.SharedBounds(OffsetMod(Modifier{}, Dp(20), Dp(0)), st, AvScope(), FadeIn(), FadeOut(), LinearBounds(100),
                                              ResizeMode::RemeasureToBounds()),
                               parentPosition, parentSize),
                    Alignment::TopStart(), false, [&] {
                        auto& child = s.RememberSharedContentState(rt::Key("child"));
                        Box(Paint(FillMax(Positioned(s.SharedElement(OffsetMod(Modifier{}, Dp(-20), Dp(0)), child, AvScope(),
                                                                     [&sameBounds](const ui::Rect& a, const ui::Rect& b) {
                                                                         sameBounds = sameBounds && a == b;
                                                                         return anim::Spring();
                                                                     }),
                                                     childPosition, childSize),
                                          Axis::Both),
                                  Color::Blue()));
                    });
            }, FadeIn(anim::Tween(100)), ExitTransition::None());
        });
    });
    rule.WaitForIdle();
    CHECK(!scope->IsTransitionActive());
    rule.MainClock().autoAdvance = false;
    visible.Set(false);
    int frames = 0;
    while (!scope->IsTransitionActive() && frames++ < 50) rule.Frame();
    bool ok = true;
    frames = 0;
    while (scope->IsTransitionActive() && frames++ < 100) {
        // (100, 100) -> (50, 50); (0, 0) -> (45, 25).
        const float fraction = std::clamp(float(exitTransition->PlayTimeNanos() / 1'000'000) / 100.0f, 0.0f, 1.0f);
        const int expected = int(std::lround(50 * fraction + 100 * (1 - fraction)));
        ok = ok && NearSize(parentSize, { expected, expected }, 3) && NearOffset(parentPosition, { 45 * fraction, 25 * fraction }, 3);
        // The child holds in place throughout.
        ok = ok && childSize == (IntSize{ 50, 50 }) && childPosition == (ui::Offset{ 25, 25 });
        rule.Frame();
    }
    CHECK(ok);
    CHECK(sameBounds);
}

TEST(SharedTransitionPlaceholderSize) {
    SharedTransitionScope* scope = nullptr;
    rt::State<bool> visible(true);
    IntSize parent1Size, parent2Size;
    rt::State<IntSize> expectedSize(IntSize{});
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(RequiredSize(Modifier{}, Dp(100), Dp(100)), [&](SharedTransitionScope& s) {
            scope = &s;
            AnimatedVisibility(visible.Get(), Modifier{}, [&] {
                Box(OnGloballyPositioned(WrapContent(FillMax(Modifier{}, Axis::Both), Axis::Both), [&](const LayoutCoordinates& c) { parent1Size = c.Size(); }),
                    Alignment::Center(), false, [&] {
                        auto& child = s.RememberSharedContentState(rt::Key("child"));
                        Box(FillMax(s.SharedElement(Modifier{}, child, AvScope()), Axis::Both, 0.5f));
                    });
            }, EnterTransition::None(), ExitTransition::None());
            AnimatedVisibility(!visible.Get(), Modifier{}, [&] {
                auto& child = s.RememberSharedContentState(rt::Key("child"));
                PlaceholderSize placeholder{ [&expectedSize](IntSize, IntSize) { return expectedSize.Get(); } };
                Box(Paint(FillMax(s.SharedElement(OffsetMod(OnGloballyPositioned(Modifier{}, [&](const LayoutCoordinates& c) { parent2Size = c.Size(); }), Dp(-20), Dp(0)),
                                                  child, AvScope(), {}, placeholder),
                                  Axis::Both),
                          Color::Blue()));
            }, FadeIn(anim::Tween(100)), ExitTransition::None());
        });
    });
    rule.WaitForIdle();
    CHECK(!scope->IsTransitionActive());
    rule.MainClock().autoAdvance = false;
    visible.Set(false);
    int frames = 0;
    bool ok = true;
    std::uint32_t seed = 7;
    frames = 0;
    while (scope->IsTransitionActive() && frames++ < 100) {
        ok = ok && parent1Size == (IntSize{ 50, 50 }) && parent2Size == expectedSize.Peek();
        seed = seed * 1664525u + 1013904223u;
        expectedSize.Set({ int(seed >> 8) % 100, int(seed >> 20) % 100 });
        rule.Frame();
    }
    CHECK(ok);
}

namespace {
    struct CircleClip {
        static OverlayClipPtr Make(SharedTransitionScope& s) { return s.MakeOverlayClip(CircleShape()); }
    };
}

TEST(SharedTransitionOverlayClip) {
    SharedTransitionScope* scope = nullptr;
    SharedContentState* clipped = nullptr;
    rt::State<bool> visible(true);
    IntSize size{ -1, -1 };
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(Scope100(), [&](SharedTransitionScope& s) {
            scope = &s;
            AnimatedVisibility(visible.Get(), Modifier{}, [&] {
                auto& st = s.RememberSharedContentState(rt::Key("child"));
                Box(FillMax(s.SharedElement(Modifier{}, st, AvScope(), LinearBounds(100)), Axis::Both));
            }, EnterTransition::None(), ExitTransition::None());
            AnimatedVisibility(!visible.Get(), FillMax(Modifier{}, Axis::Both), [&] {
                auto& st = s.RememberSharedContentState(rt::Key("child"));
                clipped = &st;
                Box(Paint(OnGloballyPositioned(s.SharedElement(FillMax(Modifier{}, Axis::Both, 0.5f), st, AvScope(), LinearBounds(100),
                                                               PlaceholderSize::ContentSize(), true, 0, CircleClip::Make(s)),
                                               [&](const LayoutCoordinates& c) { size = c.Size(); }),
                          Color::Blue()));
            }, FadeIn(anim::Tween(100)), ExitTransition::None());
        });
    });
    rule.WaitForIdle();
    CHECK(!scope->IsTransitionActive());
    CHECK(rule.Draws().empty());
    rule.MainClock().autoAdvance = false;
    visible.Set(false);
    WaitActive(rule, *scope);
    // The overlay clips the blue to a circle at its animated bounds (the clip itself is not
    // probed: its path is).
    bool ok = true;
    int frames = 0;
    while (scope->IsTransitionActive() && frames++ < 50) {
        const auto clip = clipped->ClipPathInOverlay();
        const auto blue = RectOf(rule.Draws(), Color::Blue());
        ok = ok && clip && blue && NearRect(clip->Bounds(), *blue, 1) && Near(clip->Bounds().Width(), float(size.width), 1);
        rule.Frame();
    }
    CHECK(ok);
}

TEST(SharedTransitionOverlayClipInheritedByChildren) {
    SharedTransitionScope* scope = nullptr;
    SharedContentState* parent = nullptr;
    SharedContentState* child = nullptr;
    rt::State<bool> visible(true);
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(Scope100(), [&](SharedTransitionScope& s) {
            scope = &s;
            AnimatedVisibility(visible.Get(), Modifier{}, [&] {
                auto& st = s.RememberSharedContentState(rt::Key("test"));
                Box(FillMax(s.SharedBounds(Modifier{}, st, AvScope()), Axis::Both), Alignment::TopStart(), false, [&] {
                    auto& c = s.RememberSharedContentState(rt::Key("child"));
                    Box(AlignInBox(FillMax(FillMax(s.SharedElement(Modifier{}, c, AvScope()), Axis::Vertical), Axis::Horizontal, 0.5f), Alignment::CenterStart()));
                });
            }, EnterTransition::None(), ExitTransition::None());
            AnimatedVisibility(!visible.Get(), Modifier{}, [&] {
                auto& st = s.RememberSharedContentState(rt::Key("test"));
                parent = &st;
                Box(FillMax(s.SharedBounds(Modifier{}, st, AvScope(), std::nullopt, std::nullopt, {}, std::nullopt, PlaceholderSize::ContentSize(), true, 0,
                                           CircleClip::Make(s)),
                            Axis::Both),
                    Alignment::TopStart(), false, [&] {
                        auto& c = s.RememberSharedContentState(rt::Key("child"));
                        child = &c;
                        Box(Paint(AlignInBox(FillMax(FillMax(s.SharedElement(Modifier{}, c, AvScope()), Axis::Vertical), Axis::Horizontal, 0.5f),
                                             Alignment::CenterStart()),
                                  Color::Blue()));
                    });
            }, FadeIn(anim::Tween(100)), ExitTransition::None());
        });
    });
    rule.WaitForIdle();
    CHECK(!scope->IsTransitionActive());
    rule.MainClock().autoAdvance = false;
    visible.Set(false);
    WaitActive(rule, *scope);
    // The child inherits its parent's circle (ParentClip), the scope-sized circle.
    bool ok = true;
    int frames = 0;
    while (scope->IsTransitionActive() && frames++ < 50) {
        const auto p = parent->ClipPathInOverlay(), c = child->ClipPathInOverlay();
        ok = ok && p && c && NearRect(p->Bounds(), c->Bounds(), 0.01f) && NearRect(p->Bounds(), { 0, 0, 100, 100 }, 1);
        ok = ok && rule.TopAt({ 25, 50 }) == Color::Blue();
        rule.Frame();
    }
    CHECK(ok);
}

TEST(SharedTransitionRenderInOverlayEqualsFalse) {
    SharedTransitionScope* scope = nullptr;
    rt::State<bool> visible(true);
    Transition<EnterExitState>* exitT = nullptr;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(Scope100(), [&](SharedTransitionScope& s) {
            scope = &s;
            AnimatedVisibility(visible.Get(), Modifier{}, [&] {
                auto& st = s.RememberSharedContentState(rt::Key("child"));
                Box(FillMax(Paint(s.SharedElement(Modifier{}, st, AvScope()), Color::Red()), Axis::Both));
            }, EnterTransition::None(), ExitTransition::None());
            AnimatedVisibility(!visible.Get(), Modifier{}, [&] {
                exitT = AvScope().transition;
                auto& st = s.RememberSharedContentState(rt::Key("child"));
                Box(FillMax(Paint(s.SharedElement(Modifier{}, st, AvScope(), {}, PlaceholderSize::ContentSize(), false), Color::Blue()), Axis::Both));
            }, FadeIn(anim::Tween(100, 0, anim::Linear())), ExitTransition::None());
        });
    });
    rule.WaitForIdle();
    CHECK(!scope->IsTransitionActive());
    CHECK(rule.TopAt({ 50, 50 }) == Color::Red());
    rule.MainClock().autoAdvance = false;
    visible.Set(false);
    WaitActive(rule, *scope);
    // Only the blue (fading in, in place) draws; the red shared element is not visible.
    bool ok = true;
    int frames = 0;
    while (scope->IsTransitionActive() && frames++ < 50) {
        const float fraction = std::clamp(float(exitT->PlayTimeNanos() / 1'000'000) / 100.0f, 0.0f, 1.0f);
        const auto draws = rule.Draws();
        ok = ok && LastIndex(draws, Color::Red()) < 0;
        if (fraction > 0) ok = ok && rule.TopAt({ 50, 50 }) == Color::Blue();
        rule.Frame();
    }
    CHECK(ok);
}

TEST(SharedTransitionZIndexInOverlay) {
    SharedTransitionScope* scope = nullptr;
    rt::State<bool> visible(true);
    rt::State<float> greenZ(0), redZ(0), blueZ(0);
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(Scope100(), [&](SharedTransitionScope& s) {
            scope = &s;
            Box(FillMax(Paint(s.RenderInSharedTransitionScopeOverlay(Modifier{}, greenZ.Get()), Color::Green()), Axis::Both));
            AnimatedVisibility(visible.Get(), Modifier{}, [&] {
                auto& st = s.RememberSharedContentState(rt::Key("child"));
                Box(FillMax(Paint(s.SharedBounds(Modifier{}, st, AvScope(), EnterTransition::None(), ExitTransition::None(), {}, std::nullopt,
                                                 PlaceholderSize::ContentSize(), true, redZ.Get()),
                                  Color::Red()),
                            Axis::Both));
            }, EnterTransition::None(), FadeOut(anim::Tween(100, 0, anim::Linear())));
            AnimatedVisibility(!visible.Get(), Modifier{}, [&] {
                auto& st = s.RememberSharedContentState(rt::Key("child"));
                Box(FillMax(Paint(s.SharedBounds(Modifier{}, st, AvScope(), EnterTransition::None(), ExitTransition::None(), {}, std::nullopt,
                                                 PlaceholderSize::ContentSize(), true, blueZ.Get()),
                                  Color::Blue()),
                            Axis::Both));
            }, FadeIn(anim::Tween(100, 0, anim::Linear())), ExitTransition::None());
        });
    });
    rule.WaitForIdle();
    CHECK(!scope->IsTransitionActive());
    CHECK(rule.TopAt({ 50, 50 }) == Color::Red());
    rule.MainClock().autoAdvance = false;
    visible.Set(false);
    greenZ.Set(0);
    redZ.Set(0);
    blueZ.Set(1);
    Color expected = Color::Blue();
    int i = 0;
    WaitActive(rule, *scope);
    bool ok = true;
    int frames = 0;
    while (scope->IsTransitionActive() && frames++ < 50) {
        ok = ok && rule.TopAt({ 50, 50 }) == expected;
        greenZ.Set(float(i));
        redZ.Set(float(i));
        blueZ.Set(float(i));
        if (i == 0) { redZ.Set(i + 1.0f); expected = Color::Red(); }
        else if (i == 1) { greenZ.Set(i + 1.0f); expected = Color::Green(); }
        else { blueZ.Set(i + 1.0f); expected = Color::Blue(); }
        i = (i + 1) % 3;
        rule.Frame();
    }
    CHECK(ok);
}

TEST(SharedTransitionSkipToLookahead) {
    SharedTransitionScope* scope = nullptr;
    rt::State<bool> visible(true);
    std::optional<IntSize> size;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(Scope100(), [&](SharedTransitionScope& s) {
            scope = &s;
            AnimatedVisibility(visible.Get(), Modifier{}, [&] {
                auto& st = s.RememberSharedContentState(rt::Key("child"));
                Box(FillMax(s.SharedElement(Modifier{}, st, AvScope(), LinearBounds(100)), Axis::Both));
            }, EnterTransition::None(), ExitTransition::None());
            AnimatedVisibility(!visible.Get(), FillMax(Modifier{}, Axis::Both), [&] {
                auto& st = s.RememberSharedContentState(rt::Key("child"));
                Box(Paint(OnGloballyPositioned(s.SkipToLookaheadSize(s.SharedElement(Padding(Modifier{}, Dp(25)), st, AvScope(), LinearBounds(100),
                                                                                     PlaceholderSize::ContentSize(), true, 0, CircleClip::Make(s))),
                                               [&](const LayoutCoordinates& c) { size = c.Size(); }),
                          Color::Blue()));
            }, FadeIn(anim::Tween(100)), ExitTransition::None());
        });
    });
    rule.WaitForIdle();
    CHECK(!scope->IsTransitionActive());
    CHECK(!size.has_value());
    rule.MainClock().autoAdvance = false;
    visible.Set(false);
    WaitActive(rule, *scope);
    bool ok = true;
    int frames = 0;
    while (scope->IsTransitionActive() && frames++ < 50) {
        ok = ok && size == (IntSize{ 50, 50 });
        rule.Frame();
    }
    CHECK(ok);
}

TEST(SharedTransitionRenderInOverlay) {
    SharedTransitionScope* scope = nullptr;
    rt::State<bool> visible(true);
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(Scope100(), [&](SharedTransitionScope& s) {
            scope = &s;
            Box(FillMax(Paint(s.RenderInSharedTransitionScopeOverlay(Modifier{}, 1), Color::Green()), Axis::Both));
            AnimatedVisibility(visible.Get(), Modifier{}, [&] {
                Box(WrapContent(FillMax(Modifier{}, Axis::Both), Axis::Both, Alignment::BottomEnd()), Alignment::TopStart(), false, [&] {
                    auto& st = s.RememberSharedContentState(rt::Key("child"));
                    Box(Paint(FillMax(s.SharedBounds(Modifier{}, st, AvScope()), Axis::Both, 0.5f), Color::Red()));
                });
            }, EnterTransition::None(), ExitTransition::None());
            AnimatedVisibility(!visible.Get(), Modifier{}, [&] {
                auto& st = s.RememberSharedContentState(rt::Key("child"));
                Box(Paint(FillMax(s.SharedBounds(Modifier{}, st, AvScope()), Axis::Both, 0.5f), Color::Blue()));
            }, FadeIn(anim::Tween(100)), ExitTransition::None());
        });
    });
    rule.WaitForIdle();
    CHECK(!scope->IsTransitionActive());
    CHECK(rule.TopAt({ 75, 75 }) == Color::Red());
    CHECK(rule.TopAt({ 25, 25 }) == Color::Green());
    rule.MainClock().autoAdvance = false;
    visible.Set(false);
    WaitActive(rule, *scope);
    // The green, in the overlay above the shared bounds, covers everything.
    bool ok = true;
    int frames = 0;
    while (scope->IsTransitionActive() && frames++ < 50) {
        for (ui::Offset p : { ui::Offset{ 10, 10 }, ui::Offset{ 50, 50 }, ui::Offset{ 75, 75 }, ui::Offset{ 90, 20 } }) ok = ok && rule.TopAt(p) == Color::Green();
        rule.Frame();
    }
    CHECK(ok);
}

namespace {
    // A custom clip returning a fixed path.
    struct PredefinedClip final : OverlayClip {
        gfx::Path path;
        PredefinedClip() { path.AddRect({ 5, 5, 6, 6 }); }
        std::optional<gfx::Path> GetClipPath(const SharedContentState&, const ui::Rect&, ui::LayoutDirection, const ui::Density&) const override { return path; }
    };
    // testSharedContentStateClipPathInOverlay / testParentSharedContentState: a parent shared
    // bounds with a child shared element on both sides, the second side's parent `clip`ped.
    struct ParentChild {
        SharedContentState *parent = nullptr, *child = nullptr, *clippedParent = nullptr, *clippedChild = nullptr;
        void Compose(SharedTransitionScope& s, bool visible, OverlayClipPtr clip) {
            auto self = this;
            AnimatedVisibility(visible, Modifier{}, [self, &s] {
                auto& p = s.RememberSharedContentState(rt::Key("parent"));
                self->parent = &p;
                Box(FillMax(s.SharedBounds(Modifier{}, p, AvScope()), Axis::Both), Alignment::Center(), false, [self, &s] {
                    auto& c = s.RememberSharedContentState(rt::Key("child"));
                    self->child = &c;
                    Box(s.SharedElement(FillMax(Modifier{}, Axis::Both, 0.5f), c, AvScope()));
                });
            }, EnterTransition::None(), ExitTransition::None());
            AnimatedVisibility(!visible, OffsetMod(FillMax(Modifier{}, Axis::Both, 0.5f), Dp(25), Dp(25)), [self, &s, clip] {
                auto& p = s.RememberSharedContentState(rt::Key("parent"));
                self->clippedParent = &p;
                Box(s.SharedBounds(OffsetMod(Modifier{}, Dp(20), Dp(0)), p, AvScope(), std::nullopt, std::nullopt, {}, std::nullopt, PlaceholderSize::ContentSize(),
                                   true, 0, clip),
                    Alignment::TopStart(), false, [self, &s] {
                        auto& c = s.RememberSharedContentState(rt::Key("child"));
                        self->clippedChild = &c;
                        Box(FillMax(s.SharedElement(OffsetMod(Modifier{}, Dp(-20), Dp(0)), c, AvScope()), Axis::Both));
                    });
            }, FadeIn(anim::Tween(100)), ExitTransition::None());
        }
    };
}

TEST(SharedTransitionSharedContentStateClipPathInOverlay) {
    SharedTransitionScope* scope = nullptr;
    rt::State<bool> visible(true);
    ParentChild k;
    auto clip = std::make_shared<PredefinedClip>();
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(RequiredSize(Modifier{}, Dp(100), Dp(100)), [&](SharedTransitionScope& s) {
            scope = &s;
            k.Compose(s, visible.Get(), clip);
        });
    });
    rule.WaitForIdle();
    CHECK(!scope->IsTransitionActive());
    rule.MainClock().autoAdvance = false;
    visible.Set(false);
    WaitActive(rule, *scope);
    rule.Frame();
    // The custom clip is picked up by the clipped parent and its child.
    bool ok = true;
    int frames = 0;
    while (scope->IsTransitionActive() && frames++ < 50) {
        const auto cp = k.clippedParent->ClipPathInOverlay(), cc = k.clippedChild->ClipPathInOverlay();
        ok = ok && cp && cc && cp->Bounds() == clip->path.Bounds() && cc->Bounds() == clip->path.Bounds();
        ok = ok && !k.parent->ClipPathInOverlay() && !k.child->ClipPathInOverlay();
        rule.Frame();
    }
    CHECK(ok);
}

TEST(SharedTransitionParentSharedContentState) {
    SharedTransitionScope* scope = nullptr;
    rt::State<bool> visible(true);
    ParentChild k;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(RequiredSize(Modifier{}, Dp(100), Dp(100)), [&](SharedTransitionScope& s) {
            scope = &s;
            k.Compose(s, visible.Get(), nullptr);
        });
    });
    rule.WaitForIdle();
    CHECK(!scope->IsTransitionActive());
    rule.MainClock().autoAdvance = false;
    visible.Set(false);
    WaitActive(rule, *scope);
    rule.Frame();
    bool ok = true;
    int frames = 0;
    while (scope->IsTransitionActive() && frames++ < 50) {
        ok = ok && k.parent && k.child->ParentSharedContentState() == k.parent;
        ok = ok && k.clippedParent && k.clippedChild->ParentSharedContentState() == k.clippedParent;
        ok = ok && k.parent->IsMatchFound() && k.child->IsMatchFound() && k.clippedParent->IsMatchFound() && k.clippedChild->IsMatchFound();
        rule.Frame();
    }
    CHECK(ok);
}

namespace {
    // The scale transitions: an 80 x 80 red square (isSquare) or a 40 x 160 gray bar, as
    // shared bounds scaled to the animated bounds, reporting the animated size.
    struct ScaleCase {
        rt::State<bool> isSquare{ true };
        Transition<EnterExitState>* transition = nullptr;
        void Compose(ResizeMode square, ResizeMode bar, Modifier layout = Scope100Free()) {
            auto self = this;
            SharedTransitionLayout(std::move(layout), [self, square, bar](SharedTransitionScope& s) {
                AnimatedContent(rt::Key(std::int64_t(self->isSquare.Get() ? 1 : 0)), Modifier{}, [self, &s, square, bar](rt::Key k) {
                    auto* t = AvScope().transition;
                    if (t->TargetState() == EnterExitState::Visible) self->transition = t;
                    auto& st = s.RememberSharedContentState(rt::Key("test"));
                    const bool sq = k == rt::Key(std::int64_t(1));
                    Box(Paint(SizeMod(s.SharedBounds(Modifier{}, st, AvScope(), EnterTransition::None(), ExitTransition::None(), LinearBounds(100), sq ? square : bar,
                                                     PlaceholderSize::AnimatedSize()),
                                      Dp(sq ? 80 : 40), Dp(sq ? 80 : 160)),
                              sq ? Color::Red() : Gray()));
                }, [](AnimatedContentTransitionScope&) { return Using(TogetherWith(EnterTransition::None(), ExitTransition::None()), std::nullopt); });
            });
        }
        static Modifier Scope100Free() { return TestTag(Modifier{}, "scope"); }
        float Fraction() const { return float(transition->PlayTimeNanos() / 1'000'000) / 100.0f; }
        bool Settled() const { return transition->TargetState() == transition->CurrentState(); }
    };
    // `content` (w x h) fitted by `scale` into `bounds`, aligned.
    ui::Rect Fitted(ui::Size content, ContentScale scale, Alignment align, const ui::Rect& bounds) {
        const float sx = bounds.Width() / content.width, sy = bounds.Height() / content.height;
        float s = 1;
        switch (scale.kind) {
        case ContentScale::Kind::Fit: s = std::min(sx, sy); break;
        case ContentScale::Kind::Crop: s = std::max(sx, sy); break;
        case ContentScale::Kind::FillHeight: s = sy; break;
        case ContentScale::Kind::FillWidth: s = sx; break;
        default: break;
        }
        const ui::Size size{ content.width * s, content.height * s };
        const IntOffset o = align.Align({ int(std::lround(size.width)), int(std::lround(size.height)) },
                                        { int(std::lround(bounds.Width())), int(std::lround(bounds.Height())) }, ui::LayoutDirection::Ltr);
        return { bounds.left + o.x, bounds.top + o.y, bounds.left + o.x + size.width, bounds.top + o.y + size.height };
    }
    void WaitStarted(Rule& rule, ScaleCase& k) {
        for (int i = 0; i < 50 && k.Settled(); ++i) {
            rule.MainClock().AdvanceTimeByFrame();
            rule.WaitForIdle();
        }
    }
}

TEST(SharedTransitionScaleTransition) {
    ScaleCase k;
    Rule rule;
    rule.SetContent([&] { k.Compose(ResizeMode::ScaleToBounds(ContentScale::Fit()), ResizeMode::ScaleToBounds(ContentScale::Fit())); });
    rule.WaitForIdle();
    CHECK(NearRect(NodeBounds(rule, "scope"), { 0, 0, 80, 80 }, 0.5f));
    CHECK(rule.TopAt({ 40, 40 }) == Color::Red());
    rule.MainClock().autoAdvance = false;
    k.isSquare.Set(false);
    WaitStarted(rule, k);
    // 80 x 80 -> 40 x 160: both fit into the bounds, centered, the gray on top.
    bool ok = true;
    int frames = 0;
    while (!k.Settled() && frames++ < 50) {
        const float f = k.Fraction();
        if (f > 0) {
            const ui::Rect scope = NodeBounds(rule, "scope");
            ok = ok && Near(scope.Width(), std::round((1 - f) * 80 + f * 40), 1) && Near(scope.Height(), std::round((1 - f) * 80 + f * 160), 1);
            const auto draws = rule.Draws();
            const auto gray = RectOf(draws, Gray()), red = RectOf(draws, Color::Red());
            ok = ok && gray && red && LastIndex(draws, Gray()) > LastIndex(draws, Color::Red());
            ok = ok && NearRect(*gray, Fitted({ 40, 160 }, ContentScale::Fit(), Alignment::Center(), scope), 1);
            ok = ok && NearRect(*red, Fitted({ 80, 80 }, ContentScale::Fit(), Alignment::Center(), scope), 1);
        }
        rule.MainClock().AdvanceTimeByFrame();
    }
    CHECK(ok);
}

TEST(SharedTransitionScaleTransitionFillHeightAndFillWidth) {
    ScaleCase k;
    Rule rule;
    rule.SetContent([&] { k.Compose(ResizeMode::ScaleToBounds(ContentScale::FillHeight()), ResizeMode::ScaleToBounds(ContentScale::FillWidth())); });
    rule.WaitForIdle();
    CHECK(rule.TopAt({ 40, 40 }) == Color::Red());
    const auto covers = [&](Color c) {
        const ui::Rect scope = NodeBounds(rule, "scope");
        bool all = true;
        for (float fx : { 0.05f, 0.5f, 0.95f })
            for (float fy : { 0.05f, 0.5f, 0.95f }) all = all && rule.TopAt({ scope.left + fx * scope.Width(), scope.top + fy * scope.Height() }) == c;
        return all;
    };
    const auto run = [&](float w0, float h0, float w1, float h1, Color expected) {
        bool ok = true;
        int frames = 0;
        while (!k.Settled() && frames++ < 50) {
            const float f = k.Fraction();
            if (f > 0) {
                const ui::Rect scope = NodeBounds(rule, "scope");
                ok = ok && Near(scope.Width(), std::round((1 - f) * w0 + f * w1), 1) && Near(scope.Height(), std::round((1 - f) * h0 + f * h1), 1);
                ok = ok && covers(expected);
            }
            rule.MainClock().AdvanceTimeByFrame();
        }
        return ok;
    };
    rule.MainClock().autoAdvance = false;
    k.isSquare.Set(false);
    WaitStarted(rule, k);
    CHECK(run(80, 80, 40, 160, Gray()));
    rule.WaitForIdle();
    k.isSquare.Set(true);
    WaitStarted(rule, k);
    CHECK(run(40, 160, 80, 80, Color::Red()));
}

TEST(SharedTransitionScaleTransitionAlignment) {
    ScaleCase k;
    Rule rule;
    rule.SetContent([&] {
        k.Compose(ResizeMode::ScaleToBounds(ContentScale::Fit(), Alignment::TopStart()), ResizeMode::ScaleToBounds(ContentScale::Fit(), Alignment::BottomStart()));
    });
    rule.WaitForIdle();
    CHECK(rule.TopAt({ 40, 40 }) == Color::Red());
    rule.MainClock().autoAdvance = false;
    k.isSquare.Set(false);
    WaitStarted(rule, k);
    bool ok = true;
    int frames = 0;
    while (!k.Settled() && frames++ < 50) {
        const float f = k.Fraction();
        if (f > 0) {
            const ui::Rect scope = NodeBounds(rule, "scope");
            ok = ok && Near(scope.Width(), std::round((1 - f) * 80 + f * 40), 1) && Near(scope.Height(), std::round((1 - f) * 80 + f * 160), 1);
            const auto draws = rule.Draws();
            const auto gray = RectOf(draws, Gray()), red = RectOf(draws, Color::Red());
            ok = ok && gray && red;
            ok = ok && NearRect(*gray, Fitted({ 40, 160 }, ContentScale::Fit(), Alignment::BottomStart(), scope), 1);
            ok = ok && NearRect(*red, Fitted({ 80, 80 }, ContentScale::Fit(), Alignment::TopStart(), scope), 1);
        }
        rule.MainClock().AdvanceTimeByFrame();
    }
    CHECK(ok);
}

TEST(SharedTransitionScaleTransitionCrop) {
    ScaleCase k;
    Rule rule;
    rule.SetContent([&] {
        k.Compose(ResizeMode::ScaleToBounds(ContentScale::Crop()), ResizeMode::ScaleToBounds(ContentScale::FillWidth()),
                  Padding(TestTag(Modifier{}, "scope"), Dp(20)));
    });
    rule.WaitForIdle();
    CHECK(rule.TopAt({ 60, 60 }) == Color::Red());
    CHECK(!rule.TopAt({ 10, 10 }).has_value());
    // The gray is not cropped: FillWidth to the bounds inside the padding, centered, drawing
    // into the padding above and below.
    const auto run = [&](float w0, float h0, float w1, float h1) {
        bool ok = true;
        int frames = 0;
        while (!k.Settled() && frames++ < 50) {
            const float f = k.Fraction();
            if (f > 0) {
                const ui::Rect scope = NodeBounds(rule, "scope");
                ok = ok && Near(scope.Width(), std::round((1 - f) * w0 + f * w1 + 40), 1) && Near(scope.Height(), std::round((1 - f) * h0 + f * h1 + 40), 1);
                const ui::Rect inner{ scope.left + 20, scope.top + 20, scope.right - 20, scope.bottom - 20 };
                const auto gray = RectOf(rule.Draws(), Gray());
                ok = ok && gray && NearRect(*gray, Fitted({ 40, 160 }, ContentScale::FillWidth(), Alignment::Center(), inner), 1);
            }
            rule.MainClock().AdvanceTimeByFrame();
        }
        return ok;
    };
    rule.MainClock().autoAdvance = false;
    k.isSquare.Set(false);
    WaitStarted(rule, k);
    CHECK(run(80, 80, 40, 160));
    rule.WaitForIdle();
    k.isSquare.Set(true);
    WaitStarted(rule, k);
    CHECK(run(40, 160, 80, 80));
}

TEST(SharedTransitionFoundMatchBeforeSharedContentComposed) {
    rt::State<bool> isSquare(true);
    bool box2Composed = false, matchedAfterApply = false;
    bool ok = true;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(Padding(TestTag(Modifier{}, "scope"), Dp(20)), [&](SharedTransitionScope& s) {
            AnimatedContent(rt::Key(std::int64_t(isSquare.Get() ? 1 : 0)), Modifier{}, [&](rt::Key k) {
                auto* t = AvScope().transition;
                auto& st = s.RememberSharedContentState(rt::Key("test"));
                if (k == rt::Key(std::int64_t(1))) {
                    if (t->CurrentState() == t->TargetState()) ok = ok && !st.IsMatchFound();
                    else ok = ok && box2Composed == st.IsMatchFound();
                    Box(Paint(SizeMod(s.SharedBounds(Modifier{}, st, AvScope()), Dp(80), Dp(80)), Color::Red()));
                } else {
                    // isMatchFound is false when created, true the next frame.
                    if (t->CurrentState() != t->TargetState()) ok = ok && box2Composed == st.IsMatchFound();
                    // A kiln composition can run the body more than once before applying it.
                    // Count the second box once it joins the tree (onRemembered adds the entry).
                    if (box2Composed && st.IsMatchFound()) matchedAfterApply = true;
                    rt::Composition::Current()->SideEffect([&] { box2Composed = true; });
                    Box(Paint(SizeMod(s.SharedBounds(Modifier{}, st, AvScope()), Dp(40), Dp(160)), Gray()));
                }
            }, [](AnimatedContentTransitionScope&) { return Using(TogetherWith(EnterTransition::None(), ExitTransition::None()), std::nullopt); });
        });
    });
    isSquare.Set(false);
    rule.WaitForIdle();
    CHECK(ok);
    CHECK(box2Composed);
    CHECK(matchedAfterApply);
}
