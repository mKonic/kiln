#include "kiln/material3/FloatingActionButtonMenu.h"
#include <kiln/Function.h>

#include "kiln/foundation/Animate.h"
#include "kiln/foundation/DrawCache.h"
#include "kiln/foundation/Gestures.h"
#include "kiln/foundation/Shapes.h"
#include "kiln/material3/MaterialTheme.h"
#include "kiln/material3/Ripple.h"
#include "kiln/material3/tokens/FabBaselineTokens.h"
#include "kiln/material3/tokens/FabMediumTokens.h"
#include "kiln/material3/tokens/FabLargeTokens.h"
#include "kiln/material3/tokens/FabMenuBaselineTokens.h"
#include "kiln/material3/tokens/FabPrimaryContainerTokens.h"
#include "kiln/material3/tokens/MotionSchemeKeyTokens.h"
#include "kiln/material3/internal/Restartable.h"

#include <cmath>

namespace kiln::material3 {
    using namespace foundation;
    using namespace tokens;
    using ui::Dp;

    namespace {
        struct SizeParams { Dp size; bool fixedChild = false; bool operator==(const SizeParams&) const = default; };
        struct SizeNode final : ui::ModifierNode, ui::LayoutModifier {
            SizeParams params;
            explicit SizeNode(SizeParams p) : params(p) {}
            ui::LayoutModifier* AsLayout() override { return this; }
            void OnParamsChanged() { InvalidateMeasure(); }
            ui::MeasureResult Measure(ui::MeasureScope& s, ui::Measurable& m, const ui::Constraints& c) override {
                const int size = s.RoundToPx(params.size);
                auto& p = m.Measure(params.fixedChild ? ui::Constraints::Fixed(size, size) : c);
                return s.Layout(size, size, [&p, size](ui::PlacementScope& ps) { ps.Place(p, (size - p.Width()) / 2, (size - p.Height()) / 2); });
            }
        };
        kiln::Function<ui::Color(float)> Colors(ui::Color initial, ui::Color final, ui::Color ColorScheme::*defaultInitial,
                                                ui::Color ColorScheme::*defaultFinal) {
            if (!initial.Specified() || !final.Specified()) {
                const auto& scheme = MaterialTheme::colorScheme();
                if (!initial.Specified()) initial = scheme.*defaultInitial;
                if (!final.Specified()) final = scheme.*defaultFinal;
            }
            return [=](float progress) { return ui::Lerp(initial, final, progress); };
        }
        kiln::Function<Dp(float)> Sizes(Dp start, Dp end) {
            return [=](float progress) { return Dp(start.value + (end.value - start.value) * progress); };
        }
    }

    void ToggleFloatingActionButton(bool checked, kiln::Function<void(bool)> change, const ui::Modifier& modifier,
                                    const ToggleFloatingActionButtonOptions& options, kiln::Function<void(const ToggleFloatingActionButtonScope&)> content) {
        internal::Restartable([=] {
            const float progress = AnimateFloatAsState(checked ? 1.0f : 0.0f, Value(MotionSchemeKeyTokens::FastSpatial));
            const auto size = options.containerSize ? options.containerSize : ToggleFloatingActionButtonDefaults::containerSize();
            const auto radius = options.containerCornerRadius ? options.containerCornerRadius : ToggleFloatingActionButtonDefaults::containerCornerRadius();
            const auto color = options.containerColor ? options.containerColor : ToggleFloatingActionButtonDefaults::containerColor();
            const Dp initial = size(0);
            const auto shape = RoundedCorner(radius(progress));
            Box(SizeMod({}, initial, initial), options.contentAlignment, false, [=] {
                GraphicsLayerParams layer;
                layer.shadowElevation = rt::Composition::Current()->Read(ui::LocalDensity).ToPx(FabPrimaryContainerTokens::ContainerElevation);
                layer.clipShape = shape;
                layer.clip = true;
                auto m = Background(GraphicsLayer(modifier, layer), color(progress), shape);
                ClickableOptions toggle;
                RippleOptions ripple;
                ripple.radius = Dp(std::hypot(initial.value / 2, initial.value / 2));
                ripple.focusRingShape = shape;
                toggle.indication = Ripple(ripple);
                toggle.useLocalIndication = false;
                m = Toggleable(m, checked, change, toggle);
                m = m.With<SizeNode>(SizeParams{ size(progress) });
                Box(m, ui::Alignment::TopStart(), false, [=] { content({ progress }); });
            });
        });
    }

    namespace ToggleFloatingActionButtonDefaults {
        kiln::Function<ui::Color(float)> containerColor(ui::Color initial, ui::Color final) {
            return Colors(initial, final, &ColorScheme::primaryContainer, &ColorScheme::primary);
        }
        kiln::Function<ui::Color(float)> containerColor() { return containerColor(ui::Color::Unspecified()); }
        kiln::Function<Dp(float)> containerSize(Dp initial, Dp final) { return Sizes(initial, final); }
        kiln::Function<Dp(float)> containerSize() { return containerSize(FabBaselineTokens::ContainerHeight, FabMenuBaselineTokens::CloseButtonContainerHeight); }
        kiln::Function<Dp(float)> containerSizeMedium() { return containerSize(FabMediumTokens::ContainerHeight, FabMenuBaselineTokens::CloseButtonContainerHeight); }
        kiln::Function<Dp(float)> containerSizeLarge() { return containerSize(FabLargeTokens::ContainerHeight, FabMenuBaselineTokens::CloseButtonContainerHeight); }
        kiln::Function<Dp(float)> containerCornerRadius(Dp initial, Dp final) { return Sizes(initial, final); }
        kiln::Function<Dp(float)> containerCornerRadius() { return containerCornerRadius(Dp(16)); }
        kiln::Function<Dp(float)> containerCornerRadiusMedium() { return containerCornerRadius(Dp(20)); }
        kiln::Function<Dp(float)> containerCornerRadiusLarge() { return containerCornerRadius(Dp(28)); }
        kiln::Function<ui::Color(float)> iconColor(ui::Color initial, ui::Color final) {
            return Colors(initial, final, &ColorScheme::onPrimaryContainer, &ColorScheme::onPrimary);
        }
        kiln::Function<ui::Color(float)> iconColor() { return iconColor(ui::Color::Unspecified()); }
        kiln::Function<Dp(float)> iconSize(Dp initial, Dp final) { return Sizes(initial, final); }
        kiln::Function<Dp(float)> iconSize() { return iconSize(FabBaselineTokens::IconSize, FabMenuBaselineTokens::CloseButtonIconSize); }
        kiln::Function<Dp(float)> iconSizeMedium() { return iconSize(FabMediumTokens::IconSize, FabMenuBaselineTokens::CloseButtonIconSize); }
        kiln::Function<Dp(float)> iconSizeLarge() { return iconSize(Dp(36), FabMenuBaselineTokens::CloseButtonIconSize); }
        ui::Modifier AnimateIcon(ui::Modifier m, float progress, kiln::Function<ui::Color(float)> color, kiln::Function<Dp(float)> size) {
            if (!color) color = iconColor();
            if (!size) size = iconSize();
            m = m.With<SizeNode>(SizeParams{ size(progress), true });
            GraphicsLayerParams layer;
            layer.colorFilter = gfx::ColorFilter::Tint(color(progress));
            return GraphicsLayer(std::move(m), layer);
        }
        ui::Modifier AnimateIcon(ui::Modifier m, kiln::Function<float()> progress, kiln::Function<ui::Color(float)> color, kiln::Function<Dp(float)> size) {
            if (!progress) return AnimateIcon(std::move(m), 0.0f, std::move(color), std::move(size));
            if (!color) color = iconColor();
            if (!size) size = iconSize();
            m = LayoutMod(std::move(m), [progress, size = std::move(size)](ui::MeasureScope& s, ui::Measurable& child, const ui::Constraints&) {
                const int side = s.RoundToPx(size(progress()));
                auto& p = child.Measure(ui::Constraints::Fixed(side, side));
                return s.Layout(side, side, [&p](ui::PlacementScope& ps) { ps.Place(p, 0, 0); });
            });
            return DrawWithCache(std::move(m), [progress = std::move(progress), color = std::move(color)](CacheDrawScope& s) {
                auto graphics = s.ObtainGraphicsLayer();
                const auto bounds = s.GetSize();
                const ui::IntSize size{ int(bounds.width), int(bounds.height) };
                graphics->colorFilter = gfx::ColorFilter::Tint(color(progress()));
                return s.OnDrawWithContent([graphics = std::move(graphics), size](ui::ContentDrawScope& draw) {
                    // A content draw invalidation need not change the cached tint or size.
                    graphics->Record(draw, size, [](ui::ContentDrawScope& content) { content.DrawContent(); });
                    layer::DrawLayer(draw, *graphics);
                });
            });
        }
    }
}
