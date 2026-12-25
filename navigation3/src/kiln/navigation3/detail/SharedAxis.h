#pragma once

// navigation3-ui NavigationTransitions.android.kt: the horizontal shared axis NavDisplay moves its
// scenes with. Pages slide 20% and fade, the outgoing one drawn below on the way back; during the
// back gesture the leaving page shrinks towards its edge and the page below waits behind a scrim.
// Material's HorizontalSharedAxisNavigationTransitions are these, with the theme's scrim.

#include <kiln/Function.h>
#include "kiln/foundation/AnimatedVisibility.h"
#include "kiln/ui/Back.h"
#include "kiln/ui/Configuration.h"
#include "kiln/ui/Geometry.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace kiln::navigation3::detail::shared_axis {

    inline constexpr float ScrimAlphaLight = 0.2f, ScrimAlphaDark = 0.8f, SlideFraction = 0.2f, TargetScaleDelta = 0.05f;
    inline constexpr float ScaleProgressMultiplier = 0.15f, BackwardTargetContentZIndex = -10;
    inline constexpr float PivotFractionXRightEdge = 0.5f, PivotFractionXDefault = 0.9f;
    inline constexpr ui::Dp DisplayBoundsMargin{ 8 };

    // Black, stronger in the system's dark theme (inside a composition).
    inline ui::Color ScrimColor() { return ui::Color::Black().WithAlpha(ui::IsSystemInDarkTheme() ? ScrimAlphaDark : ScrimAlphaLight); }

    inline anim::SpecPtr FadeAnimationSpec() { return anim::Tween(90, 50, anim::Linear()); }

    inline float EaseBackProgress(float progress) {
        static const anim::Easing easing = anim::Easing::CubicBezier(0.1f, 0.1f, 0.0f, 1.0f);
        return easing.Transform(progress);
    }

    // How far content shrunk to currentScale may follow a vertical drag: up to the room the
    // shrink leaves less the margin, easing out (quadratic) over half the height.
    inline float DampedVerticalOffset(float rawYDelta, float containerHeight, float currentScale, float displayBoundsMargin) {
        if (containerHeight <= 0) return 0;
        const float maxDeltaY = std::max(0.0f, (containerHeight - containerHeight * currentScale) / 2.0f - displayBoundsMargin);
        const float ratio = std::min(1.0f, std::abs(rawYDelta) / (containerHeight / 2.0f));
        const float interpolated = 1.0f - (1.0f - ratio) * (1.0f - ratio);
        return maxDeltaY * interpolated * (rawYDelta < 0 ? -1.0f : 1.0f);
    }

    inline ui::IntOffset SlideOffset(ui::IntSize fullSize, float currentScale, float rawYDelta, float displayBoundsMargin, float pivotFractionX = 0.5f) {
        const float horizontal = (1.0f - currentScale) * (pivotFractionX - 0.5f) * float(fullSize.width);
        const float vertical = DampedVerticalOffset(rawYDelta, float(fullSize.height), currentScale, displayBoundsMargin);
        return { int(horizontal), int(vertical) };
    }

    inline foundation::ContentTransform ForwardTransform() {
        using namespace foundation;
        return TogetherWith(SlideInHorizontally([](int w) { return int(float(w) * SlideFraction); }) + FadeIn(FadeAnimationSpec()),
                            SlideOutHorizontally([](int w) { return int(float(-w) * SlideFraction); }) + FadeOut(FadeAnimationSpec()));
    }

    // The leaving page draws below the arriving one.
    inline foundation::ContentTransform BackwardTransform() {
        using namespace foundation;
        ContentTransform t = TogetherWith(SlideInHorizontally([](int w) { return int(float(-w) * SlideFraction); }) + FadeIn(FadeAnimationSpec()),
                                          SlideOutHorizontally([](int w) { return int(float(w) * SlideFraction); }) +
                                              ScaleOut(DefaultEnterExitSpring(), 1.0f) + FadeOut(FadeAnimationSpec()));
        t.targetContentZIndex = BackwardTargetContentZIndex;
        return t;
    }

    // The gesture phase, for a backEvent of either kind (ui::BackEvent, foundation::NavigationEvent).
    // sharedElementProgress: shared elements move along the gesture too.
    template<typename BackEventSource>
    std::shared_ptr<foundation::MutableContentTransform> PredictiveBackTransform(BackEventSource backEvent, const ui::Density& density, ui::Color scrim,
                                                                                 bool sharedElementProgress) {
        const float margin = density.ToPx(DisplayBoundsMargin);
        const float initialTouchY = backEvent().touchY;
        return foundation::MakeMutableContentTransform(false, true, {}, {}, [=](foundation::MutableContentTransform& m) {
            m.InitialContentTransform([=](foundation::TransformScope& s, ui::IntSize fullSize) {
                const auto event = backEvent();
                const float currentScale = 1.0f - EaseBackProgress(event.progress) * ScaleProgressMultiplier;
                const float pivotX = event.swipeEdge == ui::SwipeEdge::Right ? PivotFractionXRightEdge : PivotFractionXDefault;
                s.SetAlpha(1);
                s.SetScale(currentScale);
                s.SetOffset(SlideOffset(fullSize, currentScale, event.touchY - initialTouchY, margin, pivotX));
            });
            m.TargetContentTransform([=](foundation::TransformScope& s, ui::IntSize fullSize) {
                const auto event = backEvent();
                const float baseScale = 1.0f - EaseBackProgress(event.progress) * ScaleProgressMultiplier;
                s.SetAlpha(1);
                s.SetVeil(scrim);
                s.SetScale(baseScale - TargetScaleDelta);
                const ui::IntOffset vertical = SlideOffset(fullSize, baseScale, event.touchY - initialTouchY, margin);
                s.SetOffset({ int(-SlideFraction * float(fullSize.width)), vertical.y });
            });
            if (sharedElementProgress) m.SharedElementProgress([backEvent] { return backEvent().progress; });
        });
    }

}
