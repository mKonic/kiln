#pragma once

#include <limits>
#include <memory>
#include <kiln/Function.h>

// Scrolling (spec 05 §Scrollable, §Scroll): ScrollableState, the Scrollable modifier (drag ->
// nested pre-scroll -> self -> nested post-scroll; fling with the platform spline; a press
// catches a running fling; mouse wheel), and verticalScroll/horizontalScroll.

#include "kiln/animation/Animatable.h"
#include "kiln/foundation/BringIntoView.h"
#include "kiln/foundation/Gestures.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/MutatorMutex.h"
#include "kiln/ui/NestedScroll.h"

namespace kiln::foundation {

    // ScrollIndicatorState: what a scroll indicator (a scrollbar) draws, in pixels along the
    // scroll axis. Lazy layouts estimate them from the visible items. Each is INT_MAX while
    // unknown; reading them subscribes.
    class ScrollIndicatorState {
    public:
        virtual ~ScrollIndicatorState() = default;
        // From the visual start (top; left, or right in RTL), whatever reverseLayout/reverseScrolling.
        virtual int ScrollOffset() const = 0;
        virtual int ContentSize() const = 0;
        virtual int ViewportSize() const = 0;
    };

    struct ScrollScope {
        kiln::Function<float(float)> scrollBy;
        float ScrollBy(float pixels) const { return scrollBy(pixels); }
    };

    class ScrollableState {
    public:
        virtual ~ScrollableState();
        // Consumes up to `delta` in scroll direction, returns what was consumed.
        // (dispatchRawDelta: a raw delta, outside any scroll, does not count as a scroll action.)
        virtual float ConsumeScrollDelta(float delta) = 0;
        // ScrollScope.scrollBy: what scrolls (gestures, flings, animated and programmatic
        // scrolls) go through; it notes the direction for LastScrolledForward / Backward.
        float ScrollBy(float pixels) {
            if (pixels != pixels) return 0;
            const float consumed = ConsumeScrollDelta(pixels);
            if (!m_OwnScrollDirection) SetLastScrolled(consumed > 0, consumed < 0);
            return consumed;
        }
        // lastScrolledForward / lastScrolledBackward: the direction of the running or last
        // scroll action (observable).
        bool LastScrolledForward() const { return m_LastForward.Get(); }
        bool LastScrolledBackward() const { return m_LastBackward.Get(); }
        virtual bool CanScrollForward() const { return true; }
        virtual bool CanScrollBackward() const { return true; }
        bool IsScrollInProgress() const { return m_InProgress.Get(); }
        // True when ConsumeScrollDelta lays the content out itself (lazy layouts remeasure now);
        // otherwise placement catches up at the next layout pass.
        virtual bool LaysOutOnScroll() const { return false; }
        // For a scroll indicator; null where the state has none.
        virtual const ScrollIndicatorState* ScrollIndicator() const { return nullptr; }

        // Awaited before a scroll starts (lazy layouts: their first layout, as
        // awaitScrollDependencies / AwaitFirstLayoutModifier).
        virtual rt::Task<> AwaitScrollDependencies() { co_return; }
        // scroll(priority) { scrollBy(...) }: equal or higher priority interrupts; lower priority does not start.
        rt::Task<> Scroll(kiln::Function<rt::Task<>(const ScrollScope&)> block, MutatePriority priority = MutatePriority::Default);
        void StopScroll() { StopScroll(MutatePriority::Default); }
        void StopScroll(MutatePriority priority);

        // Internal ownership shared by the modifier and scroll state implementations.
        bool CanStartScroll(MutatePriority priority) const { return m_Mutex.CanAcquire(priority); }
        std::uint64_t BeginScroll(kiln::Function<void()> stop) { return BeginScroll(std::move(stop), MutatePriority::Default); }
        std::uint64_t BeginScroll(kiln::Function<void()> stop, MutatePriority priority);
        bool IsCurrentScroll(std::uint64_t token) const { return m_Mutex.IsHeld(token); }
        std::weak_ptr<const char> AliveToken() const { return m_Alive; }
        void EndScroll(std::uint64_t token);

    protected:
        friend class ScrollingLogic;
        // After a scroll { } block ends (finished or stopped).
        virtual void OnScrollEnded() {}
        rt::State<bool> m_InProgress{ false };
        rt::State<bool> m_LastForward{ false }, m_LastBackward{ false };
        // A state that notes the direction where it applies deltas (PagerState.performScroll).
        bool m_OwnScrollDirection = false;
        void SetLastScrolled(bool forward, bool backward) {
            if (m_LastForward.Peek() != forward) m_LastForward.Set(forward);
            if (m_LastBackward.Peek() != backward) m_LastBackward.Set(backward);
        }
    private:
        rt::Task<> RunScroll(kiln::Function<rt::Task<>(const ScrollScope&)> block, MutatePriority priority, std::weak_ptr<const char> alive);
        MutatorMutex m_Mutex;
        std::shared_ptr<const char> m_Alive = std::make_shared<const char>(0);
    };

    // Ends a BeginScroll when the coroutine frame holding it goes away (cancelled jobs included),
    // so the stop callback never outlives what it captures.
    struct ScrollSession {
        ScrollableState& state;
        std::weak_ptr<const char> alive;
        std::uint64_t token;
        ScrollSession(ScrollableState& s, kiln::Function<void()> stop, MutatePriority priority = MutatePriority::Default)
            : state(s), alive(s.AliveToken()), token(s.BeginScroll(std::move(stop), priority)) {}
        ~ScrollSession() { if (!alive.expired()) state.EndScroll(token); }
        bool Current() const { return !alive.expired() && state.IsCurrentScroll(token); }
        ScrollSession(const ScrollSession&) = delete;
        ScrollSession& operator=(const ScrollSession&) = delete;
    };

    // animateScrollBy: animates `value` px of scrolling; returns what was consumed.
    rt::Task<float> AnimateScrollBy(ScrollableState& state, float value, anim::SpecPtr spec = anim::Spring());

    // ScrollState for verticalScroll/horizontalScroll (ScrollState.kt).
    class ScrollState final : public ScrollableState {
    public:
        explicit ScrollState(int initial = 0) : m_Value(initial), m_CanBackward(initial > 0) {}
        int Value() const { return m_Value.Get(); }
        int MaxValue() const { return m_Max.Get(); }
        // Reading these subscribes (the last layout sets them).
        int ViewportSize() const { return m_Viewport.Get(); }
        int ContentSize() const { return m_Content.Get(); }
        float ConsumeScrollDelta(float delta) override;
        // Observable, and only change when the answer does (computedStateOf): a reader is not
        // invalidated by every scrolled pixel.
        bool CanScrollForward() const override { return m_CanForward.Get(); }
        bool CanScrollBackward() const override { return m_CanBackward.Get(); }
        // Returns the pixels it scrolled.
        float ScrollTo(int value) {
            ScrollSession session(*this, {});
            return session.Current() ? ScrollBy(float(value - m_Value.Peek())) : 0.0f;
        }
        rt::Task<> AnimateScrollTo(int value, anim::SpecPtr spec = anim::Spring());

        const ScrollIndicatorState* ScrollIndicator() const override { return &m_Indicator; }

        // Set by the scroll layout.
        void SetBounds(int maxValue, int viewport, int contentSize, bool reverseScrolling);

    private:
        struct Indicator final : ScrollIndicatorState {
            const ScrollState* s;
            explicit Indicator(const ScrollState* state) : s(state) {}
            int ScrollOffset() const override { return s->m_Reverse ? s->MaxValue() - s->Value() : s->Value(); }
            int ContentSize() const override { return s->ContentSize(); }
            int ViewportSize() const override { return s->ViewportSize(); }
        };
        rt::State<int> m_Value;
        rt::State<int> m_Max{ std::numeric_limits<int>::max() };
        rt::State<bool> m_CanForward{ true }, m_CanBackward{ false };
        void UpdateCanScroll();
        rt::State<int> m_Viewport{ 0 }, m_Content{ 0 };
        bool m_Reverse = false;
        Indicator m_Indicator{ this };
        float m_Accumulator = 0;
    };

    class OverscrollEffect;
    // FlingBehavior.performFling: `scrollBy` takes and returns scroll-direction pixels (through
    // nested scroll); velocity is in the scroll direction; returns the velocity left over.
    // Implement it with a free coroutine function (captures of a coroutine lambda dangle).
    using FlingBehavior = kiln::Function<rt::Task<float>(kiln::Function<float(float)> scrollBy, float velocity)>;
    // TargetedFlingBehavior: a fling that knows where it is going and reports the distance left
    // (onRemainingDistanceUpdated) as it moves. AsFlingBehavior drops the reports.
    using TargetedFlingBehavior =
        kiln::Function<rt::Task<float>(kiln::Function<float(float)> scrollBy, float velocity, kiln::Function<void(float remaining)> onRemainingDistanceUpdated)>;
    inline FlingBehavior AsFlingBehavior(TargetedFlingBehavior f) {
        return [f = std::move(f)](kiln::Function<float(float)> scrollBy, float velocity) { return f(std::move(scrollBy), velocity, [](float) {}); };
    }

    struct ScrollableOptions {
        bool enabled = true;
        bool reverseDirection = false;   // already resolved (ScrollableDefaults.reverseDirection)
        std::shared_ptr<OverscrollEffect> overscroll;   // null: no overscroll
        FlingBehavior flingBehavior;                     // null: the platform spline decay
        std::shared_ptr<const BringIntoViewSpec> bringIntoViewSpec;   // null: LocalBringIntoViewSpec
        std::shared_ptr<MutableInteractionSource> interactionSource;  // gets drag interactions
    };
    Modifier Scrollable(Modifier m, ScrollableState& state, Orientation orientation, ScrollableOptions options = {});

    // scrollableArea: a scrolling container's input and visuals around content that lays itself
    // out from the state (clipScrollableContainer, the overscroll effect, scrollable with the
    // direction verticalScroll / horizontalScroll use: content follows the finger, mirrored in
    // RTL for horizontal areas, reversed by reverseScrolling).
    struct ScrollableAreaOptions {
        bool enabled = true;
        bool reverseScrolling = false;
        std::optional<std::shared_ptr<OverscrollEffect>> overscroll;   // OverscrollParam: unset uses rememberOverscrollEffect(); null: none
        FlingBehavior flingBehavior;
        std::shared_ptr<MutableInteractionSource> interactionSource;
        std::shared_ptr<const BringIntoViewSpec> bringIntoViewSpec;
    };
    Modifier ScrollableArea(Modifier m, ScrollableState& state, Orientation orientation, ScrollableAreaOptions options = {});

    // checkScrollableContainerConstraints: throws when a container scrolling along
    // `orientation` is measured with an unbounded maximum on that axis (a LazyColumn inside a
    // verticalScroll Column, wrapContentSize(unbounded = true), ...).
    void CheckScrollableContainerConstraints(const Constraints& c, Orientation orientation);
    // clipScrollableContainer: clips to the bounds along the scroll axis only; across it the
    // clip leaves room for the content's shadows (30 dp, MaxSupportedElevation).
    Modifier ClipScrollableContainer(Modifier m, Orientation orientation);

    // nestedScroll(connection): `connection` sees the scrolls and flings of scrollables inside
    // (before them: pre, after them: post) and may consume part of each.
    Modifier NestedScroll(Modifier m, std::shared_ptr<NestedScrollConnection> connection);
    // NestedScrollDispatcher: sends a scroll that is not a scrollable's (a custom gesture) to
    // the nested-scroll ancestors of the node it is attached to; it answers zero while detached.
    class NestedScrollDispatcher {
    public:
        Offset DispatchPreScroll(Offset available, ui::NestedScrollSource source) const;
        Offset DispatchPostScroll(Offset consumed, Offset available, ui::NestedScrollSource source) const;
        rt::Task<Offset> DispatchPreFling(Offset available) const;
        rt::Task<Offset> DispatchPostFling(Offset consumed, Offset available) const;
        ui::NestedScrollNode* node = nullptr;   // internal: set while attached
    };
    // nestedScroll(connection, dispatcher)
    Modifier NestedScroll(Modifier m, std::shared_ptr<NestedScrollConnection> connection, std::shared_ptr<NestedScrollDispatcher> dispatcher);

    // rememberNestedScrollInteropConnection(): passes nested scroll on to the host view's
    // nested-scrolling parents (a CoordinatorLayout's app bar), in View pixels and signs. Use
    // it with NestedScroll around a scrollable. Without a host parent it consumes nothing.
    std::shared_ptr<NestedScrollConnection> RememberNestedScrollInteropConnection(rt::Key key = {});

    // verticalScroll / horizontalScroll: clip, scrollable, and a layout that measures the content
    // unbounded on the scroll axis and offsets it by the scroll value. A null flingBehavior is
    // the platform default.
    Modifier VerticalScroll(Modifier m, ScrollState& state, bool enabled = true, bool reverseScrolling = false,
                            std::optional<std::shared_ptr<OverscrollEffect>> overscrollEffect = std::nullopt,
                            FlingBehavior flingBehavior = {});
    Modifier HorizontalScroll(Modifier m, ScrollState& state, bool enabled = true, bool reverseScrolling = false,
                              std::optional<std::shared_ptr<OverscrollEffect>> overscrollEffect = std::nullopt,
                              FlingBehavior flingBehavior = {});

    // rememberScrollState: the scroll position survives re-creation (ScrollState.Saver).
    ScrollState& RememberScrollState(int initial = 0, rt::Key key = {});

}
