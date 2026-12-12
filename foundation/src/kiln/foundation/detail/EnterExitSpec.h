#pragma once

#include "kiln/foundation/AnimatedVisibility.h"

namespace kiln::foundation::detail {
    // Shared by AnimatedVisibility and sharedBounds. Re-entering content follows
    // the enter spec on a predictive seek, but an interrupted animation preserves
    // momentum unless the enter spec explicitly supplies its interruption curve.
    template<typename Part>
    anim::SpecPtr EnterExitSpec(EnterExitState current, EnterExitState target, const EnterTransition& enter, const ExitTransition& exit,
                                Part part, anim::SpecPtr fallback) {
        const auto& in = enter.config.*part;
        const auto& out = exit.config.*part;
        if (current == EnterExitState::Visible && target == EnterExitState::PostExit && out && out->spec) return out->spec;
        if (target == EnterExitState::Visible && in && in->spec) {
            if (current == EnterExitState::PreEnter) return in->spec;
            if (current == EnterExitState::PostExit) {
                if (dynamic_cast<const anim::InterruptionAwareSpec*>(in->spec.get())) return in->spec;
                return anim::InterruptionAware(in->spec, fallback);
            }
        }
        return fallback;
    }
}
