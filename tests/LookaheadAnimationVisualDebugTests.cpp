// LookaheadAnimationVisualDebugHelperTest. Inspect the commands replayed under the actual
// transforms rather than sampling pixels (including the center path, dash and gradient).
#include "DrawInspection.h"
#include "SharedTransitionTest.h"
#include "kiln/foundation/AnimateBounds.h"
#include "kiln/foundation/detail/LookaheadAnimationVisualDebugHelper.h"

using namespace kiln::test::shared;

namespace {
    using Command = DrawInspection::Command;
    using Config = LookaheadAnimationVisualDebugConfig;
    namespace debug = kiln::foundation::detail;
    constexpr Color Red = Color::Red(), Blue = Color::Blue(), Green = Color::Green(), Clear = Color::Transparent();
    constexpr Config LocalOnly{ .overlayColor = Clear, .multipleMatchesColor = Clear, .unmatchedElementColor = Clear, .inactiveElementColor = Clear };
    constexpr ui::Rect Source{ 20, 10, 50, 40 }, Target{ 0, 5, 40, 45 };
    Modifier Square(float size) { return RequiredSize({}, Dp(size), Dp(size)); }
    ContentTransform Plain() { return Using(TogetherWith(EnterTransition::None(), ExitTransition::None()), SizeTransform{ false }); }

    struct Scene {
        rt::State<bool> visible{ false };
        SharedTransitionScope* scope = nullptr;
        ui::Rect current;
        DrawInspection draw;
        Rule rule;
        void Start() {
            rule.MainClock().autoAdvance = false;
            visible.Set(true);
            if (scope) {
                WaitActive(rule, *scope);
                CHECK(scope->IsTransitionActive());
            } else rule.Frame();
            Capture();
        }
        void Capture() { draw.Capture(rule); }
        void Step(int frames = 1) {
            for (int i = 0; i < frames; ++i) rule.Frame();
            Capture();
        }
        bool Border(Color color, ui::Rect bounds, float width = 2.5f) const {
            return std::ranges::any_of(draw.commands, [&](const Command& c) {
                return !c.dashed && c.color == color && c.stroke == width && NearRect(c.bounds, bounds, .6f);
            });
        }
        bool Path(ui::Rect bounds) const {
            return std::ranges::any_of(draw.commands, [&](const Command& c) { return c.dashed && c.color == Red && NearRect(c.bounds, bounds, .6f); });
        }
        void Shared(bool overlay = true, bool second = false) {
            SharedTransitionLayout(Paint(Square(50), Gray()), [this, overlay, second](SharedTransitionScope& s) {
                if (!second) scope = &s;
                AnimatedContent(rt::Key(int(visible.Get())), FillMax({}, Axis::Both), [this, &s, overlay, second](rt::Key k) {
                    Box(FillMax({}, Axis::Both), Alignment::TopStart(), false, [this, &s, overlay, second, av = AvScope(), target = k == rt::Key(1)] {
                        auto& state = s.RememberSharedContentState("key");
                        auto m = s.SharedElement({}, state, av, LinearBounds(160), PlaceholderSize::ContentSize(), overlay);
                        m = OnGloballyPositioned(m, [this, second, target](const LayoutCoordinates& c) {
                            if (!second && target) current = c.BoundsInRoot();
                        });
                        const Dp d(target ? 40 : 30);
                        Box(AlignInBox(Paint(SizeMod(m, d, d), Blue), target ? Alignment::CenterStart() : Alignment::CenterEnd()));
                    });
                }, Plain);
            });
        }
        void Content(Config cfg = LocalOnly, Color color = Red, bool overlay = true) {
            rule.SetContent([this, cfg, color, overlay] {
                LookaheadAnimationVisualDebugging([this, color, overlay] {
                    CustomizedLookaheadAnimationVisualDebugging(color, [this, overlay] { Shared(overlay); });
                }, cfg);
            });
        }
        void Bounds(bool tween = false) {
            rule.SetContent([this, tween] {
                LookaheadAnimationVisualDebugging([this, tween] {
                    CustomizedLookaheadAnimationVisualDebugging(Red, [this, tween] {
                        Box(Square(50), Alignment::TopStart(), false, [this, tween] {
                            foundation::LookaheadScope([this, tween](ui::LookaheadScope& scope) {
                                const bool big = visible.Get();
                                auto m = AlignInBox(Square(big ? 40 : 20), big ? Alignment::BottomEnd() : Alignment::TopStart());
                                m = AnimateBounds(m, scope, {}, tween ? LinearBounds(160) : BoundsTransform{});
                                m = OnGloballyPositioned(m, [this](const LayoutCoordinates& c) { current = c.BoundsInParent(); });
                                Box(Paint(m, Blue));
                            });
                        });
                    });
                }, LocalOnly);
            });
        }
        void Mismatch(bool duplicate) {
            Config cfg = LocalOnly;
            cfg.unmatchedElementColor = cfg.multipleMatchesColor = Red;
            cfg.showKeyLabels = true;
            rule.SetContent([this, cfg, duplicate] {
                LookaheadAnimationVisualDebugging([this, duplicate] {
                    CustomizedLookaheadAnimationVisualDebugging(Green, [this, duplicate] {
                        SharedTransitionLayout(Square(100), [this, duplicate](SharedTransitionScope& s) {
                            scope = &s;
                            AnimatedContent(rt::Key(int(visible.Get())), FillMax({}, Axis::Both), [&s, duplicate](rt::Key k) {
                                Box(FillMax({}, Axis::Both), Alignment::TopStart(), false, [&s, duplicate, av = AvScope(), target = k == rt::Key(1)] {
                                    auto item = [&](const char* label, float size, Alignment alignment) {
                                        auto& st = s.RememberSharedContentState(label);
                                        auto m = s.SharedElement({}, st, av, LinearBounds(160));
                                        Box(AlignInBox(Paint(SizeMod(m, Dp(size), Dp(size)), Blue), alignment));
                                    };
                                    auto align = target ? Alignment::CenterStart() : Alignment::CenterEnd();
                                    if (duplicate) {
                                        item("duplicate", target ? 90 : 70, align);
                                        if (target) item("duplicate", 90, align);
                                    } else {
                                        item(target ? "unmatch2" : "unmatch1", target ? 90 : 70, align);
                                        item("match", target ? 20 : 10, Alignment::TopStart());
                                    }
                                });
                            }, Plain);
                        });
                    });
                }, cfg);
            });
            Start();
        }
    };
}

TEST(LookaheadVisualDebugIsNotEnabled) {
    Scene s;
    s.Content({ .isEnabled = false });
    s.Start();
    for (int i = 0; i < 6; ++i) {
        CHECK(std::ranges::all_of(s.draw.commands, [](const Command& c) { return c.stroke == 0 && (c.color == Blue || c.color == Gray()); }));
        CHECK(std::ranges::any_of(s.draw.commands, [](const Command& c) { return c.color == Blue; }));
        s.Step();
    }
}

TEST(LookaheadVisualDebugPartiallyEnabled) {
    Scene s;
    s.rule.SetContent([&] {
        LookaheadAnimationVisualDebugging([&] {
            CustomizedLookaheadAnimationVisualDebugging(Red, [&] {
                Column({}, [&] {
                    s.Shared();
                    LookaheadAnimationVisualDebugging([&] { s.Shared(true, true); }, { .isEnabled = false });
                });
            });
        }, LocalOnly);
    });
    s.Start();
    CHECK(s.Border(Red, Source));
    CHECK(std::ranges::none_of(s.draw.commands, [](const Command& c) { return c.color == Red && c.bounds.top >= 50; }));
    CHECK(std::ranges::any_of(s.draw.commands, [](const Command& c) { return c.color == Blue && c.bounds.top >= 50; }));
    CHECK(std::ranges::any_of(s.draw.commands, [](const Command& c) {
        return c.color == Red && !c.stroke && c.bounds.Contains({ 35, 25 });
    }));
}

TEST(LookaheadVisualDebugCurrentBorderSharedElement) {
    Scene s;
    s.Content();
    s.Start();
    CHECK(s.Border(Red, Source));
    s.Step(4);
    CHECK(s.current != Source && s.current != Target && s.Border(Red, s.current));
}

TEST(LookaheadVisualDebugCurrentBorderSharedElementNotInOverlay) {
    Scene s;
    s.Content(LocalOnly, Red, false);
    s.Start();
    CHECK(s.Border(Red, Source));
    s.Step(4);
    CHECK(s.current != Source && s.current != Target && s.Border(Red, s.current));
}

TEST(LookaheadVisualDebugCurrentBorderAnimateBounds) {
    Scene s;
    s.Bounds();
    s.Start();
    for (int i = 0; i < 6; ++i) {
        s.Step();
        CHECK(s.Border(Red, s.current));
    }
}

TEST(LookaheadVisualDebugTargetBorderSharedElement) {
    Scene s;
    s.Content();
    s.Start();
    for (int i = 0; i < 6; ++i) {
        CHECK(s.Border(Red, Target));
        s.Step();
    }
}

TEST(LookaheadVisualDebugTargetBorderAnimateBounds) {
    Scene s;
    s.Bounds();
    s.Start();
    s.Step(3);
    CHECK(s.Border(Red, { 10, 10, 50, 50 }));
}

TEST(LookaheadVisualDebugPathSharedElement) {
    Scene s;
    s.Content();
    s.Start();
    CHECK(s.Path({ 20, 25, 35, 25 }));
}

TEST(LookaheadVisualDebugPathAnimateBounds) {
    Scene s;
    s.Bounds(true);
    s.Start();
    s.Step();
    CHECK(s.Path({ 10, 10, 30, 30 }));
}

TEST(LookaheadVisualDebugOverlay) {
    Scene s;
    const Config cfg;
    s.Content(cfg, Clear);
    s.Start();
    const auto& commands = s.draw.commands;
    auto at = [&](Color color) { return std::ranges::find(commands, color, &Command::color); };
    CHECK(at(Gray()) < at(cfg.overlayColor) && at(cfg.overlayColor) < at(Blue) && at(Blue) != commands.end());
    CHECK(s.Border(cfg.overlayColor, { 0, 0, 50, 50 }, 0));
    s.rule.MainClock().autoAdvance = true;
    s.rule.WaitForIdle();
    s.Capture();
    CHECK(at(cfg.overlayColor) == commands.end());
}

TEST(LookaheadVisualDebugProgressIndicatorSharedElement) {
    Scene s;
    s.Content(LocalOnly, Clear);
    s.Start();
    float width = 0;
    for (int i = 0; i < 6; ++i) {
        const auto it = std::ranges::find_if(s.draw.commands, [](const Command& c) { return c.gradientCenter.has_value(); });
        CHECK(it != s.draw.commands.end());
        if (it != s.draw.commands.end()) {
            CHECK_EQ(it->bounds, (ui::Rect{ 0, 0, 50, 50 }));
            CHECK(it->stroke > width && it->stroke <= 12);
            width = it->stroke;
        }
        s.Step();
    }
}

TEST(LookaheadVisualDebugInactiveAndActiveSharedElements) {
    Scene s;
    Config cfg = LocalOnly;
    cfg.inactiveElementColor = Green;
    s.rule.SetContent([&] {
        LookaheadAnimationVisualDebugging([&] {
            CustomizedLookaheadAnimationVisualDebugging(Red, [&] {
                SharedTransitionLayout(Square(200), [&](SharedTransitionScope& scope) {
                    s.scope = &scope;
                    AnimatedContent(rt::Key(int(s.visible.Get())), FillMax({}, Axis::Both), [&scope](rt::Key k) {
                        Box(FillMax({}, Axis::Both), Alignment::TopStart(), false, [&scope, av = AvScope(), k] {
                            auto m = scope.SharedElement({}, scope.RememberSharedContentState("inactive"), av, LinearBounds(10));
                            Box(AlignInBox(SizeMod(m, Dp(50), Dp(50)), Alignment::CenterEnd()));
                            auto n = scope.SharedElement({}, scope.RememberSharedContentState("active"), av, LinearBounds(200));
                            Dp d(k == rt::Key(1) ? 80 : 50);
                            Box(AlignInBox(SizeMod(n, d, d), Alignment::CenterStart()));
                        });
                    }, Plain);
                });
            });
        }, cfg);
    });
    s.Start();
    s.Step(3);
    CHECK(s.Border(Green, { 150, 75, 200, 125 }));
    CHECK(s.Border(Red, { 0, 60, 80, 140 }));
}

TEST(LookaheadVisualDebugUnmatched) {
    Scene s;
    s.Mismatch(false);
    CHECK(s.Border(Red, { 30, 15, 100, 85 }));
    CHECK(s.Border(Red, { 0, 5, 90, 95 }));
    CHECK(s.Border(Green, { 0, 0, 20, 20 }));
    CHECK_EQ(debug::MatchLabel("unmatch1", 0), "unmatch1: 0️⃣ matches");
}

TEST(LookaheadVisualDebugMultipleMatches) {
    Scene s;
    s.Mismatch(true);
    CHECK(std::ranges::any_of(s.draw.commands, [](const Command& c) { return c.color == Red && c.stroke == 7.5f; }));
    CHECK_EQ(debug::MatchLabel("duplicate", 2), "duplicate: 2️⃣ matches");
    CHECK_EQ(debug::MatchLabel("many", 10), "many: > 9️⃣ matches");
}

TEST(LookaheadVisualDebugInactiveElementSharedElement) {
    Scene s;
    s.Content();
    s.Capture();
    CHECK(!s.scope->IsTransitionActive());
    CHECK(!s.Border(Red, Source));
    s.Content(Config{});
    s.Capture();
    CHECK(s.Border(Color::Black(), Source));
}

TEST(LookaheadVisualDebugConfigDefaultValues) {
    Config c;
    CHECK(!c.showKeyLabels);
    CHECK(!c.activeElementColor.Specified());
    CHECK(!LocalLookaheadAnimationVisualDebugConfig.Default());
}

TEST(LookaheadVisualDebugConfigCopyPreservesInternalColors) {
    Config c{ .showKeyLabels = true, .activeElementColor = Red, .overlayColor = Blue, .multipleMatchesColor = Green,
              .unmatchedElementColor = Red, .inactiveElementColor = Clear, .showActiveElementVisualizations = false };
    auto copy = c;
    copy.activeElementColor = Blue;
    CHECK(copy.showKeyLabels && copy.overlayColor == Blue && copy.multipleMatchesColor == Green);
    CHECK(copy.unmatchedElementColor == Red && copy.inactiveElementColor == Clear && !copy.showActiveElementVisualizations);
    auto labels = c;
    labels.showKeyLabels = false;
    CHECK(labels.activeElementColor == Red && c.showKeyLabels && c.activeElementColor == Red);
}

TEST(LookaheadVisualDebugConfigValueEquality) {
    // A native value type rather than a Kotlin object: no identity/hashCode/toString contract.
    const Config a{ true, Blue };
    CHECK_EQ(a, (Config{ true, Blue }));
    CHECK(a != (Config{ false, Blue }));
    CHECK(a != (Config{ true, Green }));
    auto b = a;
    b.overlayColor = Clear;
    CHECK(a != b);
}

TEST(LookaheadVisualDebugPublicDefaultConfig) {
    Scene s;
    s.rule.SetContent([&] {
        rt::Composition::Current()->Provide(LocalLookaheadAnimationVisualDebugConfig, std::optional(Config{}), [&] { s.Shared(); });
    });
    s.Capture();
    CHECK(s.Border(Color::Black(), Source));
    s.Start();
    CHECK(s.Border(Config{}.overlayColor, { 0, 0, 50, 50 }, 0));
    CHECK(s.Border(Color::White(), Source, 5));
    CHECK(std::ranges::any_of(s.draw.commands, [](const Command& c) {
        return c.dashed && c.stroke == 2.5f && c.color != Color::White();
    }));
    CHECK(s.draw.paragraphs.empty());
}

TEST(LookaheadVisualDebugSubtreeColorOverrideWithCopy) {
    std::optional<Config> observed;
    Scene s;
    s.rule.SetContent([&] {
        LookaheadAnimationVisualDebugging([&] {
            Column({}, [&] {
                CustomizedLookaheadAnimationVisualDebugging(Green, [&] {
                    observed = rt::Composition::Current()->Read(LocalLookaheadAnimationVisualDebugConfig);
                    s.Shared();
                });
                CustomizedLookaheadAnimationVisualDebugging(Color::Unspecified(), [&] { s.Shared(true, true); });
            });
        }, Config{ true, Red });
    });
    s.Start();
    CHECK(observed && observed->showKeyLabels && observed->activeElementColor == Green);
    CHECK(s.Border(Green, Source));
    CHECK(!s.Border(Red, Source));
    CHECK(s.Border(Color::White(), Source.Translate({ 0, 50 }), 5));
    CHECK_EQ(s.draw.paragraphs.size(), 4u);
}

TEST(LookaheadVisualDebugSubtreeOverrideWhenDisabledIsNoOp) {
    Scene s;
    s.rule.SetContent([&] { CustomizedLookaheadAnimationVisualDebugging(Green, [&] { s.Shared(); }); });
    s.Start();
    do {
        CHECK(std::ranges::all_of(s.draw.commands, [](const Command& c) { return c.stroke == 0 && (c.color == Blue || c.color == Gray()); }));
        s.Step();
    } while (s.scope->IsTransitionActive());
}

TEST(LookaheadVisualDebugDynamicConfigUpdateDoesNotRecomposeSubtree) {
    rt::State<std::optional<Config>> config{ std::nullopt };
    int compositions = 0;
    Scene s;
    s.rule.SetContent([&] {
        rt::Composition::Current()->Provide(LocalLookaheadAnimationVisualDebugConfig, config.Get(), [&] {
            const rt::Keys stable(1);
            rt::Composition::Current()->Child([&] { ++compositions; s.Shared(); }, {}, &stable);
        });
    });
    s.Start();
    const int before = compositions;
    auto has = [&](Color color) {
        return std::ranges::any_of(s.draw.commands, [color](const Command& c) { return c.color == color; });
    };
    CHECK(!has(Red) && !has(Green));
    for (auto color : { Red, Green, Clear }) {
        config.Set(color == Clear ? std::nullopt : std::optional(Config{ false, color }));
        s.Step();
        CHECK_EQ(has(Red), color == Red);
        CHECK_EQ(has(Green), color == Green);
        CHECK_EQ(compositions, before);
    }
}

TEST(LookaheadVisualDebugShowKeyLabels) {
    Scene s;
    Config cfg = LocalOnly;
    cfg.showKeyLabels = true;
    s.Content(cfg);
    s.Start();
    // The monospace backend measures "key" at 3 x 9 px. Both labels start 10px inside
    // their respective bounds, even though glyphs have no atlas in this host draw.
    CHECK_EQ(s.draw.paragraphs.size(), 2u);
    if (s.draw.paragraphs.size() == 2) {
        const auto& a = s.draw.paragraphs[0];
        const auto& b = s.draw.paragraphs[1];
        CHECK(a.left == 30 && a.top == 20 && a.Width() == 27);
        CHECK(b.left == 10 && b.top == 15 && b.Width() == 27);
    }
}
