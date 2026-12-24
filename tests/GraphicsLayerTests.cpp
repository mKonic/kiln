// Retained graphics layers: a recording replays later with the layer's placement and
// transform; a layer drawn into another layer's recording is drawn by reference; released or
// invisible layers draw nothing. Marker commands (DrawScope::Record) observe the replay.
#include "Check.h"

#include "kiln/foundation/GraphicsLayer.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/Shapes.h"
#include "kiln/ui/DrawInspection.h"

using namespace kiln;
using namespace kiln::foundation;
using kiln::foundation::layer::DrawLayer;

namespace {
    struct Marks {
        int hits = 0;
        gfx::Matrix last;
        // Counts replays that draw (not those into a recording, such as an invisible layer's).
        void Mark(ui::DrawScope& s) { s.Record([this](ui::DrawScope& d) { if (d.IsRecording()) return; ++hits; last = d.CurrentTransform(); }); }
    };
    ui::ContentDrawScope Headless() { return ui::ContentDrawScope(ui::Density{ 1, 1 }, ui::LayoutDirection::Ltr, ui::DrawTarget{}); }
}

TEST(GraphicsLayerReplaysItsRecordingWithItsProperties) {
    Marks m;
    auto a = std::make_shared<layer::GraphicsLayer>();
    a->Record(ui::Density{ 1, 1 }, ui::LayoutDirection::Ltr, { 100, 50 }, [&](ui::DrawScope& s) {
        s.DrawRect(ui::Color(0xffff0000u), {}, { 100, 50 });
        s.Save();
        s.Translate({ 5, 0 });
        m.Mark(s);
        s.Restore();
    });
    CHECK_EQ(int(a->DisplayList().size()), 7);   // the size, rect, save, translate, mark, the size again, restore
    CHECK_EQ(m.hits, 0);                          // recorded, not run
    a->topLeft = { 10, 20 };
    a->scaleX = 2;
    a->pivotOffset = ui::Offset{ 0, 0 };
    auto top = Headless();
    DrawLayer(top, *a);
    CHECK_EQ(m.hits, 1);
    const ui::Offset o = m.last.Map({ 0, 0 }), x = m.last.Map({ 1, 0 });
    CHECK_EQ(o.x, 20.0f);   // topLeft 10 + the recorded 5 scaled by 2
    CHECK_EQ(o.y, 20.0f);
    CHECK_EQ(x.x - o.x, 2.0f);
    a->alpha = 0;
    DrawLayer(top, *a);
    CHECK_EQ(m.hits, 1);
}

TEST(ARecordingIsReplayedWithTheSizeItWasMadeWith) {
    // Brushes that follow the size are resolved as the commands run.
    std::vector<ui::Size> seen;
    auto see = [&](ui::DrawScope& s) { s.Record([&](ui::DrawScope& d) { seen.push_back(d.GetSize()); }); };
    auto scope = Headless();
    ui::DisplayList list;
    scope.BeginRecording(list);
    scope.SetSize({ 100, 50 });
    scope.DrawRect(ui::Color::Red(), {}, { 10, 10 });
    see(scope);
    scope.SetSize({ 30, 20 });
    scope.DrawRect(ui::Color::Red(), {}, { 10, 10 });
    see(scope);
    scope.EndRecording();
    scope.SetSize({ 7, 7 });
    scope.Replay(list);
    CHECK(seen == (std::vector<ui::Size>{ { 100, 50 }, { 30, 20 } }));
    CHECK(scope.GetSize() == (ui::Size{ 7, 7 }));
}

TEST(GraphicsLayerInsideARecordingIsDrawnByReference) {
    Marks m;
    auto a = std::make_shared<layer::GraphicsLayer>(), b = std::make_shared<layer::GraphicsLayer>();
    a->Record(ui::Density{ 1, 1 }, ui::LayoutDirection::Ltr, { 10, 10 }, [&](ui::DrawScope& s) { m.Mark(s); });
    b->Record(ui::Density{ 1, 1 }, ui::LayoutDirection::Ltr, { 10, 10 }, [&](ui::DrawScope& s) { DrawLayer(s, *a); });
    CHECK_EQ(int(b->DisplayList().size()), 1);
    a->Record(ui::Density{ 1, 1 }, ui::LayoutDirection::Ltr, { 10, 10 }, [&](ui::DrawScope& s) { m.Mark(s); m.Mark(s); });
    auto top = Headless();
    DrawLayer(top, *b);
    CHECK_EQ(m.hits, 2);   // what `a` holds now
    a->Release();
    CHECK(a->IsReleased());
    DrawLayer(top, *b);
    CHECK_EQ(m.hits, 2);
}

TEST(RecordingInTheDrawnScopeCapturesItsContent) {
    // drawWithContent { layer.record { drawContent() } }: the content records instead of drawing.
    Marks m;
    auto layer = std::make_shared<layer::GraphicsLayer>();
    auto top = Headless();
    top.SetContent([&] { m.Mark(top); });
    top.Translate({ 7, 0 });
    layer->Record(top, { 20, 20 }, [](ui::ContentDrawScope& s) { s.DrawContent(); });
    CHECK_EQ(m.hits, 0);
    CHECK(!top.IsRecording());
    CHECK_EQ(top.CurrentTransform().Map({ 0, 0 }).x, 7.0f);   // the scope's state is back
    DrawLayer(top, *layer);
    CHECK_EQ(m.hits, 1);
    CHECK_EQ(m.last.Map({ 0, 0 }).x, 7.0f);   // replayed where it is drawn
}

TEST(BlurRadiusSpecShaderComparesByIdentity) {
    int calls = 0;
    auto block = [&](const ui::Density& d, ui::Size size) {
        ++calls;
        return gfx::Brush::VerticalGradient({ ui::Color(0x00000000u), ui::Color(0xff000000u) }, 0, size.height * d.density);
    };
    const BlurRadiusSpec a = BlurRadiusSpec::Shader(ui::Dp(12), block), b = BlurRadiusSpec::Shader(ui::Dp(12), block);
    const BlurRadiusSpec copy = a;
    CHECK(a.kind == BlurRadiusSpec::Kind::Shader && a.stops.size() == 1 && a.stops[0].radius.value == 12);
    CHECK(copy == a && !(a == b));
    const gfx::Brush brush = (*a.shader)(ui::Density{ 2, 1 }, ui::Size{ 10, 20 });
    CHECK(calls == 1 && brush.kind == gfx::Brush::Kind::Linear && brush.end.y == 40);
    bool threw = false;
    try { (void)BlurRadiusSpec::Shader(ui::Dp(-1), block); } catch (const std::invalid_argument&) { threw = true; }
    CHECK(threw);
}

namespace {
    struct BackdropProbe : ui::detail::DrawInspection {
        struct Call { gfx::Matrix m; ui::Rect bounds; std::vector<ui::DrawScope::LayerBlur> blurs; ui::Offset offset; };
        std::vector<Call> calls;
        std::vector<std::string> order;
        void Backdrop(const gfx::Matrix& m, ui::Rect r, const std::vector<ui::DrawScope::LayerBlur>& b, ui::Offset o) override {
            calls.push_back({ m, r, b, o });
            order.push_back("backdrop");
        }
        void Rectangle(const gfx::Matrix&, ui::Rect, ui::Color) override { order.push_back("content"); }
        ui::Rect layer;   // the last one begun
        void Layer(const gfx::Matrix&, ui::Rect r, float) override { order.push_back("layer"); layer = r; }
        // Draws a 100 x 40 layer holding one rectangle, at 2 px a dp.
        void Run(const GraphicsLayerParams& p) {
            calls.clear();
            order.clear();
            ui::ContentDrawScope scope(ui::Density{ 2, 1 }, ui::LayoutDirection::Ltr, ui::DrawTarget{});
            scope.SetSize({ 100, 40 });
            auto* previous = std::exchange(current, this);
            foundation::detail::DrawWithLayerParams(scope, p, [&] { scope.DrawRect(ui::Color::Red(), {}, { 100, 40 }); });
            current = previous;
        }
    };
    float Sigma(float radius) { return 0.57735f * radius + 0.5f; }
}

TEST(BackdropEffectDrawsUnderTheContent) {
    BackdropProbe probe;
    GraphicsLayerParams p;
    p.translationX = 7;
    p.backdropRenderEffect = RenderEffect::Blur(10, 0);
    probe.Run(p);
    CHECK(probe.order == (std::vector<std::string>{ "backdrop", "content" }));
    if (probe.calls.size() != 1) return;
    const auto& c = probe.calls[0];
    CHECK(c.m.e == 7 && c.bounds == (ui::Rect{ 0, 0, 100, 40 }) && c.blurs.size() == 1);
    CHECK(c.blurs[0].sigmaX == Sigma(10) && c.blurs[0].sigmaY == 0 && !c.blurs[0].decal && !c.blurs[0].intensity);
    // With the layer's own alpha and effect, it is part of the layer's image.
    p.alpha = 0.5f;
    probe.Run(p);
    CHECK(probe.order == (std::vector<std::string>{ "layer", "backdrop", "content" }));
    p.renderEffect = RenderEffect::Blur(4, 4);
    probe.Run(p);
    CHECK(probe.order == (std::vector<std::string>{ "layer", "backdrop", "content" }));
    // A fading blur reads its reach past the bounds and outsets; a chain runs input first.
    GraphicsLayerParams chain;
    chain.outsets = LayerOutsets::Symmetric(ui::Dp(0), ui::Dp(5));
    chain.backdropRenderEffect = RenderEffect::Offset(3, 4, std::make_shared<RenderEffect>(
        RenderEffect::Blur(2, 2, gfx::TileMode::Decal, std::make_shared<RenderEffect>(RenderEffect::Blur(6, 6)))));
    probe.Run(chain);
    CHECK(probe.calls.size() == 1 && probe.calls[0].blurs.size() == 2 && probe.calls[0].offset == (ui::Offset{ 3, 4 }));
    if (probe.calls.size() != 1 || probe.calls[0].blurs.size() != 2) return;
    CHECK(probe.calls[0].blurs[0].sigmaX == Sigma(6) && probe.calls[0].blurs[1].decal);
    CHECK_NEAR(probe.calls[0].bounds.left, -10 - 3 * Sigma(2), 1e-4);
    CHECK_NEAR(probe.calls[0].bounds.bottom, 40 + 3 * Sigma(2), 1e-4);
    // Nothing to do: nothing captured.
    GraphicsLayerParams none;
    none.backdropRenderEffect = RenderEffect::Blur(0, 0);
    probe.Run(none);
    CHECK(probe.calls.empty() && probe.order == (std::vector<std::string>{ "content" }));
}

TEST(ModulateAlphaKeepsNestedScopeStateWhenRecordingABackdrop) {
    auto scope = Headless();
    ui::DisplayList list;
    scope.BeginRecording(list);
    scope.BeginModulateAlpha(0.5f);
    scope.Translate({ 10, 0 });
    scope.BeginModulateAlpha(0.5f);
    scope.Translate({ 17, 0 });
    scope.CaptureBackdrop({ 0, 0, 100, 40 });
    scope.DrawBackdrop({}, { 5, 0 });
    scope.EndModulateAlpha();
    CHECK_EQ(scope.CurrentTransform().e, 10.0f);
    scope.DrawRect(ui::Color::Red(), {}, { 20, 20 });
    scope.EndModulateAlpha();
    CHECK_EQ(scope.CurrentTransform().e, 0.0f);
    scope.EndRecording();

    BackdropProbe probe;
    auto* previous = std::exchange(probe.current, &probe);
    scope.Translate({ 3, 0 });
    scope.Replay(list);
    probe.current = previous;
    CHECK_EQ(scope.CurrentTransform().e, 3.0f);
    CHECK(probe.order == (std::vector<std::string>{ "backdrop", "content" }));
    CHECK(probe.calls.size() == 1);
    if (!probe.calls.empty()) CHECK_EQ(probe.calls.front().m.e, 30.0f);
}

TEST(ProjectiveBackdropDrawsBeforeTheContentWithOrWithoutAClip) {
    BackdropProbe probe;
    GraphicsLayerParams p;
    p.rotationX = 25;
    p.rotationY = -35;
    p.originX = 0.2f;
    p.originY = 0.75f;
    p.outsetsPx = { 3, 4, 5, 6 };
    p.backdropRenderEffect = RenderEffect::Offset(8, 2, std::make_shared<RenderEffect>(RenderEffect::Blur(6, 4)));
    for (bool clip : { false, true }) {
        p.clip = clip;
        if (clip) p.clipShape = RoundedCorner(ui::Dp(5));
        probe.Run(p);
        CHECK(probe.order == (std::vector<std::string>{ "layer", "backdrop", "content" }));
        CHECK(probe.calls.size() == 1);
        if (probe.calls.empty()) continue;
        CHECK(probe.calls[0].bounds == (ui::Rect{ -3, -4, 105, 46 }));
        CHECK(probe.calls[0].offset == (ui::Offset{ 8, 2 }));
        CHECK(probe.calls[0].blurs.size() == 1);
    }
    p.renderEffect = RenderEffect::Offset(8, 0);
    probe.Run(p);
    CHECK(probe.order == (std::vector<std::string>{ "layer", "layer", "backdrop", "content" }));
    CHECK(probe.calls.size() == 1);
}

TEST(ProjectiveBackdropMapsEachLayerFootprintAndRejectsCameraPlaneCrossings) {
    namespace project = ui::detail;
    const gfx::Matrix affine{ 2, 0, 0, 3, 200, 100 };
    const std::array<float, 9> inner{ 1, 0, 0, 0, 1, 0, 0.01f, 0, 1 };
    const auto in = project::DeviceProjection(affine, inner);
    const auto out = project::DeviceProjection({}, { 1, 0, 30, 0, 1, 8, 0, 0, 1 });
    CHECK(in && out);
    if (!in || !out) return;
    const auto map = project::MultiplyProjection(*out, *in);
    const auto inverse = project::InvertProjection(map);
    const auto projected = project::ProjectPoint(map, { 250, 190 });
    CHECK(projected && inverse);
    if (!projected || !inverse) return;
    // P maps local (25,30) to (250,190); perspective divides by 1.25 before P applies again.
    CHECK_NEAR(projected->x, 270, 0.001);
    CHECK_NEAR(projected->y, 180, 0.001);
    const auto flat = project::ProjectPoint(*inverse, *projected);
    CHECK(flat);
    if (flat) {
        CHECK_NEAR(flat->x, 250, 0.001);
        CHECK_NEAR(flat->y, 190, 0.001);
    }
    const ui::Rect footprint{ 200, 100, 250, 190 };
    const auto source = project::ProjectRect(map, footprint);
    CHECK(source && source->Contains({ 240, 140 }));
    CHECK(!project::ProjectRect(*in, { -20, 100, 250, 190 }));
    CHECK(!project::InvertProjection({ 0, 0, 0, 0, 0, 0, 0, 0, 1 }));
}


TEST(ProjectiveBackdropKeepsOnlyFlatPixelsProjectingIntoItsParent) {
    namespace project = ui::detail;
    const project::LayerProjection translate{1,0,200, 0,1,0, 0,0,1};
    const ui::Rect window{0,0,100,100};
    auto polygon = project::VisibleFlatPolygon(translate, {-180,20,-80,120}, window);
    CHECK((project::FlatPolygonBounds(polygon) == ui::Rect{-180,20,-100,100}));
    CHECK(project::VisibleFlatPolygon(translate, {-500,20,-400,120}, window).empty());
    const project::LayerProjection horizon{1,0,120, 0,1,0, 0.01,0,1};
    polygon = project::VisibleFlatPolygon(horizon, {-160,0,20,50}, {0,0,200,100});
    CHECK(!polygon.empty());
    if (polygon.empty()) return;
    const auto r = project::FlatPolygonBounds(polygon);
    CHECK_NEAR(r.left, -80, 1e-4);
    for (const auto p : polygon) {
        const auto view = project::ProjectPoint(horizon,p);
        CHECK(view && view->x >= -1e-4f && view->x <= 200.0001f && view->y >= -1e-4f && view->y <= 100.0001f);
    }
}

TEST(BlurSpecsBecomeRenderEffectsWithGrain) {
    BackdropProbe probe;
    GraphicsLayerParams p;
    p.backdropRenderEffect = BlurRadiusSpec::Uniform(ui::Dp(5)).CreateRenderEffect(gfx::TileMode::Clamp, 0.5f);
    probe.Run(p);
    CHECK(probe.calls.size() == 1 && probe.calls[0].blurs.size() == 1);
    if (probe.calls.size() != 1 || probe.calls[0].blurs.size() != 1) return;
    CHECK(probe.calls[0].blurs[0].sigmaX == Sigma(10) && probe.calls[0].blurs[0].grain == 0.5f && probe.calls[0].blurs[0].grainCell == 1);
    const BlurRadiusSpec gradient = BlurRadiusSpec::VerticalGradient(ui::Dp(10), ui::Dp(40));
    p.backdropRenderEffect = gradient.CreateRenderEffect(gfx::TileMode::Decal, 7);
    probe.Run(p);
    CHECK(probe.calls.size() == 1 && probe.calls[0].blurs.size() == 1);
    if (probe.calls.size() != 1 || probe.calls[0].blurs.size() != 1) return;
    const auto& b = probe.calls[0].blurs[0];
    CHECK(b.intensity && b.maxRadius == 80 && b.decal && b.grain == 1);
    CHECK(b.intensity->colors.size() == 2 && (b.intensity->colors[0].argb >> 24) == 64 && (b.intensity->colors[1].argb >> 24) == 255);
    CHECK(probe.calls[0].bounds == (ui::Rect{ 0, 0, 100, 40 }));   // a varying blur stays in the bounds
    CHECK(gradient.CreateRenderEffect(gfx::TileMode::Clamp, NAN).grainIntensity == 0);
    CHECK(gradient.CreateRenderEffect() == gradient.CreateRenderEffect() && !(gradient.CreateRenderEffect() == gradient.CreateRenderEffect(gfx::TileMode::Decal)));
}

TEST(AVaryingBlurThatMaySpillReachesPastItsLayer) {
    BackdropProbe probe;
    GraphicsLayerParams p;
    const BlurRadiusSpec gradient = BlurRadiusSpec::HorizontalGradient(ui::Dp(0), ui::Dp(6));
    p.renderEffect = gradient.CreateRenderEffect(gfx::TileMode::Clamp);
    probe.Run(p);
    CHECK(probe.layer == (ui::Rect{ 0, 0, 100, 40 }));
    p.renderEffect = gradient.CreateRenderEffect(gfx::TileMode::Decal);
    probe.Run(p);
    CHECK(probe.layer == (ui::Rect{ -12, -12, 112, 52 }));   // the largest radius, at 2 px a dp
}

TEST(PointsAndTheirLinesAreDrawnOneByOne) {
    struct Probe : ui::detail::DrawInspection {
        std::vector<int> contours;   // of each path drawn
        void Path(const gfx::Matrix&, const gfx::Path& p, const gfx::Brush&, const gfx::Stroke*) override {
            contours.push_back(int(p.Flatten(gfx::Matrix{}).size()));
        }
    };
    const std::vector<ui::Offset> z{ { 8, 8 }, { 50, 20 }, { 20, 50 }, { 50, 50 } };
    const auto draw = [&](ui::PointMode mode, ui::Color color) {
        Probe probe;
        ui::ContentDrawScope scope(ui::Density{ 1, 1 }, ui::LayoutDirection::Ltr, ui::DrawTarget{});
        auto* previous = std::exchange(ui::detail::DrawInspection::current, &probe);
        scope.DrawPoints(z, mode, color, 6, gfx::StrokeCap::Round);
        ui::detail::DrawInspection::current = previous;
        return probe.contours;
    };
    // Opaque: at once, each line apart so that its corners are caps, not joins.
    CHECK(draw(ui::PointMode::Polygon, ui::Color::Red()) == std::vector<int>{ 3 });
    CHECK(draw(ui::PointMode::Lines, ui::Color::Red()) == std::vector<int>{ 2 });
    CHECK(draw(ui::PointMode::Points, ui::Color::Red()) == std::vector<int>{ 4 });
    // See-through: where two meet, they add up.
    CHECK(draw(ui::PointMode::Polygon, ui::Color::Red().WithAlpha(0.5f)) == (std::vector<int>{ 1, 1, 1 }));
}
