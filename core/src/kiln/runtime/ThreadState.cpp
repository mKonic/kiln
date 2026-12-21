// What is current on a thread. Kept out of the headers: hot reload cannot link an app's code to
// thread-local variables.
#include "kiln/runtime/AnimationTime.h"
#include "kiln/runtime/EffectContext.h"

#include <algorithm>
#include <chrono>

namespace kiln::rt {
    namespace {
        thread_local std::shared_ptr<const EffectContext> t_Context;
        thread_local std::optional<std::int64_t> t_Frame;
        thread_local std::int64_t t_LastUptime = 0;
    }

    const std::shared_ptr<const EffectContext>& EffectContext::Current() { return t_Context; }
    EffectContext::Scope::Scope(std::shared_ptr<const EffectContext> context) : m_Old(std::exchange(t_Context, std::move(context))) {}
    EffectContext::Scope::~Scope() { t_Context = std::move(m_Old); }

    AnimationTimeScope::AnimationTimeScope(std::int64_t vsyncMillis) : m_Previous(std::exchange(t_Frame, std::max(vsyncMillis, t_LastUptime))) {}
    AnimationTimeScope::~AnimationTimeScope() { t_Frame = m_Previous; }

    std::int64_t AnimationTimeScope::Millis() {
        auto& d = Dispatcher::Main();
        // The test clock is already frozen between advances and has its own epoch.
        if (!d.VirtualTime() && t_Frame) return *t_Frame;
        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(d.Now().time_since_epoch()).count();
        if (!d.VirtualTime()) t_LastUptime = now;
        return now;
    }
}
