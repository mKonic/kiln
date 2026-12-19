#pragma once

// The style modifiers (foundation style/Placement.kt, Appearance.kt):
//   - Placement { }: insets from the sides (left / right / top / bottom; one of a pair anchors
//     the element to that side), min / max sizes and a width / height (a distance or a fraction
//     of the incoming maximum), applied while measuring;
//   - Appearance { }: background, content, foreground, border and painted shadows in a shape.
// Blocks read state observably: a change measures or draws again without recomposing. A design
// system sets them from its own style properties, with StyleResolver::Resolve and IfSet.

#include "kiln/foundation/Layouts.h"
#include <kiln/Function.h>
#include "kiln/foundation/style/StyleResolver.h"

#include <functional>
#include <memory>

namespace kiln::foundation {

    // PlacementModifierScope: unspecified sides and sizes leave the constraints alone.
    struct PlacementModifierScope {
        ui::Dp left = ui::Dp::Unspecified(), right = ui::Dp::Unspecified(), top = ui::Dp::Unspecified(), bottom = ui::Dp::Unspecified();
        ui::Dp minWidth = ui::Dp::Unspecified(), maxWidth = ui::Dp::Unspecified(), minHeight = ui::Dp::Unspecified(),
               maxHeight = ui::Dp::Unspecified();
        Breadth width, height;
    };
    Modifier Placement(Modifier m, kiln::Function<void(PlacementModifierScope&)> block);

    // AppearanceScope: what is drawn, in `shape` (the element's semantics shape too).
    struct AppearanceScope {
        Fill background, foreground;
        ui::Dp borderWidth = ui::Dp::Unspecified();
        Fill border;
        Shadows dropShadow, innerShadow;
        ShapePtr shape = RectangleShape();
    };
    Modifier Appearance(Modifier m, kiln::Function<void(AppearanceScope&)> block);

}
