#pragma once

// Drawing as plain values and callbacks, for languages without C++'s overloads and templates (the C API,
// kiln++ and Rust). C++ apps use kiln/ui/Draw.h, DrawCache.h, GraphicsLayer.h, MeshGradient.h,
// Particles.h, PolygonShape.h and kiln/graphics.

#include "kiln/Internal.h"
#include "kiln/LongLived.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/DrawCache.h"
#include "kiln/foundation/GraphicsLayer.h"
#include "kiln/foundation/Image.h"
#include "kiln/foundation/MeshGradient.h"
#include "kiln/foundation/Particles.h"
#include "kiln/foundation/PolygonShape.h"
#include "kiln/foundation/TextureAtlas.h"
#include "kiln/foundation/text/TextMeasurer.h"
#include "kiln/graphics/PathEffect.h"
#include "kiln/graphics/Vertices.h"
#include "kiln/graphics/shapes/Morph.h"
#include "kiln/graphics/shapes/Shapes.h"
#include "kiln/graphics/vector/ImageVector.h"
#include "kiln/ui/Draw.h"

#include <climits>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kiln::foundation {

    namespace detail {
        // The scopes that have content of their own to draw, innermost last: what C's
        // kiln_draw_content may draw.
        struct DrawsContent {
            explicit DrawsContent(ui::ContentDrawScope& scope);
            ~DrawsContent();
            DrawsContent(const DrawsContent&) = delete;
            DrawsContent& operator=(const DrawsContent&) = delete;
        };
        ui::ContentDrawScope* ContentOf(const ui::DrawScope& scope);   // null: it has none
    }

    // --- What to draw with -------------------------------------------------------------------------

    struct DrawPaint {
        ui::Color color = ui::Color::Black();
        std::optional<gfx::Brush> brush;             // instead of the colour
        float alpha = 1;
        std::optional<gfx::Stroke> stroke;           // unset: filled
        std::optional<gfx::ColorFilter> colorFilter;
        gfx::BlendMode blendMode = gfx::BlendMode::SrcOver;   // with what is there already
    };

    using PathEffectPtr = std::shared_ptr<const gfx::PathEffect>;
    // On and off lengths in px, over and over.
    PathEffectPtr PathEffectDash(std::vector<float> intervals, float phase = 0);
    // Rounds sharp corners.
    PathEffectPtr PathEffectCorner(float radius);
    // A small path again and again along the line.
    PathEffectPtr PathEffectStamped(const gfx::Path& shape, float advance, float phase = 0, gfx::PathEffect::StampStyle style = gfx::PathEffect::StampStyle::Translate);
    // The inner one first, then the outer one.
    PathEffectPtr PathEffectChain(PathEffectPtr outer, PathEffectPtr inner);

    // Multiplies the colours, then adds to them.
    gfx::ColorFilter ColorFilterLighting(ui::Color multiply, ui::Color add);
    // 0: grey, 1: as it is, above: stronger.
    gfx::ColorFilter ColorFilterSaturation(float saturation);

    // --- Shapes and pictures in a draw callback ---------------------------------------------------------

    void PaintRect(ui::DrawScope& scope, ui::Offset topLeft, ui::Size size, const DrawPaint& paint);
    // radius: across and down.
    void PaintRoundRect(ui::DrawScope& scope, ui::Offset topLeft, ui::Size size, ui::Offset radius, const DrawPaint& paint);
    // All there is room for.
    void PaintAll(ui::DrawScope& scope, const DrawPaint& paint);
    void PaintCircle(ui::DrawScope& scope, ui::Offset center, float radius, const DrawPaint& paint);
    void PaintOval(ui::DrawScope& scope, ui::Offset topLeft, ui::Size size, const DrawPaint& paint);
    // Degrees, clockwise from the right. useCenter: with its two sides, as a slice of a pie.
    void PaintArc(ui::DrawScope& scope, float startAngle, float sweepAngle, bool useCenter, ui::Offset topLeft, ui::Size size, const DrawPaint& paint);
    // As wide as the paint's stroke; without one as thin as it can be.
    void PaintLine(ui::DrawScope& scope, ui::Offset start, ui::Offset end, const DrawPaint& paint);
    // The points themselves, a line between every two, or one line through all.
    void PaintPoints(ui::DrawScope& scope, const std::vector<ui::Offset>& points, ui::PointMode mode, const DrawPaint& paint);
    void PaintPath(ui::DrawScope& scope, const gfx::Path& path, const DrawPaint& paint);
    // A part of a picture (unset: all of it) over that rectangle; the paint's colour and stroke do nothing.
    void PaintImage(ui::DrawScope& scope, const gfx::ImageBitmap& image, ui::Offset topLeft, ui::Size size, const DrawPaint& paint,
                    std::optional<ui::Rect> source = std::nullopt, gfx::FilterQuality quality = gfx::FilterQuality::Low);
    // Triangles with a colour at each corner, or with a place in the paint's brush.
    struct PaintedMesh {
        gfx::VertexMode mode = gfx::VertexMode::Triangles;
        std::vector<ui::Offset> positions;
        std::vector<ui::Offset> texturePositions;   // one per position, or none
        std::vector<ui::Color> colors;              // one per position, or none: the paint's
        std::vector<int> indices;                   // into positions; none: in order
    };
    void PaintMesh(ui::DrawScope& scope, const PaintedMesh& mesh, const DrawPaint& paint);
    // The shadow an object of this shape throws at that height (px).
    void PaintShadow(ui::DrawScope& scope, ShapePtr shape, ui::Offset topLeft, ui::Size size, float elevation,
                     ui::Color ambientColor = ui::Color::Black(), ui::Color spotColor = ui::Color::Black());
    // What a painter draws, at the scope's place in that size.
    void PaintPainter(ui::DrawScope& scope, std::shared_ptr<Painter> painter, ui::Size size, float alpha = 1, const std::optional<gfx::ColorFilter>& colorFilter = std::nullopt);

    // Moves, turns and cuts what is drawn after, until the matching restore (kiln_draw_save, kiln_draw_restore).
    void PaintSkew(ui::DrawScope& scope, float x, float y);
    // x' = a x + c y + e, y' = b x + d y + f.
    void PaintTransform(ui::DrawScope& scope, float a, float b, float c, float d, float e, float f);
    void PaintClipRect(ui::DrawScope& scope, ui::Rect rect, ui::ClipOp op);
    void PaintClipPath(ui::DrawScope& scope, const gfx::Path& path, ui::ClipOp op);
    // Draws in the room these leave.
    void PaintInset(ui::DrawScope& scope, float left, float top, float right, float bottom, const kiln::Function<void(ui::DrawScope&)>& draw);
    // Draws on a sheet of its own, which is then laid over what is there: as one, at the paint's
    // alpha, filter and blend mode.
    void PaintTogether(ui::DrawScope& scope, const DrawPaint& paint, const kiln::Function<void(ui::DrawScope&)>& draw);

    // --- Text ---------------------------------------------------------------------------------------

    struct MeasureTextOptions {
        text::TextOverflow overflow = text::TextOverflow::Clip;
        bool softWrap = true;
        int maxLines = INT_MAX;
        ui::Constraints constraints;             // px; its greatest width is where lines wrap
        std::optional<bool> rtl;                 // unset: as the content around
        bool skipCache = false;
    };
    // Lays text out without showing it, to know its size and to draw it (DrawText).
    TextLayoutResult MeasureText(TextMeasurer& measurer, const std::string& text, const TextStyle& style = {}, const MeasureTextOptions& options = {});
    TextLayoutResult MeasureAnnotatedText(TextMeasurer& measurer, const AnnotatedString& text, const TextStyle& style = {}, const MeasureTextOptions& options = {});

    // --- Layers: something drawn once and shown again, moved, faded or as a picture ----------------------------

    class DrawnLayer : public LongLived {
    public:
        explicit DrawnLayer(layer::GraphicsLayerPtr layer, ui::Owner* owner = nullptr) : m_Layer(std::move(layer)), m_Owner(owner) {}
        // Takes what `draw` draws into the layer instead of showing it. Unset: as large as the scope.
        void Record(ui::DrawScope& scope, const kiln::Function<void(ui::DrawScope&)>& draw, std::optional<ui::IntSize> size = std::nullopt);
        void Draw(ui::DrawScope& scope) const;
        ui::IntSize Size() const { return m_Layer->Size(); }
        // Its alpha, scale, turn, effects and so on.
        GraphicsLayerParams Look() const { return *m_Layer; }
        void SetLook(const GraphicsLayerParams& look);
        void SetTopLeft(ui::IntOffset topLeft) { m_Layer->topLeft = topLeft; }
        // What it turns and scales about; unset: its middle.
        void SetPivot(std::optional<ui::Offset> pivot) { m_Layer->pivotOffset = pivot; }
        // What it is cut to (with clip) and what its shadow follows. Without a size: all of it.
        void SetRectOutline(ui::Offset topLeft = {}, std::optional<ui::Size> size = std::nullopt);
        void SetRoundRectOutline(float cornerRadius, ui::Offset topLeft = {}, std::optional<ui::Size> size = std::nullopt);
        void SetPathOutline(const gfx::Path& path) { m_Layer->SetPathOutline(path); }
        // As pixels.
        gfx::ImageBitmap ToImageBitmap() const;
        KILN_INTERNAL const layer::GraphicsLayerPtr& Get() const { return m_Layer; }
    private:
        layer::GraphicsLayerPtr m_Layer;
        ui::Owner* m_Owner;
    };
    DrawnLayer& RememberDrawnLayer(rt::Key key = {});

    // --- Drawing that prepares things once (drawWithCache) ------------------------------------------------

    // Runs when the size or something it read changed; what it gives OnDrawBehind or OnDrawWithContent
    // runs each time it is drawn.
    class CachedDrawing {
    public:
        ui::Size GetSize() const { return m_Scope.GetSize(); }
        float GetDensity() const { return m_Scope.density; }
        bool IsRtl() const { return m_Scope.Direction() == ui::LayoutDirection::Rtl; }
        // A layer that lasts until this runs again.
        DrawnLayer& ObtainLayer();
        void Record(DrawnLayer& layer, const kiln::Function<void(ui::DrawScope&)>& draw, std::optional<ui::IntSize> size = std::nullopt);
        // Under the content.
        void OnDrawBehind(kiln::Function<void(ui::DrawScope&)> draw);
        // Instead of the content, which it can draw itself.
        void OnDrawWithContent(kiln::Function<void(ui::DrawScope&)> draw);
    private:
        friend Modifier DrawCached(Modifier m, kiln::Function<void(CachedDrawing&)> build);
        using Layers = std::vector<std::unique_ptr<DrawnLayer>>;
        CachedDrawing(CacheDrawScope& scope, Layers& layers) : m_Scope(scope), m_Layers(layers) {}
        CacheDrawScope& m_Scope;
        Layers& m_Layers;
        kiln::Function<void(ui::DrawScope&)> m_Draw;
        bool m_WithContent = false;
    };
    Modifier DrawCached(Modifier m, kiln::Function<void(CachedDrawing&)> build);

    // --- Painters: pictures for the paint setting and PaintPainter ---------------------------------------------

    std::shared_ptr<Painter> RememberImagePainter(const gfx::ImageBitmap& image, gfx::FilterQuality quality = gfx::FilterQuality::Low, rt::Key key = {});
    std::shared_ptr<Painter> RememberImageVectorPainter(const gfx::vector::ImageVectorPtr& image, rt::Key key = {});
    std::shared_ptr<Painter> RememberColorPainter(ui::Color color, rt::Key key = {});
    std::shared_ptr<Painter> RememberBrushPainter(const gfx::Brush& brush, rt::Key key = {});
    // One of your own; without a size of its own it fills what it is given.
    std::shared_ptr<Painter> RememberPainterBy(kiln::Function<void(ui::DrawScope&)> draw, std::optional<ui::Size> intrinsicSize = std::nullopt, rt::Key key = {});
    // Colours that flow into each other between points of a grid, places from 0 to 1. bicubicColor: softer.
    std::shared_ptr<Painter> RememberMeshGradient(int rows, int columns, kiln::Function<void(MeshGradientScope&)> block, bool bicubicColor = true, rt::Key key = {});

    // --- Many small pictures at once ------------------------------------------------------------------

    // Small pictures in one, made when it is first shown and when `version` changes.
    const TextureAtlas& RememberAtlas(const kiln::Function<void(TextureAtlasScope&)>& block, std::int64_t version = 0, rt::Key key = {});

    // One particle: how it looks, and numbers that only your callbacks use.
    struct ParticleData {
        float centerX = 0, centerY = 0, width = 0, height = 0;   // px
        float rotationDegrees = 0;
        float alpha = 1;
        ui::Color color = ui::Color::White();
        int spriteIndex = 0;   // in the atlas
        float velocityX = 0, velocityY = 0, spin = 0, age = 0;
        float custom1 = 0, custom2 = 0, custom3 = 0, custom4 = 0;
    };
    struct ParticleMoment {
        ui::Size containerSize;
        float density = 1;
        int spawnIndex = 0, spawnCount = 0;   // when spawning: which of how many
        float deltaSeconds = 0;               // when updating: since the last time
    };
    class ParticleSystem {
    public:
        explicit ParticleSystem(int maxParticles) : m_State(maxParticles) {}
        int MaxParticles() const { return m_State.MaxParticles(); }
        int ActiveCount() const { return m_State.ActiveCount(); }
        ui::Size ContainerSize() const { return m_State.ContainerSize(); }
        void Clear() { m_State.Clear(); }
        // How many there was room for.
        int Spawn(int count, const kiln::Function<void(const ParticleMoment&, ParticleData&)>& onSpawn);
        // By hand; ShowParticles and SimulateParticles do it each frame. false: it is gone.
        void Update(std::int64_t deltaTimeNanos, const kiln::Function<bool(const ParticleMoment&, ParticleData&)>& onUpdate);
        KILN_INTERNAL ParticlesState<ParticleData>& State() { return m_State; }
    private:
        ParticlesState<ParticleData> m_State;
    };
    ParticleSystem& RememberParticleSystem(int maxParticles, rt::Key key = {});
    struct ParticleRules {
        kiln::Function<bool(const ParticleMoment&, ParticleData&)> onUpdate;   // each frame; false: it is gone
        float particlesPerSecond = 0;                                          // with onSpawn: new ones by themselves
        kiln::Function<void(const ParticleMoment&, ParticleData&)> onSpawn;
        gfx::BlendMode blendMode = gfx::BlendMode::SrcOver;
    };
    // Moves them each frame and draws them over the element.
    Modifier ShowParticles(Modifier m, ParticleSystem& particles, const TextureAtlas& atlas, ParticleRules rules);
    // Only moves them: for PaintParticles.
    Modifier SimulateParticlesBy(Modifier m, ParticleSystem& particles, ParticleRules rules);
    void PaintParticles(ui::DrawScope& scope, ParticleSystem& particles, const TextureAtlas& atlas, gfx::BlendMode blendMode = gfx::BlendMode::SrcOver);

    // --- Shapes of straight sides and round corners ---------------------------------------------------------

    ShapePtr ShapeRegularPolygon(int corners, PolygonCornerRounding rounding = {});
    ShapePtr ShapeStar(int points, float innerRadiusRatio = 0.5f, PolygonCornerRounding rounding = {}, std::optional<PolygonCornerRounding> innerRounding = std::nullopt);
    ShapePtr ShapePill(float smoothing = 0);
    ShapePtr ShapePillStar(int points, float innerRadiusRatio = 0.5f, float vertexSpacing = 0.5f, float startLocation = 0,
                           PolygonCornerRounding rounding = {}, std::optional<PolygonCornerRounding> innerRounding = std::nullopt);
    ShapePtr ShapePolygonRectangle(PolygonCornerRounding topStart, PolygonCornerRounding topEnd, PolygonCornerRounding bottomEnd, PolygonCornerRounding bottomStart);
    // Corners from 0 to 1 across and down the element, and the rounding of each (one: of all).
    ShapePtr ShapeFromPoints(const std::vector<ui::Offset>& points, const std::vector<PolygonCornerRounding>& roundings = {});
    // One of the shapes above, turned, moved or scaled; also of a rounded or cut rectangle.
    ShapePtr ShapeTransformed(ShapePtr shape, kiln::Function<void(PolygonShapeTransformScope&)> transform);
    // On the way from one to the other; `progress` is read as it is drawn.
    ShapePtr ShapeMorph(ShapePtr start, ShapePtr end, kiln::Function<float()> progress);

    // The same as outlines of your own size, to draw or to morph.
    gfx::shapes::RoundedPolygon PolygonRegular(int corners, float radius = 1, ui::Offset center = {}, float rounding = 0, float smoothing = 0);
    gfx::shapes::RoundedPolygon PolygonStar(int points, float radius = 1, float innerRadius = 0.5f, float rounding = 0, float innerRounding = 0, ui::Offset center = {});
    gfx::shapes::RoundedPolygon PolygonFromPoints(const std::vector<ui::Offset>& points, float rounding = 0, float smoothing = 0);
    // Adds its outline to a path.
    void PolygonToPath(const gfx::shapes::RoundedPolygon& polygon, gfx::Path& path);
    class PolygonMorph {
    public:
        PolygonMorph(const gfx::shapes::RoundedPolygon& start, const gfx::shapes::RoundedPolygon& end) : m_Morph(start, end) {}
        // Adds the outline on the way (0: the first, 1: the second) to a path.
        void ToPath(float progress, gfx::Path& path) const;
        ui::Rect Bounds() const;
    private:
        gfx::shapes::Morph m_Morph;
    };
    // Made again when `version` changes.
    PolygonMorph& RememberPolygonMorph(const gfx::shapes::RoundedPolygon& start, const gfx::shapes::RoundedPolygon& end, std::int64_t version = 0, rt::Key key = {});

}
