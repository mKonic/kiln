#pragma once

// HandleShape (foundation/text/selection/HandleShape.kt): the outlines of the selection and
// cursor handle icons as accessibility reports them, without their larger touch targets.

#include "kiln/graphics/Shape.h"

#include <memory>

namespace kiln::foundation {

    enum class HandleShape : unsigned char { SelectionLeft, SelectionRight, Cursor };
    const std::shared_ptr<const gfx::Shape>& HandleOutline(HandleShape shape);

}
