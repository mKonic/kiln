#pragma once

// scrollable2D (Scrollable2D.kt, Scrollable2DState.kt): scrolling in any direction, such as a
// pannable map or canvas. Drags after touch slop scroll through nested scrolling and the
// overscroll effect; a release flings along the direction of the release velocity.
// rememberScrollableState is the one-axis state from a lambda.

#include "kiln/foundation/Draggable.h"
#include <kiln/Function.h>
#include "kiln/foundation/Overscroll.h"
#include "kiln/foundation/Scroll.h"

#include <functional>
#include <memory>

namespace kiln::foundation {

    // rememberScrollableState(consumeScrollDelta): a ScrollableState that hands each delta to
    // the lambda (the latest one), which returns what it consumed.
    class LambdaScrollableState final : public ScrollableState {
    public:
        explicit LambdaScrollableState(kiln::Function<float(float)> consume) : m_Consume(std::move(consume)) {}
        float ConsumeScrollDelta(float delta) override { return m_Consume ? m_Consume(delta) : 0; }
        void SetConsume(kiln::Function<float(float)> f) { m_Consume = std::move(f); }

    private:
        kiln::Function<float(float)> m_Consume;
    };
    LambdaScrollableState& RememberScrollableState(kiln::Function<float(float)> consumeScrollDelta, rt::Key key = {});

    // Scrollable2DState: consumes 2D deltas (returns what it used).
    class Scrollable2DState {
    public:
        explicit Scrollable2DState(kiln::Function<Offset(Offset)> consume) : m_Consume(std::move(consume)) {}
        Offset ConsumeScrollDelta(Offset delta) { return m_Consume ? m_Consume(delta) : Offset{}; }
        // dispatchRawDelta: outside of a scroll.
        Offset DispatchRawDelta(Offset delta) { return ConsumeScrollDelta(delta); }
        bool IsScrollInProgress() const { return m_InProgress.Get(); }
        // canScroll(offset): whether it can scroll in that direction (the default state always can).
        bool CanScroll([[maybe_unused]] Offset delta) const { return true; }
        // scroll { }: same or higher priority stops the current mutation.
        struct Scroll2DScope { kiln::Function<Offset(Offset)> scrollBy; Offset ScrollBy(Offset pixels) const { return scrollBy(pixels); } };
        rt::Task<> Scroll(kiln::Function<rt::Task<>(const Scroll2DScope&)> block, MutatePriority priority = MutatePriority::Default);
        void StopScroll(MutatePriority priority = MutatePriority::Default);
        // internal, shared by programmatic scroll, drag and fling
        void SetConsume(kiln::Function<Offset(Offset)> f) { m_Consume = std::move(f); }
        std::uint64_t BeginScroll(MutatePriority priority, kiln::Function<void()> onInterrupt);
        void EndScroll(std::uint64_t token);
        bool IsCurrentScroll(std::uint64_t token) const { return m_Mutex.IsHeld(token); }
        bool CanStartScroll(MutatePriority priority) const { return !m_InProgress.Peek() || priority >= m_Priority; }
        std::weak_ptr<const char> AliveToken() const { return m_Alive; }

    private:
        void SetScrollInProgress(bool v) { if (m_InProgress.Peek() != v) m_InProgress.Set(v); }
        kiln::Function<Offset(Offset)> m_Consume;
        MutatorMutex m_Mutex;
        MutatePriority m_Priority = MutatePriority::Default;
        rt::State<bool> m_InProgress{ false };
        std::shared_ptr<const char> m_Alive = std::make_shared<const char>(0);
    };
    Scrollable2DState& RememberScrollable2DState(kiln::Function<Offset(Offset)> consumeScrollDelta, rt::Key key = {});
    // ScrollExtensions.kt: move by the requested pixels and return the offset actually consumed.
    rt::Task<Offset> ScrollBy(Scrollable2DState& state, Offset delta);
    rt::Task<Offset> AnimateScrollBy(Scrollable2DState& state, Offset delta, anim::SpecPtr spec = anim::Spring());

    struct Scrollable2DOptions {
        bool enabled = true;
        std::shared_ptr<OverscrollEffect> overscroll;   // null: none
        bool reverseDirection = false;   // false: dragging moves the content with the finger
        FlingBehavior flingBehavior;     // null: spline decay along the release direction
        std::shared_ptr<MutableInteractionSource> interactionSource;
    };
    Modifier Scrollable2D(Modifier m, Scrollable2DState& state, Scrollable2DOptions options = {});

}
