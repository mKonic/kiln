#include "kiln/foundation/CallbackDrawing.h"

#include "kiln/foundation/DrawCache.h"
#include "kiln/foundation/VectorPainter.h"
#include "kiln/ui/Locals.h"

#include <algorithm>
#include <stdexcept>

namespace kiln::foundation {

    namespace {
        using gfx::shapes::CornerRounding;
        using gfx::shapes::RoundedPolygon;

        thread_local std::vector<ui::ContentDrawScope*> t_WithContent;

        gfx::Brush BrushOf(const DrawPaint& p) { return p.brush ? *p.brush : gfx::Brush::SolidColor(p.color); }
        ui::DrawStyle StyleOf(const DrawPaint& p) { return p.stroke ? ui::DrawStyle::Stroke(*p.stroke) : ui::DrawStyle::Fill(); }
        const gfx::ColorFilter* FilterOf(const std::optional<gfx::ColorFilter>& f) { return f ? &*f : nullptr; }

        template<typename T, typename... A>
        T& Kept(rt::Keys keys, rt::Key key, A&&... a) { return rt::Composition::Current()->RememberNew<T>(std::move(keys), key, std::forward<A>(a)...); }

        // A PolygonShape, which is what can be transformed and morphed.
        std::shared_ptr<PolygonShape> Polygonal(const ShapePtr& shape) {
            if (auto p = std::dynamic_pointer_cast<const PolygonShape>(shape)) return p->Copy();
            if (auto c = std::dynamic_pointer_cast<const CornerBasedShape>(shape)) return ToPolygonShape(*c);
            throw std::invalid_argument("only polygon shapes and rounded or cut rectangles can be transformed and morphed");
        }
        CornerRounding Rounding(float radius, float smoothing = 0) { return { std::max(0.0f, radius), std::clamp(smoothing, 0.0f, 1.0f) }; }

        class PainterBy final : public Painter {
        public:
            PainterBy(kiln::Function<void(ui::DrawScope&)> draw, std::optional<ui::Size> size) : m_Draw(std::move(draw)), m_Size(size) {}
            std::optional<ui::Size> IntrinsicSize() const override { return m_Size; }
            void Draw(ui::DrawScope& scope, ui::Size size, float alpha, const gfx::ColorFilter* colorFilter) override {
                if (!m_Draw) return;
                const ui::Size outer = scope.GetSize();
                const bool together = alpha < 1 || colorFilter;
                scope.Save();
                scope.SetSize(size);
                if (together) scope.BeginLayer({ 0, 0, size.width, size.height }, alpha, nullptr, gfx::BlendMode::SrcOver, colorFilter);
                m_Draw(scope);
                if (together) scope.EndLayer();
                scope.SetSize(outer);
                scope.Restore();
            }
        private:
            kiln::Function<void(ui::DrawScope&)> m_Draw;
            std::optional<ui::Size> m_Size;
        };

        ParticleMoment MomentOf(const ParticleSpawnScope& s) { return { s.containerSize, s.density, s.spawnIndex, s.spawnCount, 0 }; }
        ParticleMoment MomentOf(const ParticleUpdateScope& s) { return { s.containerSize, s.density, 0, 0, s.DeltaTimeSeconds() }; }
        void Show(const ParticleData& d, Particle& p) {
            p = { d.centerX, d.centerY, d.width, d.height, d.rotationDegrees, d.alpha, d.color, d.spriteIndex };
        }
        ParticleSpawn<ParticleData> SpawnOf(kiln::Function<void(const ParticleMoment&, ParticleData&)> block) {
            return [block = std::move(block)](ParticleSpawnScope& s, Particle& p, ParticleData& d) {
                d = {};     // the one before it may have used it
                if (block) block(MomentOf(s), d);
                Show(d, p);
            };
        }
        ParticleUpdate<ParticleData> UpdateOf(kiln::Function<bool(const ParticleMoment&, ParticleData&)> block) {
            return [block = std::move(block)](ParticleUpdateScope& s, Particle& p, ParticleData& d) {
                if (block && !block(MomentOf(s), d)) s.Deactivate();
                Show(d, p);
            };
        }
        std::optional<ParticleEmitter<ParticleData>> EmitterOf(ParticleRules& r) {
            if (!r.onSpawn || !(r.particlesPerSecond > 0)) return std::nullopt;
            return ParticleEmitter<ParticleData>(r.particlesPerSecond, SpawnOf(std::move(r.onSpawn)));
        }
    }

    namespace detail {
        DrawsContent::DrawsContent(ui::ContentDrawScope& scope) { t_WithContent.push_back(&scope); }
        DrawsContent::~DrawsContent() { t_WithContent.pop_back(); }
        ui::ContentDrawScope* ContentOf(const ui::DrawScope& scope) {
            for (auto* c : t_WithContent)
                if (static_cast<const ui::DrawScope*>(c) == &scope) return c;
            return nullptr;
        }
    }

    // --- What to draw with -------------------------------------------------------------------------

    PathEffectPtr PathEffectDash(std::vector<float> intervals, float phase) { return gfx::PathEffect::Dash(std::move(intervals), phase); }
    PathEffectPtr PathEffectCorner(float radius) { return gfx::PathEffect::Corner(radius); }
    PathEffectPtr PathEffectStamped(const gfx::Path& shape, float advance, float phase, gfx::PathEffect::StampStyle style) {
        return gfx::PathEffect::Stamped(shape, advance, phase, style);
    }
    PathEffectPtr PathEffectChain(PathEffectPtr outer, PathEffectPtr inner) {
        if (!outer || !inner) return outer ? outer : inner;
        return gfx::PathEffect::Chain(std::move(outer), std::move(inner));
    }
    gfx::ColorFilter ColorFilterLighting(ui::Color multiply, ui::Color add) { return gfx::ColorFilter::Lighting(multiply, add); }
    gfx::ColorFilter ColorFilterSaturation(float saturation) {
        gfx::ColorMatrix m;
        m.SetToSaturation(saturation);
        return gfx::ColorFilter::ColorMatrix(m);
    }

    // --- Shapes and pictures -----------------------------------------------------------------------

    void PaintRect(ui::DrawScope& scope, ui::Offset topLeft, ui::Size size, const DrawPaint& p) {
        scope.DrawRect(BrushOf(p), topLeft, size, p.alpha, StyleOf(p), FilterOf(p.colorFilter), p.blendMode);
    }
    void PaintRoundRect(ui::DrawScope& scope, ui::Offset topLeft, ui::Size size, ui::Offset radius, const DrawPaint& p) {
        scope.DrawRoundRect(BrushOf(p), topLeft, size, radius, p.alpha, StyleOf(p), FilterOf(p.colorFilter), p.blendMode);
    }
    void PaintAll(ui::DrawScope& scope, const DrawPaint& p) { PaintRect(scope, {}, scope.GetSize(), p); }
    void PaintCircle(ui::DrawScope& scope, ui::Offset center, float radius, const DrawPaint& p) {
        scope.DrawCircle(BrushOf(p), radius, center, p.alpha, StyleOf(p), FilterOf(p.colorFilter), p.blendMode);
    }
    void PaintOval(ui::DrawScope& scope, ui::Offset topLeft, ui::Size size, const DrawPaint& p) {
        scope.DrawOval(BrushOf(p), topLeft, size, p.alpha, StyleOf(p), FilterOf(p.colorFilter), p.blendMode);
    }
    void PaintArc(ui::DrawScope& scope, float startAngle, float sweepAngle, bool useCenter, ui::Offset topLeft, ui::Size size, const DrawPaint& p) {
        scope.DrawArc(BrushOf(p), startAngle, sweepAngle, useCenter, topLeft, size, p.alpha, StyleOf(p), FilterOf(p.colorFilter), p.blendMode);
    }
    void PaintLine(ui::DrawScope& scope, ui::Offset start, ui::Offset end, const DrawPaint& p) {
        const gfx::Stroke s = p.stroke.value_or(gfx::Stroke{});
        scope.DrawLine(BrushOf(p), start, end, s.width, s.cap, s.pathEffect, p.alpha, FilterOf(p.colorFilter), p.blendMode);
    }
    void PaintPoints(ui::DrawScope& scope, const std::vector<ui::Offset>& points, ui::PointMode mode, const DrawPaint& p) {
        const gfx::Stroke s = p.stroke.value_or(gfx::Stroke{});
        scope.DrawPoints(points, mode, BrushOf(p), s.width, s.cap, s.pathEffect, p.alpha, FilterOf(p.colorFilter), p.blendMode);
    }
    void PaintPath(ui::DrawScope& scope, const gfx::Path& path, const DrawPaint& p) {
        scope.DrawPath(path, BrushOf(p), p.alpha, StyleOf(p), FilterOf(p.colorFilter), p.blendMode);
    }
    void PaintImage(ui::DrawScope& scope, const gfx::ImageBitmap& image, ui::Offset topLeft, ui::Size size, const DrawPaint& p,
                    std::optional<ui::Rect> source, gfx::FilterQuality quality) {
        if (!image) return;
        const ui::Rect from = source.value_or(ui::Rect{ 0, 0, float(image.Width()), float(image.Height()) });
        scope.Save();
        if (p.blendMode != gfx::BlendMode::SrcOver) scope.SetBlendMode(p.blendMode);
        scope.DrawImage(image, from, topLeft, size, p.alpha, FilterOf(p.colorFilter), quality);
        scope.Restore();
    }
    void PaintMesh(ui::DrawScope& scope, const PaintedMesh& mesh, const DrawPaint& p) {
        const std::size_t n = mesh.positions.size();
        if (!mesh.texturePositions.empty() && mesh.texturePositions.size() != n) throw std::invalid_argument("a mesh needs one texture position for each position");
        if (!mesh.colors.empty() && mesh.colors.size() != n) throw std::invalid_argument("a mesh needs one colour for each position");
        gfx::Vertices v{ mesh.mode, mesh.positions, mesh.texturePositions, mesh.colors, {} };
        v.indices.reserve(mesh.indices.size());
        for (int i : mesh.indices) {
            if (i < 0 || std::size_t(i) >= n || i > 0xffff) throw std::invalid_argument("a mesh index has no position");
            v.indices.push_back(std::uint16_t(i));
        }
        scope.DrawVertices(v, BrushOf(p), p.alpha, FilterOf(p.colorFilter), p.blendMode);
    }
    void PaintShadow(ui::DrawScope& scope, ShapePtr shape, ui::Offset topLeft, ui::Size size, float elevation, ui::Color ambientColor, ui::Color spotColor) {
        const gfx::Outline outline = (shape ? shape : RectangleShape())->CreateOutline(size, scope.Direction(), scope);
        scope.Save();
        scope.Translate(topLeft);
        scope.DrawShadow(outline, elevation, ambientColor, spotColor);
        scope.Restore();
    }
    void PaintPainter(ui::DrawScope& scope, std::shared_ptr<Painter> painter, ui::Size size, float alpha, const std::optional<gfx::ColorFilter>& colorFilter) {
        if (painter) painter->Draw(scope, size, alpha, FilterOf(colorFilter));
    }

    void PaintSkew(ui::DrawScope& scope, float x, float y) { scope.Skew(x, y); }
    void PaintTransform(ui::DrawScope& scope, float a, float b, float c, float d, float e, float f) { scope.Concat(gfx::Matrix{ a, b, c, d, e, f }); }
    void PaintClipRect(ui::DrawScope& scope, ui::Rect rect, ui::ClipOp op) { scope.ClipRect(rect, op); }
    void PaintClipPath(ui::DrawScope& scope, const gfx::Path& path, ui::ClipOp op) { scope.ClipPath(path, op); }
    void PaintInset(ui::DrawScope& scope, float left, float top, float right, float bottom, const kiln::Function<void(ui::DrawScope&)>& draw) {
        if (draw) scope.Inset(left, top, right, bottom, draw);
    }
    void PaintTogether(ui::DrawScope& scope, const DrawPaint& p, const kiln::Function<void(ui::DrawScope&)>& draw) {
        if (!draw) return;
        const ui::Size size = scope.GetSize();
        scope.Save();
        scope.BeginLayer({ 0, 0, size.width, size.height }, p.alpha, nullptr, p.blendMode, FilterOf(p.colorFilter));
        draw(scope);
        scope.EndLayer();
        scope.SetSize(size);
        scope.Restore();
    }

    // --- Text ---------------------------------------------------------------------------------------

    TextLayoutResult MeasureText(TextMeasurer& measurer, const std::string& text, const TextStyle& style, const MeasureTextOptions& options) {
        return MeasureAnnotatedText(measurer, AnnotatedString(text), style, options);
    }
    TextLayoutResult MeasureAnnotatedText(TextMeasurer& measurer, const AnnotatedString& text, const TextStyle& style, const MeasureTextOptions& o) {
        return measurer.Measure(text, style, o.overflow, o.softWrap, o.maxLines, {}, o.constraints,
                                o.rtl ? std::optional(*o.rtl ? ui::LayoutDirection::Rtl : ui::LayoutDirection::Ltr) : std::nullopt, std::nullopt, o.skipCache);
    }

    // --- Layers --------------------------------------------------------------------------------------

    void DrawnLayer::Record(ui::DrawScope& scope, const kiln::Function<void(ui::DrawScope&)>& draw, std::optional<ui::IntSize> size) {
        const ui::IntSize s = size.value_or(ui::IntSize{ int(scope.GetSize().width), int(scope.GetSize().height) });
        // Every scope a frame draws with is a ContentDrawScope (the owner makes them).
        m_Layer->Record(static_cast<ui::ContentDrawScope&>(scope), s, [&draw](ui::ContentDrawScope& d) { if (draw) draw(d); });
    }
    void DrawnLayer::Draw(ui::DrawScope& scope) const { layer::DrawLayer(scope, *m_Layer); }
    void DrawnLayer::SetLook(const GraphicsLayerParams& look) { static_cast<GraphicsLayerParams&>(*m_Layer) = look; }
    void DrawnLayer::SetRectOutline(ui::Offset topLeft, std::optional<ui::Size> size) { m_Layer->SetRectOutline(topLeft, size.value_or(ui::Size{ -1, -1 })); }
    void DrawnLayer::SetRoundRectOutline(float cornerRadius, ui::Offset topLeft, std::optional<ui::Size> size) {
        m_Layer->SetRoundRectOutline(topLeft, size.value_or(ui::Size{ -1, -1 }), cornerRadius);
    }
    gfx::ImageBitmap DrawnLayer::ToImageBitmap() const { return m_Owner ? m_Layer->ToImageBitmap(*m_Owner) : gfx::ImageBitmap{}; }

    DrawnLayer& RememberDrawnLayer(rt::Key key) {
        auto& c = *rt::Composition::Current();
        ui::Owner* owner = c.Read(ui::LocalOwner);
        layer::GraphicsLayerPtr made = layer::RememberGraphicsLayer();
        return Kept<DrawnLayer>(rt::Keys(reinterpret_cast<std::uintptr_t>(made.get()), reinterpret_cast<std::uintptr_t>(owner)), key, made, owner);
    }

    // --- Drawing that prepares things once ------------------------------------------------------------

    DrawnLayer& CachedDrawing::ObtainLayer() {
        m_Layers.push_back(std::make_unique<DrawnLayer>(m_Scope.ObtainGraphicsLayer()));
        return *m_Layers.back();
    }
    void CachedDrawing::Record(DrawnLayer& layer, const kiln::Function<void(ui::DrawScope&)>& draw, std::optional<ui::IntSize> size) {
        m_Scope.Record(*layer.Get(), [&draw](ui::ContentDrawScope& d) {
            detail::DrawsContent content(d);
            if (draw) draw(d);
        }, size);
    }
    void CachedDrawing::OnDrawBehind(kiln::Function<void(ui::DrawScope&)> draw) { m_Draw = std::move(draw); m_WithContent = false; }
    void CachedDrawing::OnDrawWithContent(kiln::Function<void(ui::DrawScope&)> draw) { m_Draw = std::move(draw); m_WithContent = true; }

    Modifier DrawCached(Modifier m, kiln::Function<void(CachedDrawing&)> build) {
        // The layers are what the drawing callback uses: they go when it does.
        return DrawWithCache(std::move(m), [build = std::move(build)](CacheDrawScope& scope) {
            auto layers = std::make_shared<CachedDrawing::Layers>();
            CachedDrawing drawing(scope, *layers);
            if (build) build(drawing);
            if (!drawing.m_Draw) return scope.OnDrawWithContent([layers](ui::ContentDrawScope& d) { d.DrawContent(); });
            if (!drawing.m_WithContent) return scope.OnDrawBehind([layers, draw = std::move(drawing.m_Draw)](ui::DrawScope& d) { draw(d); });
            return scope.OnDrawWithContent([layers, draw = std::move(drawing.m_Draw)](ui::ContentDrawScope& d) {
                detail::DrawsContent content(d);
                draw(d);
            });
        });
    }

    // --- Painters ------------------------------------------------------------------------------------

    std::shared_ptr<Painter> RememberImagePainter(const gfx::ImageBitmap& image, gfx::FilterQuality quality, rt::Key key) {
        return Kept<std::shared_ptr<Painter>>(rt::Keys(image.Id(), int(quality)), key, std::make_shared<BitmapPainter>(image, quality));
    }
    std::shared_ptr<Painter> RememberImageVectorPainter(const gfx::vector::ImageVectorPtr& image, rt::Key key) { return RememberVectorPainter(image, key); }
    std::shared_ptr<Painter> RememberColorPainter(ui::Color color, rt::Key key) {
        return Kept<std::shared_ptr<Painter>>(rt::Keys(color.argb), key, std::make_shared<ColorPainter>(color));
    }
    // These have what they were last given: a new painter each time.
    std::shared_ptr<Painter> RememberBrushPainter(const gfx::Brush& brush, rt::Key) { return std::make_shared<BrushPainter>(brush); }
    std::shared_ptr<Painter> RememberPainterBy(kiln::Function<void(ui::DrawScope&)> draw, std::optional<ui::Size> intrinsicSize, rt::Key) {
        return std::make_shared<PainterBy>(std::move(draw), intrinsicSize);
    }
    std::shared_ptr<Painter> RememberMeshGradient(int rows, int columns, kiln::Function<void(MeshGradientScope&)> block, bool bicubicColor, rt::Key) {
        return std::make_shared<MeshGradientPainter>(rows, columns, bicubicColor, std::move(block));
    }

    // --- Particles -------------------------------------------------------------------------------------

    const TextureAtlas& RememberAtlas(const kiln::Function<void(TextureAtlasScope&)>& block, std::int64_t version, rt::Key key) {
        return RememberTextureAtlas(block, rt::Keys(version), key);
    }
    int ParticleSystem::Spawn(int count, const kiln::Function<void(const ParticleMoment&, ParticleData&)>& onSpawn) { return m_State.Spawn(count, SpawnOf(onSpawn)); }
    void ParticleSystem::Update(std::int64_t deltaTimeNanos, const kiln::Function<bool(const ParticleMoment&, ParticleData&)>& onUpdate) {
        m_State.Update(deltaTimeNanos, UpdateOf(onUpdate));
    }
    ParticleSystem& RememberParticleSystem(int maxParticles, rt::Key key) { return Kept<ParticleSystem>(rt::Keys(maxParticles), key, maxParticles); }
    Modifier ShowParticles(Modifier m, ParticleSystem& particles, const TextureAtlas& atlas, ParticleRules rules) {
        auto emitter = EmitterOf(rules);
        return Particles(std::move(m), particles.State(), atlas, UpdateOf(std::move(rules.onUpdate)), std::move(emitter), rules.blendMode);
    }
    Modifier SimulateParticlesBy(Modifier m, ParticleSystem& particles, ParticleRules rules) {
        auto emitter = EmitterOf(rules);
        return SimulateParticles(std::move(m), particles.State(), UpdateOf(std::move(rules.onUpdate)), std::move(emitter));
    }
    void PaintParticles(ui::DrawScope& scope, ParticleSystem& particles, const TextureAtlas& atlas, gfx::BlendMode blendMode) {
        DrawParticles(scope, particles.State(), atlas, blendMode);
    }

    // --- Polygons --------------------------------------------------------------------------------------

    ShapePtr ShapeRegularPolygon(int corners, PolygonCornerRounding rounding) { return PolygonShape::RegularPolygon(corners, rounding); }
    ShapePtr ShapeStar(int points, float innerRadiusRatio, PolygonCornerRounding rounding, std::optional<PolygonCornerRounding> innerRounding) {
        return PolygonShape::Star(points, innerRadiusRatio, rounding, innerRounding);
    }
    ShapePtr ShapePill(float smoothing) { return PolygonShape::Pill(smoothing); }
    ShapePtr ShapePillStar(int points, float innerRadiusRatio, float vertexSpacing, float startLocation, PolygonCornerRounding rounding,
                           std::optional<PolygonCornerRounding> innerRounding) {
        return PolygonShape::PillStar(points, innerRadiusRatio, vertexSpacing, startLocation, rounding, innerRounding);
    }
    ShapePtr ShapePolygonRectangle(PolygonCornerRounding topStart, PolygonCornerRounding topEnd, PolygonCornerRounding bottomEnd, PolygonCornerRounding bottomStart) {
        return PolygonShape::Rectangle(topStart, topEnd, bottomEnd, bottomStart);
    }
    ShapePtr ShapeFromPoints(const std::vector<ui::Offset>& points, const std::vector<PolygonCornerRounding>& roundings) {
        if (points.size() < 3) throw std::invalid_argument("a shape needs three points");
        if (roundings.size() > 1 && roundings.size() != points.size()) throw std::invalid_argument("a shape needs one rounding, or one for each point");
        return PolygonShape::FromBuilder([points, roundings](PolygonShapeScope& s) {
            std::vector<ui::Offset> at;
            for (const ui::Offset& p : points) at.push_back({ p.x * s.size.width, p.y * s.size.height });
            if (roundings.size() > 1) return s.Polygon(std::move(at), roundings);
            return s.Polygon(std::move(at), kUnspecifiedOffset, roundings.empty() ? PolygonCornerRounding{} : roundings[0]);
        });
    }
    ShapePtr ShapeTransformed(ShapePtr shape, kiln::Function<void(PolygonShapeTransformScope&)> transform) {
        auto p = Polygonal(shape);
        if (transform) p->Transform(std::move(transform));
        return p;
    }
    ShapePtr ShapeMorph(ShapePtr start, ShapePtr end, kiln::Function<float()> progress) {
        return MorphPolygonShape(Polygonal(start), Polygonal(end), std::move(progress));
    }

    RoundedPolygon PolygonRegular(int corners, float radius, ui::Offset center, float rounding, float smoothing) {
        return RoundedPolygon::Regular(corners, radius, center.x, center.y, Rounding(rounding, smoothing));
    }
    RoundedPolygon PolygonStar(int points, float radius, float innerRadius, float rounding, float innerRounding, ui::Offset center) {
        return gfx::shapes::Star(points, radius, innerRadius, Rounding(rounding), Rounding(innerRounding), nullptr, center.x, center.y);
    }
    RoundedPolygon PolygonFromPoints(const std::vector<ui::Offset>& points, float rounding, float smoothing) {
        std::vector<float> at;
        for (const ui::Offset& p : points) at.insert(at.end(), { p.x, p.y });
        return RoundedPolygon::FromVertices(at, Rounding(rounding, smoothing));
    }
    void PolygonToPath(const RoundedPolygon& polygon, gfx::Path& path) { path.AddPath(polygon.ToPath()); }
    void PolygonMorph::ToPath(float progress, gfx::Path& path) const { path.AddPath(m_Morph.ToPath(progress)); }
    ui::Rect PolygonMorph::Bounds() const {
        const auto b = m_Morph.CalculateBounds();
        return { b[0], b[1], b[2], b[3] };
    }
    PolygonMorph& RememberPolygonMorph(const RoundedPolygon& start, const RoundedPolygon& end, std::int64_t version, rt::Key key) {
        return Kept<PolygonMorph>(rt::Keys(version), key, start, end);
    }

}
