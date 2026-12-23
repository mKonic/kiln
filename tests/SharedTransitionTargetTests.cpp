// SharedTransitionTest: structural vs motion offsets, enablement and disappearing targets.
#include "SharedTransitionTest.h"

#include "kiln/foundation/Lazy.h"
#include "kiln/foundation/SharedTransitionInternal.h"

using namespace kiln::test::shared;

namespace {
    Modifier MotionOffset(Modifier m, int x, int y) {
        return LayoutMod(m, [x, y](MeasureScope& s, Measurable& mm, const Constraints& c) {
            auto& p = mm.Measure(c);
            return s.Layout(p.Width(), p.Height(), [&p, x, y](PlacementScope& place) {
                place.WithMotionFrameOfReferencePlacement([&] { place.Place(p, x, y); });
            });
        });
    }
    ContentTransform NoTransform() { return Using(TogetherWith(EnterTransition::None(), ExitTransition::None()), std::nullopt); }
    Modifier TrackPosition(Modifier m, ui::Offset& pos) {
        return OnGloballyPositioned(m, [&pos](const LayoutCoordinates& c) { pos = c.PositionInRoot(); });
    }
}

TEST(SharedTransitionSharedElementWithStructuralChangesAmidAnimation) {
    rt::State<bool> first(true);
    rt::State<Alignment> alignment(Alignment::TopStart());
    ui::Offset red{ -1, -1 }, blue{ -1, -1 };
    SharedTransitionScope* scope = nullptr;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(SizeMod({}, Dp(400), Dp(400)), [&](SharedTransitionScope& s) {
            scope = &s;
            AnimatedContent(rt::Key(int(first.Get())), {}, [&](rt::Key k) {
                if (k == rt::Key(0)) {
                    Box(FillMax({}, Axis::Both), Alignment::TopStart(), false, [&, av = AvScope()] {
                        auto m = s.SharedBounds(AlignInBox({}, alignment.Get()), s.RememberSharedContentState(rt::Key("box")), av);
                        Box(SizeMod(TrackPosition(Paint(m, Color::Red()), red), Dp(100), Dp(100)));
                    });
                } else {
                    auto m = s.SharedBounds(MotionOffset({}, 10, 180), s.RememberSharedContentState(rt::Key("box")), AvScope());
                    Box(Paint(SizeMod(TrackPosition(m, blue), Dp(180), Dp(180)), Color::Blue()));
                }
            });
        });
    });
    rule.MainClock().autoAdvance = false;
    first.Set(false);
    for (int i = 0; i < 3; ++i) rule.Frame();
    CHECK(red.y >= 0 && scope->IsTransitionActive());
    const auto before = red;
    alignment.Set(Alignment::BottomCenter());
    for (int i = 0; i < 5; ++i) rule.Frame();
    CHECK(red.y > before.y && red.x > before.x);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(NearOffset(red, { 150, 300 }, .5f));
    rule.MainClock().autoAdvance = false;
    blue = { -1, -1 };
    first.Set(true);
    for (int i = 0; i < 3; ++i) rule.Frame();
    CHECK(blue.y >= 0 && scope->IsTransitionActive());
    alignment.Set(Alignment::TopStart());
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(NearOffset(blue, { 10, 180 }, .5f));
}

TEST(SharedTransitionSharedElementWithFixedMfrOffset) {
    rt::State<bool> first(true);
    ui::Offset red{}, blue{};
    SharedTransitionScope* scope = nullptr;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(FillMax({}, Axis::Both), [&](SharedTransitionScope& s) {
            scope = &s;
            AnimatedContent(rt::Key(int(first.Get())), {}, [&](rt::Key k) {
                const bool large = k == rt::Key(1);
                auto m = large ? MotionOffset(OffsetMod({}, [](const Density&) { return IntOffset{ 180, 180 }; }), -100, -100) : MotionOffset({}, 80, 80);
                m = s.SharedBounds(m, s.RememberSharedContentState(rt::Key("box")), AvScope());
                const Dp d(large ? 180 : 100);
                Box(Paint(SizeMod(TrackPosition(m, large ? blue : red), d, d), large ? Color::Blue() : Color::Red()));
            }, NoTransform);
        });
    });
    rule.MainClock().autoAdvance = false;
    first.Set(false);
    WaitActive(rule, *scope);
    CHECK(scope->IsTransitionActive());
    first.Set(true);
    for (int i = 0; i < 100 && scope->IsTransitionActive(); ++i) {
        CHECK_EQ(red, (ui::Offset{ 80, 80 }));
        CHECK_EQ(blue, (ui::Offset{ 80, 80 }));
        rule.Frame();
    }
    CHECK(!scope->IsTransitionActive());
}

TEST(SharedTransitionSharedElementWithChangingMfrOffset) {
    rt::State<bool> first(true);
    ui::Offset red{ -1, -1 }, blue{ -1, -1 };
    LazyListState list;
    SharedTransitionScope* scope = nullptr;
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(FillMax({}, Axis::Both), [&](SharedTransitionScope& s) {
            scope = &s;
            AnimatedContent(rt::Key(int(first.Get())), FillMax({}, Axis::Both), [&](rt::Key k) {
                if (k == rt::Key(1)) {
                    Box({}, Alignment::TopStart(), false, [&, av = AvScope()] {
                        auto m = OffsetMod(MotionOffset({}, 80, 80), Dp(-40), Dp(0));
                        m = s.SharedElement(m, s.RememberSharedContentState(rt::Key("box")), av);
                        Box(Paint(SizeMod(TrackPosition(m, red), Dp(300), Dp(300)), Color::Red()));
                    });
                } else {
                    LazyColumn(Padding({}, Dp(40), Dp(80)), list, [&, av = AvScope()](LazyListScope& l) {
                        l.Items(36, [&, av](int id) {
                            if (id != 5) Box(Paint(Padding(SizeMod({}, Dp(100), Dp(100)), Dp(10)), Gray()));
                            else {
                                auto m = s.SharedElement({}, s.RememberSharedContentState(rt::Key("box")), av);
                                Box(Paint(SizeMod(TrackPosition(m, blue), Dp(100), Dp(100)), Color::Blue()));
                            }
                        });
                    });
                }
            }, NoTransform);
        });
    });
    rule.MainClock().autoAdvance = false;
    first.Set(false);
    WaitActive(rule, *scope);
    CHECK(scope->IsTransitionActive() && blue.x != -1);
    const auto before = blue;
    float scrolled = 0;
    for (float delta : { 100, 100, 100, 100, 99 }) {
        scrolled += delta;
        list.ScrollBy(delta);
        rule.WaitForIdle();
        CHECK_EQ(blue, (ui::Offset{ before.x, before.y - scrolled }));
    }
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    first.Set(true);
    WaitActive(rule, *scope);
    CHECK(scope->IsTransitionActive());
    for (int i = 0; i < 100 && scope->IsTransitionActive(); ++i) {
        CHECK(red.x == 40 && red.y >= 80 && red.y <= 81);
        rule.Frame();
    }
    CHECK(!scope->IsTransitionActive());
    CHECK(red.x == 40 && red.y >= 80 && red.y <= 81);
}

namespace {
    struct Placement {
        IntSize size;
        ui::Offset position;
        bool operator==(const Placement&) const = default;
    };
    constexpr Placement Small{ { 20, 20 }, {} }, Large{ { 180, 180 }, { 20, 20 } };
    // The short tween is the shared element's. The removal cases keep both containers alive
    // for two seconds so we see the whole animation, even after its original target leaves.
    struct TargetCase {
        enum Mode { OneWay, DisableImmediately, Remove, Alternative, DisableAlternative };
        Mode mode;
        rt::State<std::uint64_t> target;
        rt::State<bool> remove{ false }, enabled{ true };
        Transition<std::uint64_t>* transition = nullptr;
        std::vector<Placement> small, large;
        int alternativeCalls = 0;
        Rule rule;

        explicit TargetCase(Mode m) : mode(m), target(m == DisableAlternative ? 0 : 1) {
            rule.SetContent([this] {
                SharedTransitionLayout({}, [this](SharedTransitionScope& s) {
                    transition = &UpdateTransition(target.Get());
                    AnimatedContent(*transition, {}, [this, &s](rt::Key k) {
                        Box(SizeMod({}, Dp(200), Dp(200)), Alignment::TopStart(), false, [this, &s, av = AvScope(), big = k.value == 0] {
                            if (big && mode >= Remove) Box(SizeMod({}, Dp(200), Dp(200)));
                            if (big && remove.Get()) return;
                            SharedContentConfig config;
                            if (mode == DisableImmediately || (mode == OneWay && big)) {
                                config.isEnabled = [this](const auto&) { return !transition->TargetState(); };
                                config.shouldKeepEnabledForOngoingAnimation = mode == OneWay;
                            } else if (big && mode >= Remove) {
                                if (mode == DisableAlternative) {
                                    config.isEnabled = [this](const auto&) { return enabled.Get(); };
                                    config.shouldKeepEnabledForOngoingAnimation = false;
                                }
                                config.alternativeTargetBoundsAfterRemoval = [this](const SharedContentState& st, ui::Rect last, ui::Size size) -> std::optional<ui::Rect> {
                                    ++alternativeCalls;
                                    CHECK_EQ(st.Key(), rt::Key("test"));
                                    CHECK_EQ(last, (ui::Rect{ 20, 20, 200, 200 }));
                                    CHECK_EQ(size, (ui::Size{ 200, 200 }));
                                    if (mode == Remove) return std::nullopt;
                                    return ui::Rect{ 30, 40, 80, 100 };
                                };
                            }
                            auto& st = s.RememberSharedContentState(rt::Key("test"), config);
                            auto m = big ? OffsetMod({}, Dp(20), Dp(20)) : Modifier{};
                            m = s.SharedElement(m, st, av, [](auto, auto) { return anim::Tween(160); });
                            m = OnPlaced(m, [this, big](const LayoutCoordinates& c) { (big ? large : small).push_back({ c.Size(), c.PositionInRoot() }); });
                            const Dp d(big ? 180 : 20);
                            Box(SizeMod(m, d, d));
                        });
                    }, [this](AnimatedContentTransitionScope&) {
                        if (mode < Remove) return NoTransform();
                        return Using(TogetherWith(FadeIn(anim::Tween(2000)), FadeOut(anim::Tween(2000))), std::nullopt);
                    });
                });
            });
            rule.MainClock().autoAdvance = false;
        }
        void Start() {
            const bool reverse = mode == DisableAlternative;
            target.Set(reverse ? 1 : 0);
            auto& from = reverse ? large : small;
            const auto width = reverse ? 180 : 20;
            for (int i = 0; i < 30 && (from.empty() || from.back().size.width == width); ++i) rule.Frame();
            for (int i = 0; i < 3; ++i) rule.Frame();
            CHECK(!small.empty());
            if (!small.empty()) {
                const auto [size, pos] = small.back();
                CHECK(size.width > 20 && size.width < 180 && size.height > 20 && size.height < 180);
                CHECK(pos.x > 0 && pos.x < 20 && pos.y > 0 && pos.y < 20);
            }
            rule.WaitForIdle();
            small.clear();
            large.clear();
        }
        void Finish() {
            auto done = [&] { return transition->TargetState() == target.Peek() && transition->CurrentState() == target.Peek(); };
            for (int i = 0; i < 250 && !done(); ++i) rule.Frame();
            CHECK(done());
        }
        void CheckStatic() const {
            CHECK(!small.empty() || !large.empty());
            CHECK(std::ranges::all_of(small, [](auto p) { return p == Small; }));
            CHECK(std::ranges::all_of(large, [](auto p) { return p == Large; }));
        }
        static int Positions(const std::vector<Placement>& samples) {
            std::set<std::pair<float, float>> distinct;
            for (const auto& p : samples) distinct.emplace(p.position.x, p.position.y);
            return int(distinct.size());
        }
    };
}

TEST(SharedTransitionIsEnabledOnlyInOneDirection) {
    TargetCase c(TargetCase::OneWay);
    c.target.Set(0);
    c.Finish();
    CHECK(!c.large.empty() && c.large.front() == Small && c.large.back() == Large);
    for (std::size_t i = 1; i < c.large.size(); ++i) {
        auto a = c.large[i - 1], b = c.large[i];
        CHECK(a.size.width <= b.size.width && a.size.height <= b.size.height);
        CHECK(a.position.x <= b.position.x && a.position.y <= b.position.y);
    }
    c.rule.MainClock().autoAdvance = true;
    c.rule.WaitForIdle();
    c.rule.MainClock().autoAdvance = false;
    c.small.clear();
    c.large.clear();
    c.target.Set(1);
    c.Finish();
    c.CheckStatic();
}

TEST(SharedTransitionIsEnabledOnlyInOneDirectionWithInterruption) {
    TargetCase c(TargetCase::OneWay);
    c.Start();
    c.target.Set(1);
    c.Finish();
    for (std::size_t i = 1; i < c.large.size(); ++i) {
        auto a = c.large[i - 1].size, b = c.large[i].size;
        CHECK(a.width >= b.width && a.height >= b.height);
    }
    CHECK(c.Positions(c.large) > 2);
}

TEST(SharedTransitionIsEnabledOnlyInOneDirectionExplicitlyNoInterruptionHandling) {
    TargetCase c(TargetCase::DisableImmediately);
    c.Start();
    c.target.Set(1);
    c.Finish();
    c.CheckStatic();
}

TEST(SharedTransitionRemoveTargetWithoutExplicitAlternativeTarget) {
    TargetCase c(TargetCase::Remove);
    c.Start();
    c.remove.Set(true);
    c.Finish();
    CHECK_EQ(c.alternativeCalls, 1);
    CHECK(c.large.empty());
    c.CheckStatic();
}

TEST(SharedTransitionDisableIgnoreAnimationWithAlternativeTargetOnDisabledContent) {
    TargetCase c(TargetCase::DisableAlternative);
    c.Start();
    c.enabled.Set(false);
    c.target.Set(0);
    c.Finish();
    c.CheckStatic();
}

TEST(SharedTransitionRemoveTargetWithAlternativeTargetSpecified) {
    TargetCase c(TargetCase::Alternative);
    c.Start();
    c.remove.Set(true);
    c.Finish();
    CHECK_EQ(c.alternativeCalls, 1);
    CHECK(c.large.empty());
    CHECK(!c.small.empty() && c.small.back() == (Placement{ { 50, 60 }, { 30, 40 } }));
    CHECK(c.Positions(c.small) > 2);
    std::set<std::pair<int, int>> sizes;
    for (const auto& p : c.small) sizes.emplace(p.size.width, p.size.height);
    CHECK(sizes.size() > 2);
}

namespace {
    struct VelocityCase {
        rt::State<bool> exit{ false };
        SharedContentState* initial = nullptr;
        std::vector<ui::Offset> actual[2], control[2];
        Rule rule;
        explicit VelocityCase(bool disabled = false) {
            rule.SetContent([this, disabled] {
                SharedTransitionLayout({}, [this, disabled](SharedTransitionScope& s) {
                    AnimatedContent(rt::Key(int(exit.Get())), {}, [this, disabled, &s](rt::Key k) {
                        Box(FillMax({}, Axis::Both), Alignment::Center(), false, [this, &s, disabled, av = AvScope(), i = int(k == rt::Key(1))] {
                            for (bool baseline : { false, true }) {
                                SharedContentConfig cfg;
                                if (disabled && !i && !baseline) cfg.isEnabled = [](const auto&) { return false; };
                                auto& st = s.RememberSharedContentState(rt::Key(baseline ? "control" : "test"), cfg);
                                if (!i && !baseline) initial = &st;
                                const Dp d(i ? 200 : 100);
                                Box(OnGloballyPositioned(SizeMod(s.SharedElement({}, st, av), d, d), [this, baseline, i](const LayoutCoordinates& c) {
                                    (baseline ? control : actual)[i].push_back(c.PositionInRoot());
                                }));
                            }
                        });
                    });
                });
            });
        }
        ui::Offset FirstDelta(int i) {
            const auto start = actual[i].back();
            for (int frame = 0; frame < 40 && start == actual[i].back(); ++frame) rule.Frame();
            rule.WaitForIdle();
            CHECK(actual[i].back() != start);
            return actual[i].back() - control[i].back();
        }
    };
}

TEST(SharedTransitionInitialVelocityForExitIsUsed) {
    VelocityCase c;
    c.rule.MainClock().autoAdvance = false;
    c.exit.Set(true);
    c.initial->PrepareTransitionWithInitialVelocity({ 11000, -12000 });
    const auto delta = c.FirstDelta(0);
    CHECK(delta.x > 0 && delta.y < 0);
    c.rule.MainClock().autoAdvance = true;
    c.rule.WaitForIdle();
    c.rule.MainClock().autoAdvance = false;
    c.exit.Set(false);
    CHECK_EQ(c.FirstDelta(1), ui::Offset{});
}

TEST(SharedTransitionZeroInitialVelocityForExit) {
    VelocityCase c;
    c.initial->PrepareTransitionWithInitialVelocity({});
    c.exit.Set(true);
    c.rule.WaitForIdle();
    CHECK(c.actual[0].size() > 1 && c.actual[0] == c.control[0]);
}

TEST(SharedTransitionInitialVelocityForDisabledElement) {
    VelocityCase c(true);
    c.initial->PrepareTransitionWithInitialVelocity({ -10000, 20000 });
    auto* element = c.initial->InternalState()->sharedElement;
    c.rule.MainClock().autoAdvance = false;
    c.exit.Set(true);
    for (int i = 0; i < 4; ++i) {
        c.rule.Frame();
        CHECK_EQ(element->MomentumAnimationOffset(), ui::Offset{});
    }
    c.rule.MainClock().autoAdvance = true;
    c.rule.WaitForIdle();
    // The disabled box stays still, so it may receive just one position callback.
    CHECK(!c.actual[0].empty() && c.actual[0].size() <= c.control[0].size() && std::ranges::equal(c.actual[0], std::span(c.control[0]).first(c.actual[0].size())));
}

// prepareTransitionWithInitialVelocity: the momentum goes by the spring of the incoming content's
// bounds transform, whichever of the two is placed first, and each time.
TEST(SharedTransitionInitialVelocityFollowsTheIncomingSpring) {
    rt::State<int> shown(0);
    SharedContentState* states[2]{};
    Rule rule;
    rule.SetContent([&] {
        SharedTransitionLayout({}, [&](SharedTransitionScope& s) {
            for (int i = 0; i < 2; ++i)
                AnimatedVisibility(shown.Get() == i, {}, [&, i] {
                    states[i] = &s.RememberSharedContentState(rt::Key("box"));
                    Box(SizeMod(s.SharedBounds({}, *states[i], AvScope(), EnterTransition::None(), ExitTransition::None(),
                                               [](const ui::Rect&, const ui::Rect&) { return anim::Spring(1.0f, 50.0f, 1.0f); }), Dp(100), Dp(100)));
                });
        });
    });
    for (int target : { 1, 0, 1, 0 }) {
        rule.MainClock().autoAdvance = false;
        auto* element = states[1 - target]->InternalState()->sharedElement;
        states[1 - target]->PrepareTransitionWithInitialVelocity({ 0, 2000 });
        shown.Set(target);
        float most = 0;
        for (int frame = 0; frame < 30; ++frame) {
            rule.Frame();
            most = std::max(most, element->MomentumAnimationOffset().y);
        }
        // v / (e * sqrt(stiffness)): 104 for this spring, 37 for the default one.
        CHECK(most > 85 && most < 110);
        rule.MainClock().autoAdvance = true;
        rule.WaitForIdle();
    }
}

// Both contents of a pair move together when thrown, whichever of them is placed first (the one less deep).
TEST(SharedTransitionInitialVelocityMovesBothContentsAlike) {
    for (int deep : { 0, 1 }) {
        rt::State<int> shown(0);
        SharedContentState* states[2]{};
        std::optional<float> at[2];
        Rule rule;
        rule.SetContent([&] {
            SharedTransitionLayout({}, [&](SharedTransitionScope& s) {
                for (int i = 0; i < 2; ++i)
                    AnimatedVisibility(shown.Get() == i, {}, [&, i] {
                        const auto av = AvScope();
                        const kiln::Function<void()> box = [&, i, av] {
                            states[i] = &s.RememberSharedContentState(rt::Key("box"));
                            Box(SizeMod(s.SharedBounds(OffsetMod({}, Dp(0), Dp(i ? 100 : 20)), *states[i], av, EnterTransition::None(), ExitTransition::None(),
                                                       [](const ui::Rect&, const ui::Rect&) { return anim::Spring(1.0f, 50.0f, 1.0f); }), Dp(50), Dp(50)),
                                Alignment::TopStart(), false, [&, i] {
                                    Box(OnGloballyPositioned(SizeMod({}, Dp(10), Dp(10)), [&, i](const LayoutCoordinates& c) { at[i] = c.PositionInRoot().y; }));
                                });
                        };
                        if (i == deep) Box({}, Alignment::TopStart(), false, [box] { Box({}, Alignment::TopStart(), false, box); });
                        else box();
                    });
            });
        });
        for (int target : { 1, 0 }) {
            rule.MainClock().autoAdvance = false;
            at[target].reset();
            states[1 - target]->PrepareTransitionWithInitialVelocity({ 0, 2000 });
            shown.Set(target);
            float most = 0;
            for (int frame = 0; frame < 30; ++frame) {
                rule.Frame();
                if (!at[target]) continue;
                CHECK(std::abs(*at[0] - *at[1]) <= 1);
                most = std::max(most, *at[target]);
            }
            CHECK(most > 110);   // it was thrown
            rule.MainClock().autoAdvance = true;
            rule.WaitForIdle();
        }
    }
}
