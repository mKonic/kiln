#pragma once

#include "kiln/foundation/Compose.h"
#include <kiln/Function.h>
#include "kiln/material3/ListItem.h"

#include <array>

namespace kiln::material3::internal {
    // The source uses five multi-content slots and measures only each slot's first node.
    // `padding` is around it already and counts towards the minimum height. Private wrappers preserve empty slots and leave extra emitted nodes unplaced.
    void ListItemLayout(const ui::Modifier& modifier, bool legacy, const foundation::PaddingValues& padding,
                        ListItemVerticalAlignment alignment, std::array<kiln::Function<void()>, 5> slots);
}
