#include "kiln/material3/NavigationTransitions.h"
#include <kiln/Function.h>

#include "kiln/material3/MaterialTheme.h"
#include "kiln/material3/internal/SearchBarInternal.h"
#include "kiln/navigation3/detail/SharedAxis.h"
#include "kiln/ui/ColorSpace.h"

#include <utility>

namespace kiln::material3 {

    using namespace foundation;
    using ui::IntOffset;
    using ui::IntSize;

    namespace internal {
        IntOffset CalculateSlideOffset(IntSize fullSize, float currentScale, float rawYDelta, float displayBoundsMargin, float pivotFractionX) {
            return navigation3::detail::shared_axis::SlideOffset(fullSize, currentScale, rawYDelta, displayBoundsMargin, pivotFractionX);
        }
        float CalculateDampedVerticalOffset(float rawYDelta, float containerHeight, float currentScale, float displayBoundsMargin) {
            return navigation3::detail::shared_axis::DampedVerticalOffset(rawYDelta, containerHeight, currentScale, displayBoundsMargin);
        }
    }

    namespace HorizontalSharedAxisNavigationTransitions {
        namespace shared = navigation3::detail::shared_axis;

        ui::Color scrimColor() {
            const bool isDark = ui::Luminance(MaterialTheme::colorScheme().onSurface) > 0.5f;
            return MaterialTheme::colorScheme().scrim.WithAlpha(isDark ? shared::ScrimAlphaDark : shared::ScrimAlphaLight);
        }
        ContentTransform forwardTransform() { return shared::ForwardTransform(); }
        ContentTransform backwardTransform() { return shared::BackwardTransform(); }
        std::shared_ptr<MutableContentTransform> predictiveBackTransform(kiln::Function<ui::BackEvent()> backEvent, const ui::Density& density,
                                                                         ui::Color scrim) {
            return shared::PredictiveBackTransform(std::move(backEvent), density, scrim, false);
        }
    }

    namespace FadeThroughNavigationTransitions {
        namespace {
            constexpr int FadeOutDurationMillis = 90, FadeInDurationMillis = 210;
            constexpr float InitialScale = 0.8f, TargetScale = 1.05f;
        }

        ContentTransform transform() {
            return TogetherWith(FadeIn(anim::Tween(FadeInDurationMillis, FadeOutDurationMillis, anim::Linear())) + ScaleIn(DefaultEnterExitSpring(), InitialScale),
                                FadeOut(anim::Tween(FadeOutDurationMillis, 0, anim::Linear())) + ScaleOut(DefaultEnterExitSpring(), TargetScale));
        }

        std::shared_ptr<MutableContentTransform> predictiveBackTransform(kiln::Function<ui::BackEvent()> backEvent, const ui::Density& density) {
            const float margin = density.ToPx(navigation3::detail::shared_axis::DisplayBoundsMargin);
            const float initialTouchY = backEvent().touchY;
            return MakeMutableContentTransform(false, false, {}, {}, [=](MutableContentTransform& m) {
                m.InitialContentTransform([=](TransformScope& s, IntSize fullSize) {
                    const ui::BackEvent event = backEvent();
                    const float rawYDelta = event.touchY - initialTouchY;
                    const float currentScale = 1.0f - internal::PredictiveBackTransform(event.progress) * navigation3::detail::shared_axis::ScaleProgressMultiplier;
                    s.SetAlpha(1);
                    s.SetScale(currentScale);
                    s.SetTransformOrigin(TransformOrigin::Center());
                    s.SetOffset(internal::CalculateSlideOffset(fullSize, currentScale, rawYDelta, margin));
                });
                m.TargetContentTransform([](TransformScope& s, IntSize) {
                    s.SetAlpha(0);
                    s.SetScale(InitialScale);
                    s.SetTransformOrigin(TransformOrigin::Center());
                });
            });
        }
    }

}
