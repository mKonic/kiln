#pragma once

// AnimationUtils.getAnimationTimeNanosOrNowOutsideOfAnimations: use a consistent
// timestamp during the frame and uptime for input between frames. An input event can
// arrive later than the vsync timestamp of the frame processing it.
#include "kiln/runtime/Task.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>

namespace kiln::rt {
    class AnimationTimeScope {
    public:
        explicit AnimationTimeScope(std::int64_t vsyncMillis);
        ~AnimationTimeScope();
        AnimationTimeScope(const AnimationTimeScope&) = delete;
        AnimationTimeScope& operator=(const AnimationTimeScope&) = delete;

        static std::int64_t Millis();
    private:
        std::optional<std::int64_t> m_Previous;
    };
}
