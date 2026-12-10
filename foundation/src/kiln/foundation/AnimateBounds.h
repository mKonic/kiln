#pragma once

// Modifier.animateBounds (animation AnimateBoundsModifier.kt): inside a LookaheadScope, the
// layout's size and position animate from where they were to where the lookahead pass puts them,
// with the BoundsTransform's spec (by default a no-bounce MediumLow spring).

#include "kiln/foundation/SharedTransition.h"
#include "kiln/ui/Layout.h"
#include "kiln/ui/Modifier.h"

namespace kiln::foundation {

    // animateBounds(lookaheadScope, modifier, boundsTransform, animateMotionFrameOfReference):
    // `modifier` sits between the two animated layers: it is measured with the original
    // constraints, while what follows is measured with the animated size. With
    // animateMotionFrameOfReference false, offsets placed under the motion frame of reference
    // (scrolling) are not animated.
    ui::Modifier AnimateBounds(ui::Modifier m, const ui::LookaheadScope& lookaheadScope, ui::Modifier modifier = {},
                               BoundsTransform boundsTransform = {}, bool animateMotionFrameOfReference = false);

}
