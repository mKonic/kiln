#pragma once

// SVG images as ImageVectors: icons and simple drawings exported from a design tool.

#include "kiln/graphics/vector/ImageVector.h"

namespace kiln::gfx::vector {

    // An SVG document: shapes, groups, transforms, clip paths, gradients, `use` and simple styles
    // (attributes, style="" and .class rules). Without a colour, shapes are black, for an icon to
    // tint. Throws std::invalid_argument, saying why, for what it cannot draw: text, pictures,
    // masks, filters and patterns.
    ImageVectorPtr ParseSvg(std::string_view svg, bool autoMirror = false);

    // An icon, 24 dp: one of kiln_icons.h (KILN_ICON_SEARCH), which is path data with an optional
    // "[viewBox rtl]" before it, or an SVG document at its own size. Kept until the process ends,
    // so for the icons an app has, not for ones it downloads.
    const ImageVectorPtr& IconVector(std::string_view icon);

}
