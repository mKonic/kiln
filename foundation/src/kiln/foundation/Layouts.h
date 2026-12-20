#pragma once

#include <algorithm>
#include <kiln/Function.h>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>

#include "kiln/graphics/Brush.h"
#include "kiln/graphics/ColorFilter.h"
#include "kiln/graphics/Shape.h"

// Foundation layouts and layout modifiers (spec 06 §13).

#include "kiln/foundation/Arrangement.h"
#include "kiln/ui/LayoutNode.h"

namespace kiln::foundation {

    // Gives `n` the LocalLayoutDirection provided where it is composed, if any (layouts call
    // this when they create or update their node; without one it follows the window).
    void TakeLocalLayoutDirection(ui::LayoutNode& n);


    using namespace kiln::ui;

    // --- measure policies ---------------------------------------------------------------------

    class RowColumnPolicy final : public MeasurePolicy {
    public:
        RowColumnPolicy(bool row, Arrangement main, AlignmentV rowAlign, AlignmentH columnAlign)
            : m_Row(row), m_Main(main), m_RowAlign(rowAlign), m_ColumnAlign(columnAlign) {}
        MeasureResult Measure(MeasureScope& s, std::span<Measurable* const> children, const Constraints& c) override;
        int MinIntrinsicWidth(MeasureScope& s, std::span<Measurable* const> ch, int h) override;
        int MaxIntrinsicWidth(MeasureScope& s, std::span<Measurable* const> ch, int h) override;
        int MinIntrinsicHeight(MeasureScope& s, std::span<Measurable* const> ch, int w) override;
        int MaxIntrinsicHeight(MeasureScope& s, std::span<Measurable* const> ch, int w) override;
        bool operator==(const RowColumnPolicy& o) const {
            return m_Row == o.m_Row && m_Main == o.m_Main && m_RowAlign == o.m_RowAlign && m_ColumnAlign == o.m_ColumnAlign;
        }
    private:
        int Intrinsic(MeasureScope& s, std::span<Measurable* const> ch, int cross, bool mainAxisQuery, bool max);
        bool m_Row;
        Arrangement m_Main;
        AlignmentV m_RowAlign;
        AlignmentH m_ColumnAlign;
    };

    class BoxPolicy final : public MeasurePolicy {
    public:
        BoxPolicy(Alignment a, bool propagateMin) : m_Align(a), m_PropagateMin(propagateMin) {}
        MeasureResult Measure(MeasureScope& s, std::span<Measurable* const> children, const Constraints& c) override;
        bool operator==(const BoxPolicy& o) const { return m_Align == o.m_Align && m_PropagateMin == o.m_PropagateMin; }
    private:
        Alignment m_Align;
        bool m_PropagateMin;
    };

    // --- modifiers ----------------------------------------------------------------------------

    struct PaddingValues {
        Dp start{ 0 }, top{ 0 }, end{ 0 }, bottom{ 0 };
        bool rtlAware = true;
        bool operator==(const PaddingValues&) const = default;
        // calculateStartPadding / calculateEndPadding: the left/right sides for absolute padding.
        Dp CalculateStartPadding(LayoutDirection dir) const { return rtlAware || dir == LayoutDirection::Ltr ? start : end; }
        Dp CalculateEndPadding(LayoutDirection dir) const { return rtlAware || dir == LayoutDirection::Ltr ? end : start; }
        // calculateLeftPadding / calculateRightPadding: start and end swap in RTL unless absolute.
        Dp CalculateLeftPadding(LayoutDirection dir) const { return rtlAware && dir == LayoutDirection::Rtl ? end : start; }
        Dp CalculateRightPadding(LayoutDirection dir) const { return rtlAware && dir == LayoutDirection::Rtl ? start : end; }
        Dp CalculateTopPadding() const { return top; }
        Dp CalculateBottomPadding() const { return bottom; }
    };
    Modifier Padding(Modifier m, PaddingValues p);
    inline Modifier Padding(Modifier m, Dp all) { return Padding(std::move(m), { all, all, all, all }); }
    inline Modifier Padding(Modifier m, Dp horizontal, Dp vertical) { return Padding(std::move(m), { horizontal, vertical, horizontal, vertical }); }

    // Size family (Size.kt SizeNode): enforceIncoming=true for size/width/height/sizeIn,
    // false for required*.
    Modifier SizeIn(Modifier m, Dp minW, Dp minH, Dp maxW, Dp maxH, bool enforceIncoming = true);
    inline Modifier Width(Modifier m, Dp w) { return SizeIn(std::move(m), w, Dp::Unspecified(), w, Dp::Unspecified()); }
    inline Modifier Height(Modifier m, Dp h) { return SizeIn(std::move(m), Dp::Unspecified(), h, Dp::Unspecified(), h); }
    inline Modifier SizeMod(Modifier m, Dp w, Dp h) { return SizeIn(std::move(m), w, h, w, h); }
    inline Modifier RequiredSize(Modifier m, Dp w, Dp h) { return SizeIn(std::move(m), w, h, w, h, false); }
    Modifier DefaultMinSize(Modifier m, Dp minW, Dp minH);
    // zIndex: draw order among siblings (higher on top; ties keep placement order). Adds to
    // the zIndex the parent places with.
    Modifier ZIndex(Modifier m, float zIndex);
    enum class Axis : std::uint8_t { Horizontal, Vertical, Both };
    Modifier FillMax(Modifier m, Axis axis, float fraction = 1.0f);
    Modifier WrapContent(Modifier m, Axis axis, Alignment align = Alignment::Center(), bool unbounded = false);
    Modifier OffsetMod(Modifier m, Dp x, Dp y, bool rtlAware = true);
    // offset { IntOffset }: evaluated at placement, so state it reads re-places without
    // recomposing (the form for offsets that change every frame).
    Modifier OffsetMod(Modifier m, kiln::Function<IntOffset(const Density&)> offset, bool rtlAware = true);
    // Modifier.layout { measurable, constraints -> }: measures and places what it wraps itself.
    // State read in the block remeasures it.
    using LayoutModifierMeasure = kiln::Function<MeasureResult(MeasureScope&, Measurable&, const Constraints&)>;
    Modifier LayoutMod(Modifier m, LayoutModifierMeasure measure);
    // fitInside: with bounded constraints, sizes the content to the area inside `rulers` (insets,
    // a cutout, ...); otherwise centres the content on that area. fitOutside: sizes the content
    // to the space between the bounds and the first side of `rulers` with room (left, top,
    // right, bottom), or to nothing.
    Modifier FitInside(Modifier m, ui::RectRulers rulers);
    Modifier FitOutside(Modifier m, ui::RectRulers rulers);
    // Modifier.approachLayout: an ApproachLayoutModifier from lambdas (see Layout.h). The
    // placement check defaults to never in progress.
    using ApproachMeasure = kiln::Function<MeasureResult(ui::ApproachMeasureScope&, Measurable&, const Constraints&)>;
    Modifier ApproachLayout(Modifier m, kiln::Function<bool(IntSize lookaheadSize)> isMeasurementApproachInProgress,
                            kiln::Function<bool(PlacementScope&, const ui::LayoutCoordinates& lookaheadCoordinates)> isPlacementApproachInProgress,
                            ApproachMeasure approachMeasure);
    // onSizeChanged: called after measuring when the size differs from the last one (and the first time).
    Modifier OnSizeChanged(Modifier m, kiln::Function<void(IntSize)> onSizeChanged);
    // LayoutCoordinates as onGloballyPositioned hands them over: a live view of the space the
    // modifier sits in (read when asked, so a stored copy follows later moves). Popups share the
    // window's root, so root positions stand in for positionOnScreen.
    using LayoutCoordinates = ui::LayoutCoordinates;
    // onGloballyPositioned: called after a layout pass when the space it sits in moved, changed
    // its transform or its size (and the first time).
    Modifier OnGloballyPositioned(Modifier m, kiln::Function<void(const LayoutCoordinates&)> onGloballyPositioned);
    // onPlaced: called after the layout is placed, with the coordinates of where the modifier
    // sits (before onGloballyPositioned, and also when only a parent moved it).
    Modifier OnPlaced(Modifier m, kiln::Function<void(const LayoutCoordinates&)> onPlaced);
    // modifierLocalProvider(key) { value }: provides `value()` for the modifiers after it and
    // below. modifierLocalConsumer { }: runs `consumer` with a node that reads them (Current),
    // when attached and again when what it read changes.
    template<typename T>
    Modifier ModifierLocalProvider(Modifier m, const ui::ModifierLocal<T>& key, kiln::Function<T()> value);
    Modifier ModifierLocalConsumer(Modifier m, kiln::Function<void(const ui::ModifierNode& scope)> consumer);
    // onLayoutRectChanged: the layout's bounds in the window after it moves or resizes, at most
    // once per throttle period and once changes have stopped for the debounce period.
    Modifier OnLayoutRectChanged(Modifier m, kiln::Function<void(const ui::RelativeLayoutBounds&)> callback, std::int64_t throttleMillis = 0,
                                 std::int64_t debounceMillis = 64);
    // LayoutBoundsHolder / layoutBounds: a layout's bounds as observable state (a viewport for
    // onVisibilityChanged); null while it is not laid out.
    class LayoutBoundsHolder {
    public:
        const std::optional<ui::RelativeLayoutBounds>& Bounds() const { return m_Bounds.Get(); }
        void SetBounds(std::optional<ui::RelativeLayoutBounds> b) { if (!(m_Bounds.Peek() == b)) m_Bounds.Set(std::move(b)); }
    private:
        rt::State<std::optional<ui::RelativeLayoutBounds>> m_Bounds{ std::nullopt };
    };
    Modifier LayoutBounds(Modifier m, LayoutBoundsHolder& holder);
    // onVisibilityChanged: true once more than minFractionVisible of the layout (or all of it)
    // is inside the window, or inside `viewportBounds`'s layout, for minDurationMs; false when
    // that stops (and when it leaves).
    Modifier OnVisibilityChanged(Modifier m, kiln::Function<void(bool visible)> callback, std::int64_t minDurationMs = 0,
                                 float minFractionVisible = 1.0f, LayoutBoundsHolder* viewportBounds = nullptr);
    Modifier AspectRatio(Modifier m, float ratio, bool matchHeightConstraintsFirst = false);

    // Parent data
    Modifier Weight(Modifier m, float weight, bool fill = true);
    // FlowRowScope.fillMaxRowHeight / FlowColumnScope.fillMaxColumnWidth: `fraction` of the
    // line's cross size (its tallest item's).
    Modifier FillCrossAxisOfLine(Modifier m, float fraction);
    inline Modifier FillMaxRowHeight(Modifier m, float fraction = 1) { return FillCrossAxisOfLine(std::move(m), fraction); }
    inline Modifier FillMaxColumnWidth(Modifier m, float fraction = 1) { return FillCrossAxisOfLine(std::move(m), fraction); }
    Modifier AlignInRow(Modifier m, AlignmentV a);
    Modifier AlignInColumn(Modifier m, AlignmentH a);
    Modifier AlignInBox(Modifier m, Alignment a);
    // layoutId: tags a child for a custom layout's measure policy, which finds it with LayoutIdOf
    // (Compose's Modifier.layoutId / Measurable.layoutId).
    Modifier LayoutId(Modifier m, std::string id);
    // The child's layoutId, or null.
    const std::string* LayoutIdOf(const Measurable& m);
    // Row/Column child: align on an alignment line shared with the siblings that use it
    // (alignBy / alignByBaseline).
    Modifier AlignBy(Modifier m, const AlignmentLine& line);
    // alignBy { measured -> position }: align on a position the block reads from the measured
    // child (its size or lines).
    Modifier AlignBy(Modifier m, kiln::Function<int(ui::Placeable&)> block);
    inline Modifier AlignByBaseline(Modifier m) { return AlignBy(std::move(m), FirstBaseline); }
    // paddingFrom / paddingFromBaseline: space so the line sits `before` from the top (or start)
    // and `after` from the bottom (or end).
    Modifier PaddingFrom(Modifier m, const AlignmentLine& line, Dp before = Dp::Unspecified(), Dp after = Dp::Unspecified());
    Modifier PaddingFromBaseline(Modifier m, Dp top = Dp::Unspecified(), Dp bottom = Dp::Unspecified());
    // width/height(IntrinsicSize.Min/Max): size to the content's intrinsic measurement;
    // the required forms ignore the incoming constraints.
    enum class IntrinsicSize : std::uint8_t { Min, Max };
    Modifier Width(Modifier m, IntrinsicSize s);
    Modifier Height(Modifier m, IntrinsicSize s);
    Modifier RequiredWidth(Modifier m, IntrinsicSize s);
    Modifier RequiredHeight(Modifier m, IntrinsicSize s);
    Modifier MatchParentSize(Modifier m);

    // Drawing
    struct CornerShape { Dp topStart{ 0 }, topEnd{ 0 }, bottomEnd{ 0 }, bottomStart{ 0 }; float percent = -1;
        static CornerShape Rounded(Dp r) { return { r, r, r, r }; }
        static CornerShape Pill() { CornerShape s; s.percent = 50; return s; }
        bool operator==(const CornerShape&) const = default; };
    Modifier Background(Modifier m, Color color, CornerShape shape = {});
    // background(brush, shape, alpha)
    Modifier Background(Modifier m, gfx::Brush brush, CornerShape shape = {}, float alpha = 1);
    // background(color/brush, shape) with any Shape (see Shapes.h).
    Modifier Background(Modifier m, Color color, std::shared_ptr<const gfx::Shape> shape);
    Modifier Background(Modifier m, gfx::Brush brush, std::shared_ptr<const gfx::Shape> shape, float alpha = 1);

    // graphicsLayer (draw-time part): alpha (modulated per draw), scale about transformOrigin
    // (fractions of the size), translation, and an optional clip to the shape.
    // CompositingStrategy: Auto renders offscreen only when alpha < 1 (so overlapping content
    // fades as one image); Offscreen always does; ModulateAlpha never does and multiplies each
    // draw's alpha instead (cheaper, but overlaps show through).
    enum class CompositingStrategy : std::uint8_t { Auto, Offscreen, ModulateAlpha };

    // BlurRadiusSpec (ui-graphics ProgressiveBlur.kt): a blur radius that varies across the layer.
    // Stops give the radius at fractions along a line (Linear: start to end, the whole height or
    // width by default) or out from a centre (Radial: to fallOff, half the smaller side by
    // default). Uniform is the ordinary blur. Shader: the alpha of a brush that `shader` builds
    // for the layer's density and pixel size (layer pixels from the top-left) scales maxRadius
    // (the one stop); a fresh spec never equals another, as upstream's.
    struct BlurStop {
        float fraction = 0;
        Dp radius;
        bool operator==(const BlurStop&) const = default;
    };
    struct BlurRadiusSpec {
        enum class Kind : std::uint8_t { Uniform, Vertical, Horizontal, Linear, Radial, Shader };
        Kind kind = Kind::Uniform;
        std::vector<BlurStop> stops;                     // sorted; Uniform: one
        std::optional<Offset> start, end;                // Linear, in dp
        std::optional<Offset> center;                    // Radial, in dp; nullopt: the centre
        std::optional<Dp> fallOff;                       // Radial; nullopt: half the smaller side
        std::shared_ptr<const kiln::Function<gfx::Brush(const Density&, Size)>> shader;   // Shader
        bool operator==(const BlurRadiusSpec&) const = default;

        static BlurRadiusSpec Uniform(Dp radius) { return { Kind::Uniform, { { 0, radius } } }; }
        static BlurRadiusSpec VerticalGradient(Dp startRadius, Dp endRadius) { return { Kind::Vertical, { { 0, startRadius }, { 1, endRadius } } }; }
        static BlurRadiusSpec VerticalGradient(std::vector<BlurStop> stops) { return { Kind::Vertical, Sorted(std::move(stops)) }; }
        static BlurRadiusSpec HorizontalGradient(Dp startRadius, Dp endRadius) { return { Kind::Horizontal, { { 0, startRadius }, { 1, endRadius } } }; }
        static BlurRadiusSpec HorizontalGradient(std::vector<BlurStop> stops) { return { Kind::Horizontal, Sorted(std::move(stops)) }; }
        static BlurRadiusSpec LinearGradient(Offset startDp, Offset endDp, Dp startRadius, Dp endRadius) {
            return { Kind::Linear, { { 0, startRadius }, { 1, endRadius } }, startDp, endDp };
        }
        static BlurRadiusSpec LinearGradient(Offset startDp, Offset endDp, std::vector<BlurStop> stops) {
            return { Kind::Linear, Sorted(std::move(stops)), startDp, endDp };
        }
        static BlurRadiusSpec RadialGradient(Dp startRadius, Dp endRadius, std::optional<Offset> centerDp = std::nullopt,
                                             std::optional<Dp> fallOff = std::nullopt) {
            return { Kind::Radial, { { 0, startRadius }, { 1, endRadius } }, std::nullopt, std::nullopt, centerDp, fallOff };
        }
        static BlurRadiusSpec RadialGradient(std::vector<BlurStop> stops, std::optional<Offset> centerDp = std::nullopt,
                                             std::optional<Dp> fallOff = std::nullopt) {
            return { Kind::Radial, Sorted(std::move(stops)), std::nullopt, std::nullopt, centerDp, fallOff };
        }
        // BlurRadiusSpec.shader(maxRadius, block); a negative maxRadius throws std::invalid_argument.
        static BlurRadiusSpec Shader(Dp maxRadius, kiln::Function<gfx::Brush(const Density&, Size)> block) {
            if (maxRadius.value < 0) throw std::invalid_argument("maxRadius must be >= 0");
            BlurRadiusSpec s{ Kind::Shader, { { 0, maxRadius } } };
            s.shader = std::make_shared<const kiln::Function<gfx::Brush(const Density&, Size)>>(std::move(block));
            return s;
        }
        // createRenderEffect(size, density, edgeTreatment, grainIntensity): this blur as a layer's
        // render effect, for the size and density it draws with. `grainIntensity` (0 to 1) adds film
        // grain where it blurs.
        struct RenderEffect CreateRenderEffect(gfx::TileMode edgeTreatment = gfx::TileMode::Clamp, float grainIntensity = 0) const;

    private:
        static std::vector<BlurStop> Sorted(std::vector<BlurStop> s) {
            std::stable_sort(s.begin(), s.end(), [](const BlurStop& a, const BlurStop& b) { return a.fraction < b.fraction; });
            if (s.size() > 16) s.resize(16);   // BlurStop.MaxStops
            return s;
        }
    };

    // A render effect on a graphics layer's image (RenderEffect): a Gaussian blur (radii in
    // pixels, which HWUI turns into sigmas; `edgeTreatment` is how pixels outside the image read,
    // Clamp or Decal), a blur whose radius varies (BlurRadiusSpec::CreateRenderEffect) or an
    // offset, applied after its `input` effect.
    struct RenderEffect {
        enum class Kind : std::uint8_t { Blur, Offset, Progressive };
        Kind kind = Kind::Blur;
        float x = 0, y = 0;   // blur radii or offset
        gfx::TileMode edgeTreatment = gfx::TileMode::Clamp;
        bool inDp = false;    // Modifier.blur: radii in dp, converted with the draw's density
        std::shared_ptr<const RenderEffect> input;
        std::shared_ptr<const BlurRadiusSpec> spec;   // Progressive
        float grainIntensity = 0;                     // film grain over a blur, 0 to 1
        static RenderEffect Blur(float radiusX, float radiusY, gfx::TileMode edgeTreatment = gfx::TileMode::Clamp,
                                 std::shared_ptr<const RenderEffect> input = {}) {
            return { Kind::Blur, radiusX, radiusY, edgeTreatment, false, std::move(input) };
        }
        static RenderEffect Offset(float x, float y, std::shared_ptr<const RenderEffect> input = {}) {
            return { Kind::Offset, x, y, gfx::TileMode::Clamp, false, std::move(input) };
        }
        bool operator==(const RenderEffect& o) const {
            return kind == o.kind && x == o.x && y == o.y && edgeTreatment == o.edgeTreatment && inDp == o.inDp &&
                   (input == o.input || (input && o.input && *input == *o.input)) &&
                   (spec == o.spec || (spec && o.spec && *spec == *o.spec)) && grainIntensity == o.grainIntensity;
        }
    };

    // LayerOutsets: how far past its bounds a layer's offscreen image reaches (an offscreen
    // layer, for alpha or a colour filter, clips to it). Clips, shadows and transforms ignore it.
    struct LayerOutsets {
        Dp left{ 0 }, top{ 0 }, right{ 0 }, bottom{ 0 };
        static LayerOutsets All(Dp all) { return { all, all, all, all }; }
        static LayerOutsets Symmetric(Dp vertical, Dp horizontal) { return { horizontal, vertical, horizontal, vertical }; }
        static LayerOutsets Zero() { return {}; }
        bool operator==(const LayerOutsets& o) const {
            return left.value == o.left.value && top.value == o.top.value && right.value == o.right.value && bottom.value == o.bottom.value;
        }
    };

    // TransformOrigin: a pivot as fractions of a layer's size.
    struct TransformOrigin {
        float pivotFractionX = 0.5f, pivotFractionY = 0.5f;
        static constexpr TransformOrigin Center() { return {}; }
        bool operator==(const TransformOrigin&) const = default;
    };

    struct GraphicsLayerParams {
        float alpha = 1, scaleX = 1, scaleY = 1, translationX = 0, translationY = 0;
        float rotationZ = 0;                  // degrees, clockwise
        // Degrees about the horizontal / vertical axis through the pivot, seen by a camera
        // `cameraDistance` away (RenderNode units: 72 px each, so 8 = 576 px). The layer renders
        // offscreen and is composited in perspective.
        float rotationX = 0, rotationY = 0, cameraDistance = 8;
        CompositingStrategy compositingStrategy = CompositingStrategy::Auto;
        std::optional<RenderEffect> renderEffect;   // renders offscreen and composites through it
        // A render effect on what is drawn behind the layer, under its content (the layer's clip,
        // transform, alpha, filter and render effect apply to the result). It sees what was drawn
        // before the layer in the same window, within the bounds and `outsets`; a Decal Gaussian
        // blur also reads and fades out past them. A perspective layer samples the projected
        // scene, filters it in flat layer coordinates and then composites it in perspective.
        std::optional<RenderEffect> backdropRenderEffect;
        // How the layer composites onto what is below, and a colour filter on its image; either
        // other than the default makes the layer offscreen (GraphicsLayer requiresCompositingLayer).
        gfx::BlendMode blendMode = gfx::BlendMode::SrcOver;
        std::optional<gfx::ColorFilter> colorFilter;
        // Elevation shadow (px) under the window's light, its outline the layer's shape, tinted
        // by the ambient and spot colours (DefaultShadowColor: black).
        float shadowElevation = 0;
        Color ambientShadowColor = Color(0xFF000000u), spotShadowColor = Color(0xFF000000u);
        float originX = 0.5f, originY = 0.5f; // transform origin (pivot) as a fraction of the size
        bool clip = false;
        CornerShape shape;
        std::shared_ptr<const gfx::Shape> clipShape;   // overrides `shape` when set
        // Read-only in a block: the layer's size (GraphicsLayerScope.size); a block reading it
        // runs again when the size changes.
        Size size;
        // outsets (GraphicsLayerScope.outsets), and a recorded layer's own (setOutsets, px).
        LayerOutsets outsets;
        std::array<int, 4> outsetsPx{};
        bool operator==(const GraphicsLayerParams&) const = default;
    };
    Modifier GraphicsLayer(Modifier m, GraphicsLayerParams p);
    // graphicsLayer { }: the block sets the properties; state it reads is observed, so an
    // animated value redraws the layer without recomposing the caller.
    Modifier GraphicsLayer(Modifier m, kiln::Function<void(GraphicsLayerParams&)> block);
    // LayerBlockRefresh: runs a block layer's block again now (updateLayerBlock), so a layout
    // placing children inside it maps them through values it has just changed.
    struct LayerBlockRefresh {
        kiln::Function<void()> refresh;   // set while the layer is attached
        void operator()() const { if (refresh) refresh(); }
    };
    Modifier GraphicsLayer(Modifier m, kiln::Function<void(GraphicsLayerParams&)> block, std::shared_ptr<LayerBlockRefresh> handle);
    // A graphics layer to place a child in (Placeable.placeWithLayer { }): pass it to
    // PlacementScope::PlaceWithLayer. Layers with equal params count as the same layer.
    std::shared_ptr<ui::DrawModifier> PlacementLayer(const GraphicsLayerParams& p);
    namespace detail {
        // Draws `content` as a graphicsLayer with `p` would (at the scope's size); for
        // layer::DrawLayer.
        void DrawWithLayerParams(ui::ContentDrawScope& s, const GraphicsLayerParams& p, kiln::Function<void()> content);
    }
    // Whether an element is a graphicsLayer (GraphicsLayerElement).
    bool IsGraphicsLayerElement(const ui::ModifierElement& e);
    // The layer's full matrix (row-major 3x3, projective with rotationX/Y) for a layer of `size`.
    void GraphicsLayerMatrix(const GraphicsLayerParams& p, Size size, float out[9]);
    // Modifier.shadow(elevation, shape = RectangleShape, clip = elevation > 0, ambientColor,
    // spotColor): a graphics layer casting an elevation shadow of `shape` (and clipping to it).
    Modifier ShadowMod(Modifier m, Dp elevation, std::shared_ptr<const gfx::Shape> shape = nullptr, std::optional<bool> clip = std::nullopt,
                    Color ambientColor = Color(0xFF000000u), Color spotColor = Color(0xFF000000u));
    inline Modifier Rotate(Modifier m, float degrees) { GraphicsLayerParams p; p.rotationZ = degrees; return GraphicsLayer(std::move(m), p); }
    inline Modifier Alpha(Modifier m, float a) { GraphicsLayerParams p; p.alpha = a; return GraphicsLayer(std::move(m), p); }
    // Modifier.blur's edge treatment: Rectangle clips the blurred image to the bounds, a shape to
    // that shape (both read clamped edges); Unbounded lets the blur spread past the bounds.
    struct BlurredEdgeTreatment {
        bool clip = true;
        std::shared_ptr<const gfx::Shape> shape;   // null with clip: the bounds
        static BlurredEdgeTreatment Rectangle() { return {}; }
        static BlurredEdgeTreatment Unbounded() { return { false, nullptr }; }
        static BlurredEdgeTreatment Of(std::shared_ptr<const gfx::Shape> shape) { return { true, std::move(shape) }; }
    };
    Modifier Blur(Modifier m, Dp radiusX, Dp radiusY, BlurredEdgeTreatment edgeTreatment = BlurredEdgeTreatment::Rectangle());
    // Modifier.blur(blurRadiusSpec, edgeTreatment, alpha, grainIntensity). Grain is film grain over
    // what is blurred, 0 to 1 (more or less is clamped, NaN is none).
    Modifier Blur(Modifier m, BlurRadiusSpec spec, BlurredEdgeTreatment edgeTreatment = BlurredEdgeTreatment::Rectangle(), float alpha = 1,
                  float grainIntensity = 0);
    // BlurScope: what a Modifier.blur { } block sets, run as a layer block (so animating the
    // radius re-applies the effect without recording the content again); `size` is the layer's.
    struct BlurScope : ui::Density {
        ui::DpSize size;
        BlurRadiusSpec blurRadiusSpec = BlurRadiusSpec::Uniform(Dp(0));
        BlurredEdgeTreatment edgeTreatment = BlurredEdgeTreatment::Rectangle();
        float alpha = 1;
        float grainIntensity = 0;
    };
    // Modifier.blur(block).
    Modifier Blur(Modifier m, kiln::Function<void(BlurScope&)> block);
    inline Modifier Blur(Modifier m, Dp radius, BlurredEdgeTreatment edgeTreatment = BlurredEdgeTreatment::Rectangle()) {
        return Blur(std::move(m), radius, radius, std::move(edgeTreatment));
    }
    // Modifier.backdropBlur: blurs what is drawn behind, with the content sharp on top (frosted
    // glass). Modifiers before it are part of what is blurred. The edge treatment clips the blur and
    // the content to its shape; Unbounded clips neither and fades the blur out around the bounds.
    Modifier BackdropBlur(Modifier m, Dp radiusX, Dp radiusY, BlurredEdgeTreatment edgeTreatment = BlurredEdgeTreatment::Rectangle());
    inline Modifier BackdropBlur(Modifier m, Dp radius, BlurredEdgeTreatment edgeTreatment = BlurredEdgeTreatment::Rectangle()) {
        return BackdropBlur(std::move(m), radius, radius, std::move(edgeTreatment));
    }
    Modifier BackdropBlur(Modifier m, BlurRadiusSpec spec, BlurredEdgeTreatment edgeTreatment = BlurredEdgeTreatment::Rectangle(), float grainIntensity = 0);
    // BackdropBlurScope: what the block sets, run as a layer block.
    struct BackdropBlurScope : ui::Density {
        ui::DpSize size;
        BlurRadiusSpec blurRadiusSpec = BlurRadiusSpec::Uniform(Dp(0));
        BlurredEdgeTreatment edgeTreatment = BlurredEdgeTreatment::Rectangle();
        float grainIntensity = 0;
    };
    Modifier BackdropBlur(Modifier m, kiln::Function<void(BackdropBlurScope&)> block);
    inline Modifier ClipToBounds(Modifier m) { GraphicsLayerParams p; p.clip = true; return GraphicsLayer(std::move(m), p); }
    inline Modifier Clip(Modifier m, std::shared_ptr<const gfx::Shape> shape) { GraphicsLayerParams p; p.clip = true; p.clipShape = std::move(shape); return GraphicsLayer(std::move(m), p); }
    inline Modifier Clip(Modifier m, CornerShape shape) { GraphicsLayerParams p; p.clip = true; p.shape = shape; return GraphicsLayer(std::move(m), p); }


    namespace detail {
        template<typename T>
        struct LocalProviderParams {
            const ui::ModifierLocal<T>* key = nullptr;
            kiln::Function<T()> value;
            bool operator==(const LocalProviderParams&) const { return false; }
        };
        template<typename T>
        struct LocalProviderNode final : ui::ModifierNode {
            LocalProviderParams<T> params;
            explicit LocalProviderNode(LocalProviderParams<T> p) : params(std::move(p)) {}
            void OnAttach() override { Update(); }
            void OnParamsChanged() { Update(); }
            // The value is computed under observation: a state it reads provides anew.
            void Update() { ObserveReads([this] { m_Value = params.value(); }); Provide(*params.key, m_Value); }
            void OnObservedReadsChanged() override { Update(); }
            T m_Value{};
        };
    }
    template<typename T>
    Modifier ModifierLocalProvider(Modifier m, const ui::ModifierLocal<T>& key, kiln::Function<T()> value) {
        return m.With<detail::LocalProviderNode<T>>(detail::LocalProviderParams<T>{ &key, std::move(value) });
    }

}
