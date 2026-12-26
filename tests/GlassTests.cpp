#include "Check.h"
#include "DrawInspection.h"

#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Scroll.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/glass/Parts.h"

#include <cmath>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::glass;
using namespace kiln::test;
using namespace kiln::ui;

namespace {
    // Every DrawGlass batch of a frame, its pieces in window pixels.
    struct GlassInspection : ui::detail::DrawInspection {
        struct Draw { std::vector<GlassPiece> pieces; GlassOptics optics; };
        std::vector<Draw> draws;
        void Glass(const gfx::Matrix& m, const std::vector<GlassPiece>& pieces, const GlassOptics& optics) override {
            draws.push_back({ pieces, optics });
            for (GlassPiece& p : draws.back().pieces) p.rect = test::DrawInspection::Map(m, p.rect);
        }
        void Capture(ComposeUiTest& rule) {
            draws.clear();
            auto* previous = std::exchange(current, this);
            rule.Owner().Draw({});
            current = previous;
        }
    };
    Modifier At(Dp x, Dp y, Dp w, Dp h) { return SizeMod(OffsetMod(Modifier{}, x, y), w, h); }
    bool Near(Rect a, Rect b) {
        return std::abs(a.left - b.left) < 0.01f && std::abs(a.top - b.top) < 0.01f && std::abs(a.right - b.right) < 0.01f && std::abs(a.bottom - b.bottom) < 0.01f;
    }
    float Linear(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
}

TEST(FrostedGlassKeepsTextReadableOverAnything) {
    for (const bool dark : { false, true })
        for (const float strength : { 0.0f, 0.5f, 1.0f }) {
            const auto o = GlassOpticsFor(GlassLook::Frosted(dark), dark, strength, false, 60, Density{ 1, 1 });
            // Black behind light glass, white behind dark: the worst each can be read on.
            CHECK((dark ? 1.05f / (Linear(o.lightest) + 0.05f) : (Linear(o.darkest) + 0.05f) / 0.05f) >= 4.5f);
        }
}

TEST(GlassStrengthGoesFromTheLookThroughFrostedToSolid) {
    const Density d{ 1, 1 };
    GlassLook own;
    own.edge = Dp(10);
    own.bend = 0.5f;
    own.blur = Dp(1);
    own.lightest = 0.7f;
    const auto as = GlassOpticsFor(own, false, 0, false, 60, d);
    CHECK(as.lensDepth == 10 && as.lensBend == 5 && as.blurSigma == 1 && as.lightest == 0.7f && as.solidity == 0);
    CHECK(GlassOpticsFor(own, false, 0, false, 20, d).lensDepth == 8);   // a small piece's edge is narrower
    const auto half = GlassOpticsFor(own, false, 0.5f, false, 60, d);
    CHECK(half.darkest == GlassLook::Frosted().darkest && half.solidity == 0);
    CHECK(GlassOpticsFor(own, false, 1, false, 60, d).solidity == 1);
    CHECK(GlassOpticsFor(own, false, 0, true, 60, d).solidity == 1);   // high-contrast text
}

TEST(LayeredGlassReadsInItsInkAndTurnsSolid) {
    const Density d{ 1, 1 };
    for (const auto material : { GlassMaterial::Small, GlassMaterial::Medium, GlassMaterial::Large })
        for (const bool dark : { false, true }) {
            const auto o = GlassOpticsFor(GlassLook::Of(material), dark, 0, false, 60, d);
            CHECK(o.material && o.material == GlassOpticsFor(GlassLook::Of(material), dark, 0, false, 60, d).material);
            CHECK(o.rimLight == 0 && o.shadowAlpha == 0);   // its own layers do that
            CHECK(o.material->Shown(1) >= o.material->Shown(0));
            CHECK(GlassOpticsFor(GlassLook::Of(material), dark, 1, false, 60, d).solidity == 1);
        }
    const auto large = [&](bool dark) { return GlassOpticsFor(GlassLook::Of(GlassMaterial::Large), dark, 0, false, 60, d).material; };
    CHECK(large(false)->Shown(0) > 0.6f && large(true)->Shown(1) < 0.4f);
    CHECK(!GlassOpticsFor(GlassLook::Clear(), false, 0, false, 60, d).material);
}

TEST(GlassTakesItsLookFromTheThemeOrItsOwnStyle) {
    ComposeUiTest rule;
    GlassLook own;
    own.lightest = 0.5f;
    rule.SetContent([&] {
        GlassTheme(GlassLook::Soft(), false, 0, [&] {
            Box(Glass(At(Dp(0), Dp(0), Dp(40), Dp(40))));
            Box(Glass(At(Dp(0), Dp(60), Dp(40), Dp(40)), GlassStyle{}.Look(own)));
        });
    });
    rule.WaitForIdle();
    GlassInspection draw;
    draw.Capture(rule);
    CHECK(draw.draws.size() == 2);
    if (draw.draws.size() != 2) return;
    CHECK(std::abs(draw.draws[0].optics.blurSigma - GlassLook::Soft().blur.value * rule.Owner().GetDensity().density) < 0.01f);
    CHECK(draw.draws[1].optics.lightest == 0.5f);
}

TEST(GlassPiecesClusterWithinTheirMergeDistance) {
    const auto at = [](float x) { GlassPiece p; p.rect = { x, 0, x + 10, 10 }; return p; };
    CHECK(GlassClusters({ at(0), at(30), at(15) }, 0).size() == 3);
    // 0..10, 15..25, 30..40: neighbours are 5 apart, so the middle one joins all three.
    const auto joined = GlassClusters({ at(0), at(30), at(15) }, 6);
    CHECK(joined.size() == 1 && joined[0].size() == 3);
    CHECK(GlassClusters({ at(0), at(200) }, 6).size() == 2);
    std::vector<GlassPiece> many(kMaxGlassPieces + 3, at(0));
    const auto split = GlassClusters(many, 6);
    CHECK(split.size() == 2 && split[0].size() == kMaxGlassPieces && split[1].size() == 3);
}

TEST(GlassDrawsBehindItsContentAndNoneDrawsNothing) {
    ComposeUiTest rule;
    rule.SetContent([] {
        Box(Glass(At(Dp(10), Dp(20), Dp(100), Dp(40)), GlassStyle{}.Tint(Color::Blue())));
        Box(Glass(At(Dp(0), Dp(0), Dp(30), Dp(30)), GlassStyle::None()));
    });
    rule.WaitForIdle();
    GlassInspection draw;
    draw.Capture(rule);
    CHECK(draw.draws.size() == 1);
    if (draw.draws.size() != 1) return;
    const float k = rule.Owner().GetDensity().density;
    const auto& p = draw.draws[0].pieces.at(0);
    CHECK(Near(p.rect, { 10 * k, 20 * k, 110 * k, 60 * k }));
    CHECK(std::abs(p.radii[0] - 20 * k) < 0.01f && p.tint.Alpha() > 0.8f && p.tint.Alpha() < 0.9f);
}

TEST(GlassGroupDrawsItsPiecesTogetherWhereTheyAre) {
    ComposeUiTest rule;
    rt::State<float> shift{ 0 };
    rule.SetContent([&] {
        Box(GlassGroup(SizeMod(Modifier{}, Dp(200), Dp(200)), Dp(10)), Alignment::TopStart(), false, [&] {
            Box(Glass(At(Dp(0), Dp(0), Dp(40), Dp(40))));
            Box(Glass(SizeMod(GraphicsLayer(OffsetMod(Modifier{}, Dp(45), Dp(0)), [&](GraphicsLayerParams& p) {
                p.translationX = shift.Get();
                p.scaleX = p.scaleY = 0.5f;
            }), Dp(40), Dp(40))));
        });
    });
    rule.WaitForIdle();
    GlassInspection draw;
    draw.Capture(rule);
    const float k = rule.Owner().GetDensity().density;
    CHECK(draw.draws.size() == 1);
    if (draw.draws.size() != 1) return;
    CHECK(draw.draws[0].pieces.size() == 2);
    CHECK(std::abs(draw.draws[0].optics.merge - 20 * k) < 0.01f);
    // Half the size about its centre, corners with it.
    CHECK(Near(draw.draws[0].pieces.at(1).rect, { 55 * k, 10 * k, 75 * k, 30 * k }));
    CHECK(std::abs(draw.draws[0].pieces[1].radii[0] - 10 * k) < 0.01f);
    // A layer that moves takes its piece along, here out of reach of the other.
    shift.Set(100 * k);
    rule.WaitForIdle();
    draw.Capture(rule);
    CHECK(draw.draws.size() == 2 || (draw.draws.size() == 1 && draw.draws[0].pieces.size() == 1));
    bool found = false;
    for (const auto& d : draw.draws) for (const auto& p : d.pieces) found |= Near(p.rect, { 155 * k, 10 * k, 175 * k, 30 * k });
    CHECK(found);
}

TEST(InteractiveGlassGrowsAndGlowsUnderThePress) {
    ComposeUiTest rule;
    const auto source = std::make_shared<MutableInteractionSource>();
    rule.SetContent([&] { Box(Glass(At(Dp(20), Dp(20), Dp(100), Dp(40)), GlassStyle{}.Interactive(), CornerShape::Pill(), source)); });
    rule.WaitForIdle();
    GlassInspection draw;
    draw.Capture(rule);
    CHECK(draw.draws.size() == 1);
    if (draw.draws.size() != 1) return;
    const float rest = draw.draws[0].pieces[0].rect.Width();
    CHECK(draw.draws[0].pieces[0].glow == 0);
    const auto id = source->Start(Interaction::Kind::Press, { 5, 6 });
    rule.WaitForIdle();
    draw.Capture(rule);
    CHECK(draw.draws[0].pieces[0].glow > 0.99f && draw.draws[0].pieces[0].press == (Offset{ 5, 6 }));
    CHECK(draw.draws[0].pieces[0].rect.Width() > rest + 1);
    source->End(Interaction::Kind::Press, id);
    rule.WaitForIdle();
    draw.Capture(rule);
    CHECK(std::abs(draw.draws[0].pieces[0].rect.Width() - rest) < 0.1f);
}

TEST(GlassFollowsTheFadesAroundItAndFadesItself) {
    ComposeUiTest rule;
    rt::State<float> alpha{ 0.5f };
    rt::State<bool> on{ true };
    rule.SetContent([&] {
        const GlassStyle style = on.Get() ? GlassStyle{} : GlassStyle::None();
        Box(GlassGroup(SizeMod(Modifier{}, Dp(200), Dp(200))), Alignment::TopStart(), false, [&, style] {
            Box(GraphicsLayer(Modifier{}, [&](GraphicsLayerParams& p) { p.alpha = alpha.Get(); }), Alignment::TopStart(), false,
                [style] { Box(Glass(At(Dp(0), Dp(0), Dp(40), Dp(40)), style)); });
        });
    });
    rule.WaitForIdle();
    GlassInspection draw;
    draw.Capture(rule);
    CHECK(draw.draws.size() == 1 && std::abs(draw.draws[0].pieces[0].presence - 0.5f) < 0.01f);
    alpha.Set(1);
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    on.Set(false);
    rule.MainClock().AdvanceTimeBy(80);
    draw.Capture(rule);
    CHECK(draw.draws.size() == 1 && draw.draws[0].pieces[0].presence > 0 && draw.draws[0].pieces[0].presence < 1);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    draw.Capture(rule);
    CHECK(draw.draws.empty());
}

TEST(GlassMenuGrowsOutOfItsButtonAndBack) {
    ComposeUiTest rule;
    rt::State<bool> open{ false };
    int chosen = 0;
    rule.SetContent([&] {
        Box(Padding(Modifier{}, Dp(20)), Alignment::TopStart(), false, [&] {
            GlassMenu(open.Get(), [&] { open.Set(false); }, [&] { GlassButton([&] { open.Set(true); }, [] { GlassText("More"); }); },
                      [&] { GlassMenuItem("Share", [&] { ++chosen; }); });
        });
    });
    rule.WaitForIdle();
    GlassInspection draw;
    draw.Capture(rule);
    CHECK(draw.draws.size() == 1);
    if (draw.draws.size() != 1) return;
    const Rect button = draw.draws[0].pieces[0].rect;
    rule.OnNodeWithText("More").PerformClick();
    rule.WaitForIdle();
    draw.Capture(rule);
    CHECK(open.Get() && draw.draws.size() == 1);   // the button became the menu
    if (draw.draws.size() != 1) return;
    CHECK(std::abs(draw.draws[0].pieces[0].rect.Width() - 250 * rule.Owner().GetDensity().density) < 0.5f);
    rule.OnNodeWithText("Share").PerformClick();
    rule.WaitForIdle();
    CHECK(chosen == 1 && !open.Get());
    draw.Capture(rule);
    CHECK(draw.draws.size() == 1 && Near(draw.draws[0].pieces[0].rect, button));
}

TEST(GlassPartsUpdateOnTheirOwn) {
    // Each part's content reads a state itself, so it alone composes again once its caller is done.
    ComposeUiTest rule;
    rt::State<int> n{ 0 };
    rt::State<bool> sheet{ true };
    rule.SetContent([&] {
        const auto text = [&n](std::string name) { return [&n, name] { GlassText(name + std::to_string(n.Get())); }; };
        Column(FillMax(Modifier{}, Axis::Both), [&, text] {
            GlassToolbar([text] {
                GlassButton([] {}, text("button"));
                GlassButtonGroup([text] { GlassButton([] {}, text("grouped")); });
            });
            GlassTabBar(0, [](int) {}, { { "Tab", [&n](Color) { GlassText("icon" + std::to_string(n.Get())); } } });
        });
        GlassSheet(sheet.Get(), [&] { sheet.Set(false); }, text("sheet"));
    });
    rule.WaitForIdle();
    n.Set(1);
    rule.WaitForIdle();
    for (const char* name : { "button1", "grouped1", "sheet1" }) rule.OnNodeWithText(name).AssertExists();
    sheet.Set(false);
    rule.WaitForIdle();
    rule.OnNodeWithText("sheet1").AssertDoesNotExist();
}

TEST(GlassSwitchSliderAndTabBarReportWhatIsAskedFor) {
    ComposeUiTest rule;
    rt::State<bool> on{ false };
    rt::State<float> value{ 0.5f };
    rt::State<int> tab{ 0 };
    rule.SetContent([&] {
        Column(Width(Modifier{}, Dp(300)), [&] {
            GlassSwitch(on.Get(), [&](bool v) { on.Set(v); }, TestTag(Modifier{}, "switch"));
            GlassSlider(value.Get(), [&](float v) { value.Set(v); }, TestTag(Modifier{}, "slider"));
            GlassTabBar(tab.Get(), [&](int i) { tab.Set(i); }, { { "One", {} }, { "Two", {} }, { "Three", {} } }, TestTag(Modifier{}, "tabs"));
        });
    });
    rule.OnNodeWithTag("switch").PerformClick();
    rule.WaitForIdle();
    CHECK(on.Get());
    rule.OnNodeWithTag("switch").PerformTouchInput([](TouchInjectionScope& s) { s.SwipeLeft(); });
    rule.WaitForIdle();
    CHECK(!on.Get());
    rule.OnNodeWithTag("slider").PerformTouchInput([](TouchInjectionScope& s) { s.SwipeRight(); });
    rule.WaitForIdle();
    CHECK(value.Get() == 1);
    rule.OnNodeWithText("Two").PerformClick();
    rule.WaitForIdle();
    CHECK(tab.Get() == 1);
    rule.OnNodeWithTag("tabs").PerformTouchInput([](TouchInjectionScope& s) { s.SwipeRight(); });
    rule.WaitForIdle();
    CHECK(tab.Get() == 2);
}
