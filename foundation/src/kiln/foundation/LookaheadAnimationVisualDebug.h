#pragma once

// In-app animation diagnostics (LookaheadAnimationVisualDebugHelper.kt). Off outside the
// provider. Nested providers override their own subtree, including subcompositions.
#include "kiln/runtime/Composition.h"
#include "kiln/ui/Geometry.h"

namespace kiln::foundation {
    struct LookaheadAnimationVisualDebugConfig {
        bool showKeyLabels = false;
        ui::Color activeElementColor = ui::Color::Unspecified();
        // Additional options from the experimental provider.
        bool isEnabled = true;
        ui::Color overlayColor{ 0x8034A853 };
        ui::Color multipleMatchesColor{ 0xFFEA4335 };
        ui::Color unmatchedElementColor{ 0xFF9AA0A6 };
        ui::Color inactiveElementColor = ui::Color::Black();
        bool showActiveElementVisualizations = true;
        bool operator==(const LookaheadAnimationVisualDebugConfig&) const = default;
    };

    // A null config disables debugging. Copy the current value to override one option
    // in a subtree without enabling diagnostics where the parent disabled them.
    inline rt::Local<std::optional<LookaheadAnimationVisualDebugConfig>> LocalLookaheadAnimationVisualDebugConfig{ std::nullopt };

    void LookaheadAnimationVisualDebugging(kiln::Function<void()> content, LookaheadAnimationVisualDebugConfig config = {}, rt::Key key = {});
    void CustomizedLookaheadAnimationVisualDebugging(ui::Color debugColor, kiln::Function<void()> content, rt::Key key = {});
}
