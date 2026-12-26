#pragma once

#include <array>
#include <kiln/Function.h>

// Drawing during the draw pass (spec 03 §ui-graphics, DrawScope). M2 draws straight into the
// frame's QuadRenderer with an accumulated translation; retained layers come with GraphicsLayer.

#include "kiln/BrightnessProbe.h"
#include "kiln/graphics/Brush.h"
#include "kiln/graphics/ColorFilter.h"
#include "kiln/graphics/Image.h"
#include "kiln/graphics/Path.h"
#include "kiln/graphics/PathShadow.h"
#include "kiln/graphics/Shadow.h"
#include "kiln/graphics/Shape.h"
#include "kiln/graphics/Vertices.h"
#include "kiln/ui/Geometry.h"
#include "kiln/ui/internal/LayerProjection.h"

#include <functional>
#include <span>
#include <memory>
#include <vector>

namespace kiln { class QuadRenderer; struct ParagraphData; class AtlasPage; class PathCache; class GradientRamps; class ImageCache; class FilterTable; struct Rgba; struct RectF; }
namespace kiln::gfx { class Path; struct Stroke; struct Brush; }

namespace kiln::ui {

    struct DrawTarget {
        QuadRenderer* quads = nullptr;
        kiln::Function<const AtlasPage*(std::uint32_t)> page;
        PathCache* paths = nullptr;
        GradientRamps* gradients = nullptr;
        ImageCache* images = nullptr;
        FilterTable* filters = nullptr;
        float viewportWidth = 0, viewportHeight = 0;
        gfx::ShadowLight shadowLight;   // the window's light for elevation shadows
        // The accessibility setting (Canvas.isHighContrastTextEnabled): text draws outlined,
        // and with a background behind its lines where the platform draws one (API 36+).
        bool highContrastText = false, highContrastTextBackground = false;
    };

    // A piece of glass (DrawScope::DrawGlass): a rounded rect, in local pixels.
    struct GlassOptics;
    // Told each time glass drew over new pixels: how bright they are is in Value() soon after.
    struct GlassProbe : BrightnessProbe {
        virtual void Asked(const GlassOptics& optics) = 0;
    };
    struct GlassPiece {
        Rect rect;
        std::array<float, 4> radii{};         // top-left, top-right, bottom-right, bottom-left
        Color tint = Color(0);                // its alpha: how much of the glass's own colour it replaces
        Offset press;                         // the centre of a light under the finger
        float glow = 0, glowRadius = 1;       // the light's strength (0: none) and reach
        float presence = 1;                   // 0: not there, 1: there
        std::shared_ptr<GlassProbe> probe;    // wants to know how bright it is behind the piece
        bool operator==(const GlassPiece&) const = default;
    };
    // Greys laid over the blurred image, in order, then shadows inside and under the edge: how a
    // design file describes glass. Lengths are dp.
    struct GlassLayers {
        enum class Blend : std::uint8_t { Normal, Darken, Multiply, Lighten, Screen, Luminosity, PlusDarker, PlusLighter };
        struct Fill { Blend blend; float grey, alpha; };
        struct Shadow { bool inner; float x, y, blur, spread, grey, alpha; Blend blend; };   // blur: twice the sigma
        float blur, saturation, depth, distortion;   // the last two: parts of half the shorter side, and of that
        std::vector<Fill> fills;
        std::vector<Shadow> shadows;
        // What a grey behind it becomes, shadows aside.
        float Shown(float behind) const;
    };
    // How glass bends, colours and lights what is behind it. Lengths are local pixels.
    struct GlassOptics {
        float blurSigma = 0;
        float lensDepth = 0, lensBend = 0;    // how far in from the edge it bends, and by how much at the edge
        float dispersion = 0;                 // how much further red bends than blue, as a fraction
        float saturation = 1;
        float darkest = 0, lightest = 1;      // what black and white behind it become
        float solidity = 0;                   // 1: only `solid` (or the tint) shows
        Color solid = Color(0xFFFFFFFFu);
        float rimWidth = 1, rimLight = 0, lightX = -0.5f, lightY = -0.866f;   // the light's direction, a unit vector
        float edgeShade = 0;                  // a thin dark line around the edge
        float shadowAlpha = 0, shadowRadius = 0, shadowOffset = 0;
        float merge = 0;                      // pieces closer than half of this flow together
        const GlassLayers* material = nullptr;   // instead of the light, line and shadow above; lives as long as the program
        float dp = 1;                         // its lengths' scale
        float smoothing = 0;                  // of the corners: 0 circular, 1 the most gradual
        bool operator==(const GlassOptics&) const = default;
    };
    inline constexpr std::size_t kMaxGlassPieces = 16;   // that merge into one
    // The pieces that touch or bend each other, together.
    std::vector<std::vector<GlassPiece>> GlassClusters(std::vector<GlassPiece> pieces, float merge);

    // Corner radii of a clip: top-left, top-right, bottom-right, bottom-left.
    using ClipRadii = std::array<float, 4>;
    // The intersection of two rounded rects in one space when it is itself a rounded rect (each
    // corner belongs to one of them, or is square where their straight edges cross).
    bool IntersectRoundedRects(const Rect& a, const ClipRadii& ra, const Rect& b, const ClipRadii& rb, Rect& out, ClipRadii& radii);

    // DrawStyle: fill the shape, or stroke its outline (Fill / Stroke).
    struct DrawStyle {
        std::optional<gfx::Stroke> stroke;
        static DrawStyle Fill() { return {}; }
        static DrawStyle Stroke(gfx::Stroke s) { return { std::move(s) }; }
        bool operator==(const DrawStyle&) const = default;
    };
    // DefaultAlpha (Paint.kt): fully opaque.
    inline constexpr float DefaultAlpha = 1.0f;

    // ClipOp: keep what is inside the clip (Intersect) or what is outside it (Difference).
    enum class ClipOp : std::uint8_t { Difference, Intersect };
    // PointMode (drawPoints).
    enum class PointMode : std::uint8_t { Points, Lines, Polygon };

    class DrawScope;
    // A display list (a RenderNode's recording): commands replayed onto a scope, in the
    // coordinates of where the recording began.
    using DisplayList = std::vector<kiln::Function<void(DrawScope&)>>;

    class DrawScope : public Density {
    public:
        DrawScope(Density d, LayoutDirection dir, DrawTarget target) : Density(d), m_Dir(dir), m_Target(target) {}

        Size GetSize() const { return m_Size; }
        LayoutDirection Direction() const { return m_Dir; }
        // Each layout node draws with its own direction (a subtree can differ from the window).
        void SetDirection(LayoutDirection dir) { m_Dir = dir; }

        void DrawRect(Color color, Offset topLeft, Size size);
        void DrawRoundRect(Color color, Offset topLeft, Size size, float cornerRadius);
        void DrawParagraph(const ParagraphData& paragraph, Offset topLeft, Color color);
        // Per-run colours (GlyphQuad::run); a run without one, or unspecified, uses `color`.
        void DrawParagraph(const ParagraphData& paragraph, Offset topLeft, Color color, std::span<const Color> runColors);
        // Fills the path, or strokes it when `stroke` is given (DrawScope.drawPath).
        void DrawPath(const gfx::Path& path, Color color, const gfx::Stroke* stroke = nullptr);
        // drawImage(image, srcOffset, srcSize, dstOffset, dstSize, alpha): src in image pixels.
        void DrawImage(const gfx::ImageBitmap& image, Rect src, Offset dstOffset, Size dstSize, float alpha = 1,
                       const gfx::ColorFilter* colorFilter = nullptr, gfx::FilterQuality quality = gfx::FilterQuality::Low);
        // Bitmap shader alpha (R) and independent geometry coverage (G), filled with a brush.
        // An embedded external surface's frame (ExternalFrame::page) filling the rect; an
        // opaque one ignores the frame's alpha.
        void DrawExternalFrame(const AtlasPage& page, Offset dst, Size size, float alpha = 1, bool opaque = true);
        void DrawMaskShader(const gfx::ImageBitmap& mask, const gfx::Brush& brush, Offset origin, float alpha = 1,
                            const gfx::ColorFilter* colorFilter = nullptr);
        // The platform press ripple (RippleDrawable's patterned style, drawn by HWUI's
        // AnimatedRippleDrawable): RippleShader over an anti-aliased circle of `radius` around
        // `origin`. maxRadius is the shader's in_maxRadius, resolution its in_resolution;
        // turbulencePhase drives the noise and turbulence uniforms as HWUI derives them.
        struct Ripple {
            Offset origin, touch;
            float radius = 0, progress = 0, maxRadius = 0;
            Size resolution{ 1, 1 };
            float turbulencePhase = 0;
            Color color, sparkleColor{ 0x8dffffffu };
        };
        void DrawRipple(const Ripple& ripple);
        // illuminate's light shader over `rect` (local): `uniforms` is whole rows of 24 floats in
        // the layout quad_body.glsl's lightColor reads (the alpha slot is filled here).
        void DrawLighting(Rect rect, std::vector<float> uniforms);
        // Brush overloads; `alpha` multiplies the brush (gradient geometry is in scope coordinates).
        void DrawRect(const gfx::Brush& brush, Offset topLeft, Size size, float alpha = 1);
        void DrawRoundRect(const gfx::Brush& brush, Offset topLeft, Size size, float cornerRadius, float alpha = 1);
        // A rounded rect with its own radius per corner (a drawer's or sheet's shape): filled
        // through the analytic rounded clip when its corners are circular and the clip combines
        // with it, else as a path.
        void DrawRoundRect(const gfx::Brush& brush, const gfx::RoundRect& rr, float alpha = 1);
        void DrawPath(const gfx::Path& path, const gfx::Brush& brush, const gfx::Stroke* stroke = nullptr, float alpha = 1,
                      const gfx::ColorFilter* colorFilter = nullptr);

        // Canvas.drawVertices as Android draws it (hwui's JNI over SkCanvas::drawVertices), under
        // the current transform and clip: with texture coordinates, the paint's shader at them
        // modulated by the vertex colours; without, the vertex colours (else the paint colour,
        // opaque black for a shader brush). Then alpha, the colour filter and the blend mode.
        // Composite brushes draw as a shader-less paint.
        void DrawVertices(const gfx::Vertices& vertices, const gfx::Brush& paint, float alpha = 1, const gfx::ColorFilter* colorFilter = nullptr,
                          gfx::BlendMode blendMode = gfx::BlendMode::SrcOver);
        void DrawVertices(const gfx::Vertices& vertices, Color color = Color(0xff000000), float alpha = 1);

        // An elevation shadow of `outline` (local) raised `elevation` px under the window's light
        // (HWUI EndReorderBarrierDrawable::drawShadow through SkShadowUtils): ambient and spot
        // shadows tinted by the colours and the theme's alphas, scaled by `casterAlpha` (a
        // translucent caster also shadows the area under itself).
        // `projection` adds a 3D layer's local homography and tilted z plane, before the
        // current affine transform. Without it the caster is flat at `elevation`.
        void DrawShadow(const gfx::Outline& outline, float elevation, Color ambientColor, Color spotColor, float casterAlpha = 1,
                        const gfx::ShadowProjection* projection = nullptr);

        // --- DrawScope's shape calls (DrawScope.kt): a brush (or colour), the shape, then alpha,
        // style (fill or stroke), colour filter and blend mode. A stroke of width 0 is a hairline.
        void DrawLine(const gfx::Brush& brush, Offset start, Offset end, float strokeWidth = 0, gfx::StrokeCap cap = gfx::StrokeCap::Butt,
                      std::shared_ptr<const gfx::PathEffect> pathEffect = nullptr, float alpha = 1, const gfx::ColorFilter* colorFilter = nullptr,
                      gfx::BlendMode blendMode = gfx::BlendMode::SrcOver);
        void DrawLine(Color color, Offset start, Offset end, float strokeWidth = 0, gfx::StrokeCap cap = gfx::StrokeCap::Butt,
                      std::shared_ptr<const gfx::PathEffect> pathEffect = nullptr, float alpha = 1, const gfx::ColorFilter* colorFilter = nullptr,
                      gfx::BlendMode blendMode = gfx::BlendMode::SrcOver) {
            DrawLine(gfx::Brush::SolidColor(color), start, end, strokeWidth, cap, std::move(pathEffect), alpha, colorFilter, blendMode);
        }
        // radius < 0: half the smaller side; center unset: the scope's centre.
        void DrawCircle(const gfx::Brush& brush, float radius = -1, std::optional<Offset> center = std::nullopt, float alpha = 1,
                        const DrawStyle& style = DrawStyle::Fill(), const gfx::ColorFilter* colorFilter = nullptr,
                        gfx::BlendMode blendMode = gfx::BlendMode::SrcOver);
        void DrawCircle(Color color, float radius = -1, std::optional<Offset> center = std::nullopt, float alpha = 1,
                        const DrawStyle& style = DrawStyle::Fill(), const gfx::ColorFilter* colorFilter = nullptr,
                        gfx::BlendMode blendMode = gfx::BlendMode::SrcOver) {
            DrawCircle(gfx::Brush::SolidColor(color), radius, center, alpha, style, colorFilter, blendMode);
        }
        // size unset: the rest of the scope from topLeft.
        void DrawOval(const gfx::Brush& brush, Offset topLeft = {}, std::optional<Size> size = std::nullopt, float alpha = 1,
                      const DrawStyle& style = DrawStyle::Fill(), const gfx::ColorFilter* colorFilter = nullptr,
                      gfx::BlendMode blendMode = gfx::BlendMode::SrcOver);
        void DrawOval(Color color, Offset topLeft = {}, std::optional<Size> size = std::nullopt, float alpha = 1,
                      const DrawStyle& style = DrawStyle::Fill(), const gfx::ColorFilter* colorFilter = nullptr,
                      gfx::BlendMode blendMode = gfx::BlendMode::SrcOver) {
            DrawOval(gfx::Brush::SolidColor(color), topLeft, size, alpha, style, colorFilter, blendMode);
        }
        // Degrees clockwise from 3 o'clock; useCenter closes the arc through the oval's centre.
        void DrawArc(const gfx::Brush& brush, float startAngle, float sweepAngle, bool useCenter, Offset topLeft = {},
                     std::optional<Size> size = std::nullopt, float alpha = 1, const DrawStyle& style = DrawStyle::Fill(),
                     const gfx::ColorFilter* colorFilter = nullptr, gfx::BlendMode blendMode = gfx::BlendMode::SrcOver);
        void DrawArc(Color color, float startAngle, float sweepAngle, bool useCenter, Offset topLeft = {},
                     std::optional<Size> size = std::nullopt, float alpha = 1, const DrawStyle& style = DrawStyle::Fill(),
                     const gfx::ColorFilter* colorFilter = nullptr, gfx::BlendMode blendMode = gfx::BlendMode::SrcOver) {
            DrawArc(gfx::Brush::SolidColor(color), startAngle, sweepAngle, useCenter, topLeft, size, alpha, style, colorFilter, blendMode);
        }
        // Points: a dot per point (round caps make it round); Lines: each pair a segment;
        // Polygon: a segment from each to the next, with the cap at both of its ends.
        void DrawPoints(const std::vector<Offset>& points, PointMode pointMode, const gfx::Brush& brush, float strokeWidth = 0,
                        gfx::StrokeCap cap = gfx::StrokeCap::Butt, std::shared_ptr<const gfx::PathEffect> pathEffect = nullptr, float alpha = 1,
                        const gfx::ColorFilter* colorFilter = nullptr, gfx::BlendMode blendMode = gfx::BlendMode::SrcOver);
        void DrawPoints(const std::vector<Offset>& points, PointMode pointMode, Color color, float strokeWidth = 0,
                        gfx::StrokeCap cap = gfx::StrokeCap::Butt, std::shared_ptr<const gfx::PathEffect> pathEffect = nullptr, float alpha = 1,
                        const gfx::ColorFilter* colorFilter = nullptr, gfx::BlendMode blendMode = gfx::BlendMode::SrcOver) {
            DrawPoints(points, pointMode, gfx::Brush::SolidColor(color), strokeWidth, cap, std::move(pathEffect), alpha, colorFilter, blendMode);
        }
        // drawRect / drawRoundRect / drawPath with a style (cornerRadius: x / y radii).
        void DrawRect(const gfx::Brush& brush, Offset topLeft, std::optional<Size> size, float alpha, const DrawStyle& style,
                      const gfx::ColorFilter* colorFilter = nullptr, gfx::BlendMode blendMode = gfx::BlendMode::SrcOver);
        void DrawRoundRect(const gfx::Brush& brush, Offset topLeft, std::optional<Size> size, Offset cornerRadius, float alpha,
                           const DrawStyle& style, const gfx::ColorFilter* colorFilter = nullptr, gfx::BlendMode blendMode = gfx::BlendMode::SrcOver);
        void DrawPath(const gfx::Path& path, const gfx::Brush& brush, float alpha, const DrawStyle& style,
                      const gfx::ColorFilter* colorFilter = nullptr, gfx::BlendMode blendMode = gfx::BlendMode::SrcOver);
        // drawImage(image, topLeft): the whole image at its size.
        void DrawImage(const gfx::ImageBitmap& image, Offset topLeft = {}, float alpha = 1);
        // inset / clipPath / withTransform / rotateRad.
        void Inset(float left, float top, float right, float bottom, const kiln::Function<void(DrawScope&)>& draw) {
            WithTransform([&](DrawScope& d) { d.Translate({ left, top }); d.m_Size = { d.m_Size.width - left - right, d.m_Size.height - top - bottom }; }, draw);
        }
        // Clips to a path through a masked layer, until the Restore: inside it (Intersect) or
        // outside it (Difference).
        void ClipPath(const gfx::Path& path, ClipOp op = ClipOp::Intersect);
        // clipRect(clipOp = Difference): everything but the rect.
        void ClipRect(Rect local, ClipOp op) {
            if (op == ClipOp::Intersect) { ClipRect(local); return; }
            gfx::Path p;
            p.AddRect(local);
            ClipPath(p, op);
        }
        void RotateRad(float radians, Offset pivot) { Rotate(radians * 57.29577951308232f, pivot); }
        void Skew(float sx, float sy) { Concat(gfx::Matrix{ 1, sy, sx, 1, 0, 0 }); }
        void WithTransform(const kiln::Function<void(DrawScope&)>& transform, const kiln::Function<void(DrawScope&)>& draw) {
            Save();
            const Size size = m_Size;
            transform(*this);
            draw(*this);
            m_Size = size;
            Restore();
        }

        // Transform (affine, local -> device). Each call composes onto the current one.
        void Translate(Offset o);
        // Scales about `pivot` (local coordinates).
        void Scale(float sx, float sy, Offset pivot);
        // Rotates clockwise (y-down) by `degrees` about `pivot`.
        void Rotate(float degrees, Offset pivot);
        void Concat(const gfx::Matrix& m);
        const gfx::Matrix& CurrentTransform() const { return m_State.m; }
        void MultiplyAlpha(float a) {
            auto cmd = RecordDrawCommand([&] { return [a](DrawScope& d) { d.MultiplyAlpha(a); }; });
            m_State.alpha *= a;
        }
        // Visible draws still modulate individually. A descendant's backdrop capture groups only
        // the ModulateAlpha layers open on its ancestor spine.
        void BeginModulateAlpha(float alpha);
        void EndModulateAlpha();
        // When a ModulateAlpha layer also needs an offscreen effect, replay its alpha but not
        // the filter or blend mode. The ordinary layer composite is unchanged.
        void SetLayerBackdropAlpha(float alpha);
        // Blend mode of the draws that follow, until the Restore (DrawScope's blendMode argument).
        // Modes other than SrcOver read what is drawn below (a copy of it), so they cost a pass.
        void SetBlendMode(gfx::BlendMode mode) {
            auto cmd = RecordDrawCommand([&] { return [mode](DrawScope& d) { d.SetBlendMode(mode); }; });
            m_State.blend = mode;
        }
        // Intersects the clip with a local rect, rounded by `radius` (local px). Clips that
        // combine into one rounded rect (per-corner radii) stay analytic; others (a rect cutting
        // into an outer rounded corner, clips in different rotations) clip through a masked layer
        // that ends with the Restore.
        void ClipRect(Rect local, float radius = 0);
        // The same with a radius per corner (circular corners stay analytic; elliptical ones clip
        // through a masked layer).
        void ClipRoundRect(const gfx::RoundRect& rr);
        // Offscreen layer (saveLayerAlpha): content drawn until EndLayer composites as one image
        // with `alpha`, clipped to `bounds` (local). Inherited alpha applies at compositing.
        // With `clipPath` (local), the layer is masked to it (anti-aliased clip by path).
        // The layer composites with `blend` and through `colorFilter` (graphicsLayer.blendMode /
        // colorFilter); its content starts in SrcOver.
        void BeginLayer(Rect bounds, float alpha, const gfx::Path* clipPath = nullptr, gfx::BlendMode blend = gfx::BlendMode::SrcOver,
                        const gfx::ColorFilter* colorFilter = nullptr);
        void EndLayer(float stretchX = 0, float stretchY = 0);   // with a stretch overscroll
        // Projective layers keep flat pixels until they composite. Register the row-major
        // local-space projection at begin so descendant backdrops can see the actual ancestry.
        void BeginLayerProjective(Rect bounds, float alpha, const std::array<float, 9>& h, const gfx::Path* clipPath = nullptr,
                                  gfx::BlendMode blend = gfx::BlendMode::SrcOver, const gfx::ColorFilter* colorFilter = nullptr);
        void EndLayerProjective();
        // Ends a layer through render effects: blurs in order (RenderEffect.createBlurEffect:
        // Gaussian, sigmas in local units; outside the image the edge repeats, or with `decal` is
        // transparent), then composited moved by `offset` (createOffsetEffect, local units). With
        // `intensity` a blur is progressive (BlurRadiusSpec): the radius at each point is maxRadius
        // (local px) times the brush's alpha there. `grain` (0 to 1) adds film grain where it blurs,
        // in cells of `grainCell` px.
        struct LayerBlur {
            float sigmaX = 0, sigmaY = 0;
            bool decal = false;
            std::shared_ptr<const gfx::Brush> intensity;
            float maxRadius = 0;
            float grain = 0;
            int grainCell = 1;
        };
        void EndLayerEffects(const std::vector<LayerBlur>& blurs, Offset offset = {});
        // A layer's backdrop (backdropRenderEffect): CaptureBackdrop keeps what has been drawn so
        // far over `bounds` (local), in the window and the layers open now; DrawBackdrop draws it
        // through the effects, under the current transform, clip and alpha. Every capture is drawn
        // once, the last one first.
        void CaptureBackdrop(Rect bounds, const std::array<float, 9>* projection = nullptr, int shrink = 1);
        void DrawBackdrop(const std::vector<LayerBlur>& blurs, Offset offset = {});
        // Glass over what has been drawn so far, as CaptureBackdrop sees it. Pieces do not see
        // each other: they share what is behind them, and merge within optics.merge.
        void DrawGlass(std::vector<GlassPiece> pieces, const GlassOptics& optics);
        void Save() {
            auto cmd = RecordDrawCommand([&] { return [](DrawScope& d) { d.Save(); }; });
            m_Stack.push_back(m_State);
        }
        void Restore();
        // Ends the layers that clips left open (the end of a frame).
        void Finish();
        void SetSize(Size s) { m_Size = s; }

        // Recording (GraphicsLayer.record): until EndRecording, draws and state changes append to
        // `list` instead of rasterizing, relative to a fresh state (identity transform, no clip,
        // full alpha). Recordings nest.
        bool HighContrastText() const { return m_Target.highContrastText; }
        bool HighContrastTextBackground() const { return m_Target.highContrastText && m_Target.highContrastTextBackground; }
        void BeginRecording(DisplayList& list);
        void EndRecording();
        bool IsRecording() const { return m_Recording != nullptr; }
        // Appends a command to the recording (or runs it now when not recording).
        void Record(kiln::Function<void(DrawScope&)> op);
        // Replays a recording under the current transform, clip and alpha.
        void Replay(const DisplayList& list);
        // Resolve live child and layer references while they're still attached. The resulting
        // commands can be replayed after disposal (CapturedAnimatedVisibility).
        void CaptureFrame(const DisplayList& live, DisplayList& frame);
        bool IsCapturingFrame() const { return m_Recording && m_Recording == m_Capture; }
        // A command that draws live content (a node's children): recorded like Record, and also
        // handed to the collector a discarded recording set, which records that content again
        // without drawing it (an invisible layer keeps the layers inside it current).
        void RecordLive(kiln::Function<void(DrawScope&)> op) {
            if (IsCapturingFrame()) { op(*this); return; }
            if (m_LiveCollector) m_LiveCollector->push_back(op);
            Record(std::move(op));
        }
        // Collects RecordLive commands until set back (returns the previous collector).
        DisplayList* CollectLive(DisplayList* collector) { std::swap(m_LiveCollector, collector); return collector; }
        // The local bounds of what `list` would draw here (after transforms and clips, with the
        // layers it opens counted at their bounds), drawing nothing. Unset when nothing measures
        // it (a headless scope, or one recording); an empty rect when it draws nothing.
        std::optional<Rect> MeasureInk(const DisplayList& list);
        // A record-only scope: layout nodes record their drawing but draw nothing.
        void SetRecordOnly(bool on) { m_RecordOnly = on; }
        bool RecordOnly() const { return m_RecordOnly; }

    private:
        struct State {
            gfx::Matrix m;
            float alpha = 1;
            bool clip = false;
            Rect clipRect;             // in clip space (device px when clipInverse is identity)
            ClipRadii clipRadii{};
            gfx::Matrix clipInverse;   // device -> clip space
            // A plain device rect that clips as well (a rect cutting the rounded clip, say).
            Rect clipOuter{ -1e9f, -1e9f, 1e9f, 1e9f };
            int clipLayers = 0;        // masked layers opened by clips
            gfx::BlendMode blend = gfx::BlendMode::SrcOver;
        };
        void ApplyBlend(gfx::BlendMode mode);
        // Image, composite and shader brushes: the shape drawn as coverage into a layer, then the
        // brush painted over it (SrcIn) across `bounds` (local).
        void FillLayered(const kiln::Function<void()>& coverage, Rect bounds, const gfx::Brush& brush, float alpha, const gfx::ColorFilter* filter);
        void PaintBrush(Rect bounds, const gfx::Brush& brush);
        void PaintImageTiles(Rect bounds, const gfx::Brush& brush);
        void BeginLayerImpl(Rect bounds, float alpha, const gfx::Path* clipPath, bool forClip, gfx::BlendMode blend = gfx::BlendMode::SrcOver,
                            const gfx::ColorFilter* colorFilter = nullptr, const std::array<float, 9>* projective = nullptr);
        void EndLayerPlain(float stretchX, float stretchY);
        void EndClipLayers() { while (!m_Layers.empty() && m_Layers.back().forClip) EndLayerPlain(0, 0); }
        bool AxisAligned() const { return m_State.m.b == 0 && m_State.m.c == 0; }
        void ClipRounded(Rect local, const ClipRadii& localRadii);
        void ApplyTransform();
        void ApplyClip();
        // Paint for a gradient brush; false for a solid one (its colour is returned in `solid`).
        bool MakePaint(const gfx::Brush& brush, float alpha, void* paint, Color& solid, float& outAlpha);
        void PathCoverage(const gfx::Path& path, const gfx::Stroke* stroke, kiln::Rgba tint, const void* paint, int filterRow = -1);
        int FilterRow(const gfx::ColorFilter* f);
        // The cached coverage mask of a path under the current transform; device origin in ox/oy.
        // SkCanvas::quickReject: nothing in these local bounds, with `outset` device pixels around
        // them, can show through the clip and the surface.
        bool QuickReject(Rect local, float outset) const;
        const void* PathMask(const gfx::Path& path, const gfx::Stroke* stroke, float& ox, float& oy, const Rect* deviceVisible = nullptr);
        void DrawBlurredShadowPath(const gfx::Path& outline, float sigma, Offset shift, Color color);
        LayoutDirection m_Dir;
        DrawTarget m_Target;
        State m_State;
        std::vector<State> m_Stack;
        struct Layer { State saved; float alpha; Rect device; bool active; std::shared_ptr<gfx::Path> clip; bool forClip = false;
                       gfx::BlendMode blend = gfx::BlendMode::SrcOver; std::shared_ptr<gfx::ColorFilter> filter;
                       std::optional<detail::LayerProjection> projection;
                       float backdropAlpha = 1; };
        std::vector<Layer> m_Layers;
        struct Backdrop {
            Rect bounds, device, source;
            const AtlasPage* page = nullptr;
            int shrink = 1;   // device pixels across each of the page's
            std::optional<detail::LayerProjection> inverse;
            Offset anchor;
        };
        std::vector<Backdrop> m_Backdrops;
        struct AlphaTrace {
            State initial;
            std::vector<Layer> layers;
            std::pair<std::size_t, std::uint32_t> prefix;
            std::size_t level, nextId = 0;
            DisplayList commands;
            std::vector<std::size_t> spine;
        };
        std::optional<AlphaTrace> m_AlphaTrace;
        const AlphaTrace* m_ReplayAlphaTrace = nullptr;
        std::vector<bool> m_ReplayAlphaGroups;
        bool m_InDrawCommand = false;
        bool TraceDraws() const;
        struct DrawCommand {
            bool recorded = false;
            DrawScope* trace = nullptr;
            ~DrawCommand() { if (trace) trace->m_InDrawCommand = false; }
            explicit operator bool() const { return recorded; }
        };
        DrawCommand RecordDrawCommand(auto make) {
            if (m_Recording) {
                // What it draws may follow the size, as a brush does: the replay has the recording's.
                if (m_RecordedSize != m_Size) {
                    m_RecordedSize = m_Size;
                    m_Recording->push_back([size = m_Size](DrawScope& d) { d.m_Size = size; });
                }
                m_Recording->push_back(make());
                return { true };
            }
            if (m_AlphaTrace && !m_InDrawCommand && TraceDraws()) {
                m_AlphaTrace->commands.emplace_back([size = m_Size, op = make()](DrawScope& d) {
                    d.m_Size = size;
                    op(d);
                });
                m_InDrawCommand = true;
                return { false, this };
            }
            return {};
        }
        void ReplayModulateAlpha(float alpha, std::size_t id);
        void CaptureBackdropSource(Backdrop& b, const std::array<float, 9>* projection,
                                   std::size_t splitLevel, std::size_t scratchBase);
        void CaptureModulatedBackdrop(Backdrop& b, const std::array<float, 9>* projection);
        Rect WindowBounds() const;
        Rect FlatViewport() const;
        Rect LayerDeviceRect(Rect bounds, const detail::LayerProjection* projection = nullptr) const;
        void CompositeLayer(const Layer& l, const kiln::RectF& rect, const kiln::RectF& uv, const kiln::AtlasPage& page);
        void MaskLayer(const Layer& l);
        void DrawGlassBackdrop(const std::vector<std::vector<GlassPiece>>& clusters, const GlassOptics& optics);
        // Blurs an image of cw x ch texels over device pixels from (x, y), sigmas in texels; one
        // above maxSigma leaves it with fewer texels. False: out of memory.
        bool GaussianBlur(const AtlasPage*& image, int x, int y, int& cw, int& ch, float sigmaX, float sigmaY, bool decal, float maxSigma = 4);
        const AtlasPage* ProgressiveBlur(const AtlasPage* image, Rect device, const LayerBlur& blur, float grain);
        Size m_Size;
        std::optional<Size> m_RecordedSize;   // what the recording's last command leaves; unset: unknown
        DisplayList* m_Recording = nullptr;
        DisplayList* m_Capture = nullptr;
        DisplayList* m_LiveCollector = nullptr;
        bool m_RecordOnly = false;
        struct Recording { DisplayList* list; State state; std::vector<State> stack; std::optional<Size> size; };
        std::vector<Recording> m_Recordings;
    };

    class ContentDrawScope : public DrawScope {
    public:
        using DrawScope::DrawScope;
        // What is drawn inside sets the scope's size and its own content; both come back when this goes.
        class Kept {
        public:
            explicit Kept(ContentDrawScope& scope) : content(std::move(scope.m_Content)), m_Scope(scope), m_Size(scope.GetSize()) { scope.m_Content = {}; }
            ~Kept() { m_Scope.m_Content = std::move(content); m_Scope.SetSize(m_Size); }
            Kept(const Kept&) = delete;
            Kept& operator=(const Kept&) = delete;
            kiln::Function<void()> content;
        private:
            ContentDrawScope& m_Scope;
            Size m_Size;
        };
        // As often as wanted.
        void DrawContent() {
            if (!m_Content) return;
            Kept kept(*this);
            kept.content();
        }
        void SetContent(kiln::Function<void()> c) { m_Content = std::move(c); }
        // Sets the content and returns the one it replaces (to put back after).
        kiln::Function<void()> SwapContent(kiln::Function<void()> c) { std::swap(m_Content, c); return c; }
    private:
        kiln::Function<void()> m_Content;
    };

}
