#pragma once

#include "kiln/ui/Geometry.h"
#include <kiln/Function.h>

#include <optional>
#include <span>
#include <vector>

namespace kiln::media {
    enum class ResolutionAspectRatio { Ratio4By3, Ratio16By9 };
    enum class AspectRatioFallback { None, Auto };
    enum class ResolutionFallback { None, ClosestHigherThenLower, ClosestHigher, ClosestLowerThenHigher, ClosestLower };

    struct ResolutionStrategy {
        ui::IntSize bound;
        ResolutionFallback fallback = ResolutionFallback::None;
    };

    struct ResolutionSelector {
        ResolutionAspectRatio aspect = ResolutionAspectRatio::Ratio4By3;
        AspectRatioFallback aspectFallback = AspectRatioFallback::Auto;
        std::optional<ResolutionStrategy> strategy; // Unset: largest first within each aspect.
        bool preferHigherResolution = false; // Include slower high-resolution outputs, not maximum sensor mode.
        // Sizes are still in sensor coordinates. Return an ordered subset of the input.
        kiln::Function<std::vector<ui::IntSize>(std::span<const ui::IntSize>, int rotationDegrees)> filter;
    };

    namespace detail {
        std::vector<ui::IntSize> OrderCameraResolutions(const ResolutionSelector&, std::span<const ui::IntSize> normal,
            std::span<const ui::IntSize> high = {}, ui::IntSize sensor = {4, 3}, ui::IntSize maximum = {}, int rotationDegrees = 0);
    }
}
