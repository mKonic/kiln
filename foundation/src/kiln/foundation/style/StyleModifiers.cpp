#include "kiln/foundation/style/StyleModifiers.h"
#include <kiln/Function.h>

#include "kiln/foundation/Border.h"
#include "kiln/foundation/Shadow.h"
#include "kiln/ui/Draw.h"
#include "kiln/ui/Semantics.h"

#include <algorithm>
#include <cmath>

namespace kiln::foundation {

    namespace {

        using ui::Constraints;

        int AddMaxWithMinimum(int max, int value) { return max == Constraints::Infinity ? max : std::max(max + value, 0); }

        // --- Placement.kt ---------------------------------------------------------------------

        struct PlacementParams {
            std::shared_ptr<const kiln::Function<void(PlacementModifierScope&)>> block;
            bool operator==(const PlacementParams&) const = default;
        };
        struct PlacementNode final : ui::ModifierNode, ui::LayoutModifier {
            PlacementParams params;
            explicit PlacementNode(PlacementParams p) : params(std::move(p)) {}
            void OnParamsChanged() { InvalidateMeasure(); }
            ui::LayoutModifier* AsLayout() override { return this; }
            ui::MeasureResult Measure(ui::MeasureScope& s, ui::Measurable& measurable, const Constraints& constraints) override {
                // Reads in the block are observed by the measure.
                PlacementModifierScope scope;
                if (params.block && *params.block) (*params.block)(scope);
                auto px = [&](ui::Dp d) { return d.Specified() ? s.ToPx(d) : 0.0f; };
                const float start = px(scope.left), end = px(scope.right), top = px(scope.top), bottom = px(scope.bottom);
                // An unspecified side is NaN in Compose, and so is the sum of both, which rounds to 0: the
                // sides only take from the space (and add to the size) when both are given.
                const int horizontal = scope.left.Specified() && scope.right.Specified() ? ui::RoundJava(start + end) : 0;
                const int vertical = scope.top.Specified() && scope.bottom.Specified() ? ui::RoundJava(top + bottom) : 0;
                int minWidth = std::max(constraints.minWidth - horizontal, 0);
                int maxWidth = AddMaxWithMinimum(constraints.maxWidth, horizontal);
                int minHeight = std::max(constraints.minHeight - vertical, 0);
                int maxHeight = AddMaxWithMinimum(constraints.maxHeight, vertical);

                auto axis = [&](ui::Dp minD, ui::Dp maxD, const Breadth& size, int& lo, int& hi, bool bounded, bool bothSides) {
                    int styleMin = 0, styleMax = Constraints::Infinity;
                    if (maxD.Specified()) styleMax = std::max(ui::RoundJava(s.ToPx(maxD)), 0);
                    if (minD.Specified()) styleMin = std::clamp(ui::RoundJava(s.ToPx(minD)), 0, styleMax);
                    if (size.IsDistance()) {
                        styleMin = std::clamp(ui::RoundJava(s.ToPx(size.distance)), styleMin, styleMax);
                        styleMax = styleMin;
                    }
                    if (styleMin != 0) lo = std::clamp(styleMin, lo, hi);
                    if (styleMax != Constraints::Infinity) hi = std::clamp(styleMax, lo, hi);
                    // A fraction of what is left, after the incoming constraints.
                    if (size.IsFraction()) {
                        if (bounded) {
                            const int v = std::clamp(ui::RoundJava(float(hi) * size.fraction), lo, hi);
                            lo = hi = v;
                        } else if (bothSides) {
                            lo = hi;
                        }
                    }
                };
                axis(scope.minWidth, scope.maxWidth, scope.width, minWidth, maxWidth, constraints.HasBoundedWidth(),
                     scope.left.Specified() && scope.right.Specified());
                axis(scope.minHeight, scope.maxHeight, scope.height, minHeight, maxHeight, constraints.HasBoundedHeight(),
                     scope.top.Specified() && scope.bottom.Specified());

                ui::Placeable& p = measurable.Measure(Constraints{ minWidth, maxWidth, minHeight, maxHeight });
                // Anchored to the right / bottom when only that side is given.
                const int x = !scope.left.Specified() && scope.right.Specified() ? constraints.maxWidth - p.Width() - ui::RoundJava(end)
                                                                                 : ui::RoundJava(start);
                const int y = scope.bottom.Specified() && !scope.top.Specified() ? constraints.maxHeight - p.Height() - ui::RoundJava(bottom)
                                                                                 : ui::RoundJava(top);
                return s.Layout(p.Width() + horizontal, p.Height() + vertical, [&p, x, y](ui::PlacementScope& place) { place.Place(p, x, y); });
            }
        };

        // --- Appearance.kt --------------------------------------------------------------------

        struct AppearanceParams {
            std::shared_ptr<const kiln::Function<void(AppearanceScope&)>> block;
            bool operator==(const AppearanceParams&) const = default;
        };
        struct AppearanceNode final : ui::ModifierNode, ui::DrawModifier, ui::SemanticsModifier {
            AppearanceParams params;
            explicit AppearanceNode(AppearanceParams p) : params(std::move(p)) {}
            void OnParamsChanged() { InvalidateDraw(); }
            ui::DrawModifier* AsDraw() override { return this; }
            ui::SemanticsModifier* AsSemantics() override { return this; }
            void ApplySemantics(ui::SemanticsConfiguration& c) override {
                if (m_LastShape) c.shape = m_LastShape;
            }

            void Draw(ui::ContentDrawScope& s) override {
                // Reads in the block are observed by the draw.
                AppearanceScope scope;
                if (params.block && *params.block) (*params.block)(scope);
                const ShapePtr shape = scope.shape ? scope.shape : RectangleShape();
                if (scope.dropShadow.kind != Shadows::Kind::None) DrawShadows(s, scope.dropShadow, shape, false);

                const gfx::Outline outline = Outline(s, shape);
                const bool hasBorder = scope.borderWidth.Specified() && s.RoundToPx(scope.borderWidth / 2) > 0;
                auto fill = [&](const Fill& f) {
                    if (f.kind == Fill::Kind::Brush) DrawOutline(s, outline, f.brush);
                    else if (f.kind == Fill::Kind::Color && f.color.Specified()) DrawOutline(s, outline, f.color);
                };
                fill(scope.background);
                s.DrawContent();
                fill(scope.foreground);
                if (hasBorder) {
                    // Black when the border has no fill.
                    const gfx::Brush brush = scope.border.kind == Fill::Kind::Brush   ? scope.border.brush
                                             : scope.border.kind == Fill::Kind::Color ? gfx::Brush::SolidColor(scope.border.color)
                                                                                      : gfx::Brush::SolidColor(ui::Color(0xFF000000u));
                    m_Border.DrawBorder(s, scope.borderWidth, brush, outline);
                }
                if (scope.innerShadow.kind != Shadows::Kind::None) DrawShadows(s, scope.innerShadow, shape, true);
                if (m_LastShape != shape) {
                    m_LastShape = shape;
                    InvalidateSemantics();
                }
            }

        private:
            gfx::Outline Outline(ui::ContentDrawScope& s, const ShapePtr& shape) {
                const ui::Size size = s.GetSize();
                if (!(m_OutlineSize == size && m_OutlineDirection == s.Direction() && m_OutlineShape == shape)) {
                    m_Outline = shape->CreateOutline(size, s.Direction(), s);
                    m_OutlineSize = size;
                    m_OutlineDirection = s.Direction();
                    m_OutlineShape = shape;
                }
                return m_Outline;
            }
            // Each shadow's painter is kept while the shadow and shape stay the same.
            void DrawShadows(ui::ContentDrawScope& s, const Shadows& shadows, const ShapePtr& shape, bool inner) {
                auto& cache = inner ? m_Inner : m_Drop;
                if (cache.shape != shape) cache = {};
                cache.shape = shape;
                cache.shadows.resize(shadows.shadows.size());
                cache.painters.resize(shadows.shadows.size());
                for (std::size_t i = 0; i < shadows.shadows.size(); ++i) {
                    const auto& shadow = shadows.shadows[i];
                    if (!cache.painters[i] || !cache.shadows[i] || !(*cache.shadows[i] == shadow)) {
                        if (inner) cache.painters[i] = std::make_shared<InnerShadowPainter>(shape, shadow);
                        else cache.painters[i] = std::make_shared<DropShadowPainter>(shape, shadow);
                        cache.shadows[i] = shadow;
                    }
                    cache.painters[i]->Draw(s, s.GetSize());
                }
            }
            struct ShadowCache {
                ShapePtr shape;
                std::vector<std::optional<gfx::shadow::Shadow>> shadows;
                std::vector<std::shared_ptr<PaintedShadowPainter>> painters;
            };
            BorderRenderer m_Border;
            ShadowCache m_Drop, m_Inner;
            ShapePtr m_LastShape;
            gfx::Outline m_Outline;
            ui::Size m_OutlineSize{ -1, -1 };
            ui::LayoutDirection m_OutlineDirection = ui::LayoutDirection::Ltr;
            ShapePtr m_OutlineShape;
        };
    }

    Modifier Placement(Modifier m, kiln::Function<void(PlacementModifierScope&)> block) {
        return m.With<PlacementNode>(PlacementParams{ std::make_shared<const kiln::Function<void(PlacementModifierScope&)>>(std::move(block)) });
    }

    Modifier Appearance(Modifier m, kiln::Function<void(AppearanceScope&)> block) {
        return m.With<AppearanceNode>(AppearanceParams{ std::make_shared<const kiln::Function<void(AppearanceScope&)>>(std::move(block)) });
    }

}
