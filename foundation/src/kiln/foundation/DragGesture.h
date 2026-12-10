#pragma once

#include "kiln/foundation/Gestures.h"
#include "kiln/foundation/Scroll.h"

namespace kiln::foundation::detail {

    // The direct pointer side of Compose's DragGestureNode. The modifier owns gesture
    // recognition and interactions; draggable and scrollable supply the action to run.
    struct DragGestureCallbacks {
        bool allowMouse = true;
        kiln::Function<bool()> canStart;  // checked before consuming down or slop
        kiln::Function<bool()> ownsDrag;  // false when another mutation replaced this drag
        kiln::Function<bool()> startImmediately;
        kiln::Function<void(Offset, Density, const ViewConfiguration&)> onStart;
        kiln::Function<void(Offset)> onDelta;
        kiln::Function<void(Offset)> onStop;
        kiln::Function<void()> onReset;   // cleanup even when the node detaches
        kiln::Function<void()> onCancel;  // notification for input cancellation
    };

    Modifier DragGesture(Modifier m, rt::Keys keys, std::optional<Orientation> orientation, bool enabled,
                         std::shared_ptr<MutableInteractionSource> source, DragGestureCallbacks callbacks);

}
