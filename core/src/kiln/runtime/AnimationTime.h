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
        explicit AnimationTimeScope(std::int64_t vsyncMillis) : m_Previous(std::exchange(s_Frame, std::max(vsyncMillis, s_LastUptime))) {}
        ~AnimationTimeScope() { s_Frame = m_Previous; }
        AnimationTimeScope(const AnimationTimeScope&) = delete;
        AnimationTimeScope& operator=(const AnimationTimeScope&) = delete;

        static std::int64_t Millis() {
            auto& d = Dispatcher::Main();
            // The test clock is already frozen between advances and has its own epoch.
            if (!d.VirtualTime() && s_Frame) return *s_Frame;
            const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(d.Now().time_since_epoch()).count();
            if (!d.VirtualTime()) s_LastUptime = now;
            return now;
        }
    private:
        inline static thread_local std::optional<std::int64_t> s_Frame;
        inline static thread_local std::int64_t s_LastUptime = 0;
        std::optional<std::int64_t> m_Previous;
    };
}
