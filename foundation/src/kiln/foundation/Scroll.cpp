#include "kiln/foundation/DragGesture.h"
#include "kiln/foundation/IndirectDrag.h"
#include "kiln/foundation/MutationJob.h"
#include <kiln/Function.h>
#include "kiln/foundation/Scroll.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/foundation/Focus.h"
#include "kiln/foundation/Overscroll.h"

#include "kiln/ui/BringIntoView.h"
#include "kiln/ui/Locals.h"
#include "kiln/ui/VelocityTracker.h"

#include <algorithm>
#include <stdexcept>
#include <cmath>
#include <deque>
#include <limits>

namespace kiln::foundation {

    ScrollableState::~ScrollableState() {
        m_Alive.reset();
        m_Mutex.Acquire(MutatePriority::PreventUserInput, {});
    }

    std::uint64_t ScrollableState::BeginScroll(kiln::Function<void()> stop, MutatePriority priority) {
        const auto token = m_Mutex.Acquire(priority, [this, stop = std::move(stop)] {
            if (m_Alive) OnScrollEnded();
            if (stop) stop();
        });
        if (token) m_InProgress.Set(true);
        return token;
    }

    void ScrollableState::EndScroll(std::uint64_t token) {
        if (!m_Mutex.IsHeld(token)) return;
        m_Mutex.Release(token);
        m_InProgress.Set(false);
        OnScrollEnded();
    }

    void ScrollableState::StopScroll(MutatePriority priority) {
        if (!m_Mutex.IsHeld()) return;
        const auto token = m_Mutex.Acquire(priority, {});
        if (!m_Mutex.IsHeld(token)) return;
        m_Mutex.Release(token);
        m_InProgress.Set(false);
    }

    rt::Task<> ScrollableState::Scroll(kiln::Function<rt::Task<>(const ScrollScope&)> block, MutatePriority priority) {
        return RunScroll(std::move(block), priority, AliveToken());
    }

    rt::Task<> ScrollableState::RunScroll(kiln::Function<rt::Task<>(const ScrollScope&)> block, MutatePriority priority,
                                          std::weak_ptr<const char> alive) {
        if (alive.expired()) co_return;
        co_await AwaitScrollDependencies();
        if (alive.expired()) co_return;
        ScrollSession session(*this, co_await detail::MutationJob{}, priority);
        if (!session.Current()) co_return;
        ScrollScope scope{ [this, alive, token = session.token](float px) {
            return !alive.expired() && IsCurrentScroll(token) ? ScrollBy(px) : 0.0f;
        } };
        co_await block(scope);
    }

    // --- ScrollState ------------------------------------------------------------------------

    float ScrollState::ConsumeScrollDelta(float delta) {
        // ScrollState.kt scrollableState: fractional remainders accumulate between calls.
        const float absolute = float(m_Value.Peek()) + delta + m_Accumulator;
        const float newValue = std::clamp(absolute, 0.0f, float(m_Max.Peek()));
        const bool changed = absolute != newValue;
        const float consumed = newValue - float(m_Value.Peek());
        const int consumedInt = RoundJava(consumed);
        m_Value.Set(m_Value.Peek() + consumedInt);
        m_Accumulator = consumed - float(consumedInt);
        UpdateCanScroll();
        return changed ? consumed : delta;
    }

    void ScrollState::UpdateCanScroll() {
        const bool forward = m_Value.Peek() < m_Max.Peek(), backward = m_Value.Peek() > 0;
        if (m_CanForward.Peek() != forward) m_CanForward.Set(forward);
        if (m_CanBackward.Peek() != backward) m_CanBackward.Set(backward);
    }

    void ScrollState::SetBounds(int maxValue, int viewport, int contentSize, bool reverseScrolling) {
        if (m_Viewport.Peek() != viewport) m_Viewport.Set(viewport);
        if (m_Content.Peek() != contentSize) m_Content.Set(contentSize);
        m_Reverse = reverseScrolling;
        m_Max.Set(std::max(0, maxValue));
        if (m_Value.Peek() > m_Max.Peek()) m_Value.Set(m_Max.Peek());
        UpdateCanScroll();
    }

    rt::Task<> ScrollState::AnimateScrollTo(int value, anim::SpecPtr spec) {
        co_await AnimateScrollBy(*this, float(value - m_Value.Peek()), std::move(spec));
    }

    rt::Task<float> AnimateScrollBy(ScrollableState& state, float value, anim::SpecPtr spec) {
        anim::Animatable a(0.0f);
        bool stopped = false;
        ScrollSession session(state, [&] { stopped = true; a.Stop(); });
        if (!session.Current()) co_return 0.0f;
        // ScrollExtensions.kt: previous counts what was consumed, so a frame also retries what the
        // last one could not take (content still growing); an edge does not end the animation.
        float previous = 0;
        co_await a.AnimateTo(anim::Vec{ value, 0, 0, 0 }, std::move(spec), {}, [&](const anim::Vec& v) {
            if (stopped) return;
            previous += state.ScrollBy(v[0] - previous);
        });
        co_return previous;
    }

    // --- ScrollingLogic (Scrollable.kt) -------------------------------------------------------

    class ScrollingLogic final : public NestedScrollConnection {
    public:
        ~ScrollingLogic() override {
            StopFling();
            EndDrag(directDrag);
            EndDrag(indirectDrag);
        }

        ScrollableState* state = nullptr;
        std::weak_ptr<const char> stateAlive;
        Orientation orientation = Orientation::Vertical;
        bool reverse = false;
        NestedScrollNode* node = nullptr;
        Density density;
        float friction = 0.015f;
        FlingBehavior flingBehavior;
        rt::Job semanticsScroll;   // ScrollBy from accessibility (an animated scroll)
        IntSize viewport;          // ContentInViewNode's measured size (page keys)
        std::shared_ptr<IndirectDragDetector> indirect;   // touch-navigation pad drags
        std::shared_ptr<const BringIntoViewSpec> bringIntoViewSpec = DefaultBringIntoViewSpec();
        std::shared_ptr<MutableInteractionSource> interactionSource;

        float Axis(Offset o) const { return orientation == Orientation::Vertical ? o.y : o.x; }
        Offset Single(float v) const { return orientation == Orientation::Vertical ? Offset{ 0, v } : Offset{ v, 0 }; }
        float PadSign() const {
            const bool rtl = node && node->Owner() && node->Owner()->GetLayoutDirection() == LayoutDirection::Rtl;
            return orientation == Orientation::Horizontal && rtl ? 1.0f : -1.0f;
        }
        float Reverse(float v) const { return reverse ? -v : v; }

        // performScroll: pre -> self -> post, all in pixel (drag) direction. Returns consumed.
        std::shared_ptr<OverscrollEffect> overscroll;

        bool CanStart(MutatePriority priority) const { return !stateAlive.expired() && state->CanStartScroll(priority); }
        bool Owns(std::uint64_t token) const { return !stateAlive.expired() && state->IsCurrentScroll(token); }

        // performScroll, through the overscroll effect when there is one.
        Offset Dispatch(Offset delta, NestedScrollSource src, std::uint64_t token) {
            if (!Owns(token)) return {};
            if (overscroll) return overscroll->ApplyToScroll(delta, src, [this, src, token](Offset d) { return DispatchNested(d, src, token); });
            return DispatchNested(delta, src, token);
        }

        Offset DispatchNested(Offset delta, NestedScrollSource src, std::uint64_t token) {
            if (!Owns(token)) return {};
            const Offset pre = node ? node->DispatchPreScroll(delta, src) : Offset{};
            if (!Owns(token)) return pre;
            const Offset left = delta - pre;
            const float selfConsumed = Reverse(state->ScrollBy(Reverse(Axis(left))));
            const Offset self = Single(selfConsumed);
            if (node) node->DispatchOnScrollChanged(self);
            const Offset post = node && Owns(token) ? node->DispatchPostScroll(self, left - self, src) : Offset{};
            return pre + self + post;
        }

        bool StartDrag(std::uint64_t& token) {
            if (!CanStart(MutatePriority::UserInput)) return false;
            token = state->BeginScroll({}, MutatePriority::UserInput);
            return token != 0;
        }
        bool EndDrag(std::uint64_t& token) {
            const auto active = std::exchange(token, 0);
            if (!Owns(active)) return false;
            state->EndScroll(active);
            return true;
        }
        std::uint64_t directDrag = 0, indirectDrag = 0;

        // A child's leftover reaches us: scroll it unless we are scrolling ourselves.
        Offset OnPostScroll(Offset, Offset available, NestedScrollSource) override {
            if (stateAlive.expired() || state->IsScrollInProgress()) return {};
            return Single(Reverse(state->ScrollBy(Reverse(Axis(available)))));
        }
        // A child's leftover fling: fling it here, in this node's own (cancellable) job.
        rt::Task<Offset> OnPostFling(Offset, Offset available) override {
            if (m_Flinging || !CanStart(MutatePriority::Default)) co_return Offset{};
            StartFling(available);
            co_return available;
        }

        void StopFling() { m_FlingJob.Cancel(); }

        void StartFling(Offset velocity) {
            if (!CanStart(MutatePriority::Default)) return;
            StopFling();
            m_FlingJob = rt::Launch(rt::Dispatcher::Main(), Fling(velocity));
        }

    private:
        rt::Task<> Fling(Offset velocity) {
            ScrollSession session(*state, co_await detail::MutationJob{});
            if (!session.Current()) co_return;
            m_Flinging = true;
            struct Reset { bool& flag; ~Reset() { flag = false; } } reset{ m_Flinging };
            // The stretch may take the velocity to relax (applyToFling's first half).
            const Offset relaxed = overscroll ? overscroll->ConsumePreFling(velocity) : Offset{};
            velocity = velocity - relaxed;
            const Offset pre = node ? co_await node->DispatchPreFling(velocity) : Offset{};
            const Offset available = velocity - pre;
            float remaining = Axis(available);
            if (flingBehavior) {
                // Custom (snapping) flings run even at zero velocity: a release settles.
                kiln::Function<float(float)> scrollBy = [this, token = session.token](float d) {
                    return Reverse(Axis(Dispatch(Single(Reverse(d)), NestedScrollSource::SideEffect, token)));
                };
                remaining = Reverse(co_await flingBehavior(std::move(scrollBy), Reverse(remaining)));
            } else if (std::abs(remaining) > 1) {   // DefaultFlingBehavior: below 1 px/s the spline gives NaNs
                anim::Animatable a(0.0f);
                float last = 0;
                // velocityLeft: the last frame's velocity (stopping the animation zeroes its own).
                float velocityLeft = remaining;
                auto decay = std::make_shared<anim::SplineDecay>(density.density, friction);
                co_await a.AnimateDecay(remaining, decay, [&](float value) {
                    const float delta = value - last;
                    last = value;
                    const float consumed = Axis(Dispatch(Single(delta), NestedScrollSource::SideEffect, session.token));
                    velocityLeft = a.Velocity()[0];
                    if (std::abs(delta - consumed) > 0.5f) a.Stop();   // hit an edge
                });
                remaining = velocityLeft;
            }
            Offset left = Single(remaining);
            if (node) left = left - co_await node->DispatchPostFling(available - Single(remaining), Single(remaining));
            // Whatever is left hits the edge (applyToFling's second half; also releases a pull).
            if (overscroll) overscroll->AbsorbPostFling(left);
        }

        bool m_Flinging = false;
        rt::Job m_FlingJob;
    };

    // --- ContentInViewNode (bring into view for scroll containers) ----------------------------

    namespace {
        constexpr float kMinScrollThreshold = 0.5f;

        struct ContentInViewParams {
            std::shared_ptr<ScrollingLogic> logic;
            bool operator==(const ContentInViewParams& o) const { return logic == o.logic; }
        };

        struct ContentInViewNode final : ModifierNode, LayoutModifier, ui::BringIntoViewResponder {
            ContentInViewParams params;
            IntSize viewport{ -1, -1 };
            std::vector<kiln::Function<std::optional<Rect>()>> requests;
            bool running = false, tracking = false;
            rt::Job job;

            explicit ContentInViewNode(ContentInViewParams p) : params(std::move(p)) {}
            void OnParamsChanged() { job.Cancel(); }
            void OnDetach() override { job.Cancel(); }
            LayoutModifier* AsLayout() override { return this; }
            ui::BringIntoViewResponder* AsBringIntoViewResponder() override { return this; }

            bool Vertical() const { return params.logic->orientation == Orientation::Vertical; }
            IntSize ViewportOrZero() const { return viewport.width < 0 ? IntSize{} : viewport; }
            float AxisOf(IntSize s) const { return float(Vertical() ? s.height : s.width); }

            float Relocation(const Rect& r, IntSize container, IntOffset adjust) const {
                const BringIntoViewSpec& spec = *params.logic->bringIntoViewSpec;
                return Vertical() ? spec.CalculateScrollDistance(r.top - float(adjust.y), r.bottom - r.top, float(container.height))
                                  : spec.CalculateScrollDistance(r.left - float(adjust.x), r.right - r.left, float(container.width));
            }
            bool MaxVisible(const Rect& r, IntSize container, IntOffset adjust = {}) const {
                return std::abs(Relocation(r, container, adjust)) <= kMinScrollThreshold;
            }

            Rect CalculateRectForParent(Rect r) override {
                const float d = Relocation(r, ViewportOrZero(), {});
                return Vertical() ? Rect{ r.left, r.top - d, r.right, r.bottom - d } : Rect{ r.left - d, r.top, r.right - d, r.bottom };
            }

            void BringChildIntoView(kiln::Function<std::optional<Rect>()> localRect) override {
                auto r = localRect();
                if (!r || MaxVisible(*r, ViewportOrZero())) return;
                requests.push_back(std::move(localRect));
                if (!running) Launch({});
            }

            // The focused descendant's bounds in ours (getFocusedRect).
            std::optional<Rect> FocusedRect() const {
                LayoutNode* self = Owner();
                if (!self || !self->GetOwner()) return std::nullopt;
                ui::FocusTargetNode* f = self->GetOwner()->ActiveFocus();
                LayoutNode* n = f ? f->Owner() : nullptr;
                if (!n || n == self) return std::nullopt;
                bool inside = false;
                for (LayoutNode* a = n->Parent(); a; a = a->Parent()) if (a == self) { inside = true; break; }
                if (!inside) return std::nullopt;
                const Rect b = self->LayoutModifierRectInRoot(this);
                const Rect r = n->BoundsInRoot();
                return Rect{ r.left - b.left, r.top - b.top, r.right - b.left, r.bottom - b.top };
            }

            // findBringIntoViewRequest: from the smallest, the largest that still fits.
            std::optional<Rect> FindRequest() const {
                std::vector<Rect> rects;
                for (const auto& q : requests) if (auto r = q()) rects.push_back(*r);
                std::sort(rects.begin(), rects.end(), [](const Rect& a, const Rect& b) {
                    return (a.right - a.left) * (a.bottom - a.top) < (b.right - b.left) * (b.bottom - b.top);
                });
                std::optional<Rect> chosen;
                const IntSize v = ViewportOrZero();
                for (const Rect& r : rects) {
                    const bool fits = Vertical() ? r.bottom - r.top <= float(v.height) : r.right - r.left <= float(v.width);
                    if (fits) chosen = r;
                    else return chosen ? chosen : r;
                }
                return chosen;
            }

            float ScrollDelta(IntOffset adjust) const {
                if (viewport.width < 0) return 0;
                std::optional<Rect> r = FindRequest();
                if (!r && tracking) r = FocusedRect();
                if (!r) return 0;
                const float d = Relocation(*r, viewport, adjust);
                return std::abs(d) <= kMinScrollThreshold ? 0.0f : d;
            }

            MeasureResult Measure(MeasureScope& s, Measurable& m, const Constraints& c) override {
                Placeable& p = m.Measure(c);
                OnRemeasured({ p.Width(), p.Height() });
                return s.Layout(p.Width(), p.Height(), [&p](PlacementScope& place) { place.Place(p, 0, 0); });
            }

            // The viewport shrank (an IME came up): keep a focused child that was visible in view.
            void OnRemeasured(IntSize size) {
                const IntSize previous = ViewportOrZero();
                viewport = size;
                params.logic->viewport = size;
                if (AxisOf(size) >= AxisOf(previous)) return;
                // Content anchored at the far edge (reverseDirection false) moves with the shrink.
                const IntOffset adjust = !params.logic->reverse
                    ? (Vertical() ? IntOffset{ 0, previous.height - size.height } : IntOffset{ previous.width - size.width, 0 })
                    : IntOffset{};
                if (auto f = FocusedRect(); f && !running && !tracking && MaxVisible(*f, previous) && !MaxVisible(*f, size, adjust)) {
                    tracking = true;
                    Launch(adjust);
                }
            }

            void Launch(IntOffset adjust) { job = rt::Launch(rt::Dispatcher::Main(), Animate(adjust)); }

            // UpdatableAnimationState.animateToZero with the default spring, retargeted after
            // every frame to what is still left to scroll.
            rt::Task<> Animate(IntOffset adjust) {
                if (!params.logic->CanStart(MutatePriority::Default)) { requests.clear(); tracking = false; co_return; }
                ScrollableState* state = params.logic->state;
                struct Reset {
                    ContentInViewNode* n;
                    ~Reset() { n->running = false; n->tracking = false; n->requests.clear(); }
                } reset{ this };
                running = true;
                ScrollSession session(*state, co_await detail::MutationJob{});
                if (!session.Current()) co_return;
                float value = ScrollDelta(adjust), velocity = 0;
                std::int64_t last = -1;
                const float sign = params.logic->reverse ? 1.0f : -1.0f;
                auto scroll = [&](float d) {
                    // Content coordinates to the state's: reverseDirection containers scroll forward.
                    const float consumed = state->ScrollBy(sign * d) * sign;
                    // Children must sit where the scroll put them before the next rect is read.
                    if (!state->LaysOutOnScroll() && Owner()) Owner()->ForceRemeasure();
                    return std::abs(consumed) + 0.01f >= std::abs(d);
                };
                auto afterFrame = [&] {
                    std::erase_if(requests, [&](const auto& q) { auto r = q(); return !r || MaxVisible(*r, ViewportOrZero()); });
                    if (tracking) if (auto f = FocusedRect(); f && MaxVisible(*f, ViewportOrZero())) tracking = false;
                    value = ScrollDelta({});
                };
                while (std::abs(value) >= 0.01f) {
                    const std::int64_t now = co_await rt::NextFrame();
                    if (!session.Current()) co_return;
                    if (last < 0) last = now;
                    const float scale = anim::DurationScale();
                    float next = 0;
                    if (scale > 0) {
                        const anim::SpringMotion mo = anim::SpringStep(1.0f, anim::spring::StiffnessMedium, value, velocity, 0,
                                                                       double(now - last) * 1e-9 / scale);
                        next = mo.value;
                        velocity = mo.velocity;
                    }
                    last = now;
                    const float d = value - next;
                    value = next;
                    if (!scroll(d)) co_return;   // not consumed: an edge
                    afterFrame();
                    if (scale == 0) break;
                }
                if (value != 0) {
                    co_await rt::NextFrame();
                    if (session.Current()) scroll(value);
                }
            }
        };
    }

    namespace {
        struct NestedParams { std::shared_ptr<ScrollingLogic> logic; bool operator==(const NestedParams& o) const { return logic == o.logic; } };
        struct NestedNode final : NestedScrollNode {
            NestedParams params;
            explicit NestedNode(NestedParams p) : params(std::move(p)) { Apply(); }
            void OnParamsChanged() {
                if (auto old = attached.lock(); old && old != params.logic) {
                    if (old->node == this) old->node = nullptr;
                    old->StopFling();
                    old->semanticsScroll.Cancel();
                }
                Apply();
            }
            void Apply() { attached = params.logic; connection = params.logic.get(); params.logic->node = this; }
            bool IsScrollableContainer() const override { return true; }
            void OnAttach() override { params.logic->node = this; }
            void OnDetach() override {
                if (params.logic->node == this) params.logic->node = nullptr;
                params.logic->StopFling();
                params.logic->semanticsScroll.Cancel();
            }
            std::weak_ptr<ScrollingLogic> attached;
        };

        // ScrollableNode's FocusTargetModifierNode(Focusability.Never): a focus group around the
        // content (focus searches inside it first; lazy layouts generate items beyond it).
        struct FocusGroupParams { bool operator==(const FocusGroupParams&) const = default; };
        struct ScrollFocusGroup final : ui::FocusTargetNode {
            FocusGroupParams params;
            explicit ScrollFocusGroup(FocusGroupParams) { focusability = ui::Focusability::Never; }
            void OnParamsChanged() {}
        };

        // --- MouseWheelScrollingLogic -----------------------------------------------------
        // Wheel deltas queue up; one coroutine animates them: a notch scrolls 6 dp at once and the
        // rest linearly at 1 dp/ms (at most 100 ms), new notches retarget the animation, and the
        // scroll ends 50 ms after the last one (isScrollInProgress meanwhile). Only a custom
        // fling behavior (snapping, pagers) runs afterwards. Times come from frames.
        constexpr float kWheelThresholdDp = 6;      // AnimationThreshold
        constexpr float kWheelSpeedDp = 1;          // AnimationSpeed, dp per ms
        constexpr int kWheelMaxDurationMs = 100;    // MaxAnimationDuration
        constexpr std::int64_t kWheelProgressTimeoutMs = 50;   // ScrollProgressTimeout
        bool Low(float v) { return std::abs(v) < 0.5f; }

        struct WheelDelta { float value; std::int64_t time; };
        struct WheelLogic {
            std::deque<WheelDelta> queue;
            ui::VelocityTracker1D velocity{ true };
            rt::Job job;
            bool running = false, scrolling = false;
            void Track(const WheelDelta& d) { velocity.AddDataPoint(d.time, d.value); }
            std::optional<WheelDelta> Sum() {
                if (queue.empty()) return std::nullopt;
                WheelDelta sum{ 0, 0 };
                for (const auto& d : queue) { sum.value += d.value; sum.time = std::max(sum.time, d.time); }
                queue.clear();
                return sum;
            }
        };

        rt::Task<> RunWheel(std::shared_ptr<ScrollingLogic> logic, std::shared_ptr<WheelLogic> w) {
            w->running = true;
            while (!w->queue.empty()) {
                const float density = logic->density.density;
                const float threshold = kWheelThresholdDp * density, speed = kWheelSpeedDp * density;
                WheelDelta first = w->queue.front();
                w->queue.pop_front();
                w->Track(first);
                float target = first.value;
                if (auto rest = w->Sum()) { w->Track(*rest); target += rest->value; }
                if (Low(target)) continue;
                float animValue = 0;
                bool stopped = false;
                std::uint64_t token = 0;
                auto dispatch = [&](float d) { return logic->Axis(logic->DispatchNested(logic->Single(d), NestedScrollSource::UserInput, token)); };
                // waitNextScrollDelta: the next notch within `timeout` ms starts over from it.
                auto waitNext = [&](std::int64_t timeout) -> rt::Task<bool> {
                    if (timeout < 0) co_return false;
                    const std::int64_t start = co_await rt::NextFrame();
                    for (;;) {
                        if (stopped) co_return false;
                        if (!w->queue.empty()) {
                            const WheelDelta next = w->queue.front();
                            w->queue.pop_front();
                            target = next.value;
                            animValue = 0;
                            w->Track(next);
                            co_return !Low(target);
                        }
                        const std::int64_t t = co_await rt::NextFrame();
                        if ((t - start) / 1'000'000 >= timeout) co_return false;
                    }
                };
                {
                    if (!logic->CanStart(MutatePriority::UserInput)) break;
                    ScrollSession session(*logic->state, [&] { stopped = true; w->scrolling = false; w->queue.clear(); }, MutatePriority::UserInput);
                    if (!session.Current()) break;
                    token = session.token;
                    w->scrolling = true;
                    bool required = true;
                    while (required && !stopped) {
                        required = false;
                        const float leftover = target - animValue;
                        if (std::abs(leftover) < threshold) {
                            dispatch(leftover);
                            required = co_await waitNext(kWheelProgressTimeoutMs);
                        } else {
                            // The animation starts next frame: apply the threshold now.
                            const float instant = (leftover > 0 ? 1.0f : -1.0f) * threshold;
                            dispatch(instant);
                            const float from = animValue + instant;
                            const int duration = std::min(int(std::lround(std::abs(target - from) / speed)), kWheelMaxDurationMs);
                            float last = from, value = from;
                            bool cancelled = false;
                            std::int64_t t0 = -1;
                            while (!cancelled && !stopped) {
                                const std::int64_t t = co_await rt::NextFrame();
                                if (stopped) break;
                                if (t0 < 0) t0 = t;
                                const float f = duration <= 0 ? 1.0f : std::min(1.0f, float(t - t0) / 1e6f / float(duration));
                                value = from + (target - from) * f;
                                const float delta = value - last;
                                if (!Low(delta)) {
                                    const float consumed = dispatch(delta);
                                    if (!Low(delta - consumed)) { cancelled = true; break; }   // an edge
                                    last += delta;
                                }
                                if (auto more = w->Sum()) {
                                    w->Track(*more);
                                    target += more->value;
                                    required = !Low(target - last);
                                    cancelled = true;
                                    break;
                                }
                                if (f >= 1.0f) break;
                            }
                            animValue = value;
                            if (!required && !stopped) required = co_await waitNext(kWheelProgressTimeoutMs - duration);
                        }
                    }
                    w->scrolling = false;
                }
                float v = w->velocity.CalculateVelocity(std::numeric_limits<float>::max());
                if (v == 0) {
                    // A single notch: the animation speed in the delta's direction.
                    const float pxPerMs = std::min(std::abs(target) / float(kWheelMaxDurationMs), speed);
                    v = (target > 0 ? 1.0f : target < 0 ? -1.0f : 0.0f) * pxPerMs * 1000.0f;
                }
                // shouldBeTriggeredByMouseWheel: the default decay never runs for a wheel.
                if (logic->flingBehavior && !stopped) logic->StartFling(logic->Single(v));
                if (stopped) w->velocity.Reset();
            }
            w->queue.clear();
            w->running = false;
        }

        rt::Task<> WheelGestures(PointerInputScope& s, std::shared_ptr<ScrollingLogic> logic) {
            auto w = std::make_shared<WheelLogic>();
            // The handler restarting or leaving cancels a wheel scroll in progress.
            struct Guard { std::shared_ptr<WheelLogic> w; ~Guard() { w->job.Cancel(); w->running = false; w->scrolling = false; } } guard{ w };
            // onScrollingEvent: queue the pixel delta (drag direction) if we can scroll that way.
            auto offer = [&s, logic, w](PointerEvent& e) {
                if (!logic->CanStart(MutatePriority::UserInput)) return false;
                const auto& cfg = s.Config();
                // AndroidConfig.calculateMouseWheelScroll: every change's scrollDelta summed, times
                // -factor (wheel up = finger moving down = towards the start).
                Offset d{};
                for (const auto& c : e.changes) d = d + c.scrollDelta;
                const float px = -(logic->orientation == Orientation::Vertical ? d.y * cfg.verticalScrollFactor : d.x * cfg.horizontalScrollFactor);
                const float directional = logic->Reverse(px);
                const bool can = directional < 0 ? logic->state->CanScrollBackward() : directional > 0 && logic->state->CanScrollForward();
                if (!can) return w->scrolling;
                w->queue.push_back({ px, e.changes[0].uptimeMillis });
                if (!w->running) w->job = rt::Launch(rt::Dispatcher::Main(), RunWheel(logic, w));
                return true;
            };
            auto isConsumed = [](const PointerEvent& e) {
                for (const auto& c : e.changes) if (c.IsConsumed()) return true;
                return false;
            };
            for (;;) {
                auto e = co_await s.AwaitPointerEvent(PointerEventPass::Initial);
                if (e->type != PointerEventType::Scroll || e->changes.empty() || isConsumed(*e)) continue;
                // Already scrolling from earlier notches: take it first (priority over children).
                if (w->scrolling) {
                    if (offer(*e)) for (auto& c : e->changes) c.Consume();
                    continue;
                }
                auto m = co_await s.AwaitPointerEvent(PointerEventPass::Main);
                if (m->type != PointerEventType::Scroll || isConsumed(*m) || w->scrolling) continue;
                if (offer(*m)) for (auto& c : m->changes) c.Consume();
            }
        }

        // --- TrackpadScrollingLogic --------------------------------------------------------
        // A two-finger swipe's pan offsets scroll directly (with overscroll) until PanEnd, then
        // fling with their velocity.
        struct PanDelta { float value; std::int64_t time; bool end; };
        struct PanLogic {
            std::deque<PanDelta> queue;
            ui::VelocityTracker1D velocity{ true };
            rt::Job job;
            bool running = false, scrolling = false;
            std::optional<PanDelta> Sum() {
                if (queue.empty()) return std::nullopt;
                PanDelta sum{ 0, 0, false };
                for (const auto& d : queue) { sum.value += d.value; sum.time = std::max(sum.time, d.time); sum.end = sum.end || d.end; }
                queue.clear();
                return sum;
            }
        };

        rt::Task<> RunPan(std::shared_ptr<ScrollingLogic> logic, std::shared_ptr<PanLogic> p) {
            p->running = true;
            while (!p->queue.empty()) {
                PanDelta d = *p->Sum();
                p->velocity.AddDataPoint(d.time, d.value);
                bool stopped = false;
                {
                    if (!logic->CanStart(MutatePriority::UserInput)) break;
                    ScrollSession session(*logic->state, [&] { stopped = true; p->scrolling = false; p->queue.clear(); }, MutatePriority::UserInput);
                    if (!session.Current()) break;
                    p->scrolling = true;
                    logic->Dispatch(logic->Single(d.value), NestedScrollSource::UserInput, session.token);
                    while (!d.end && !stopped) {
                        while (p->queue.empty() && !stopped) co_await rt::NextFrame();
                        if (stopped) break;
                        d = *p->Sum();
                        p->velocity.AddDataPoint(d.time, d.value);
                        logic->Dispatch(logic->Single(d.value), NestedScrollSource::UserInput, session.token);
                    }
                    p->scrolling = false;
                }
                const float v = p->velocity.CalculateVelocity(std::numeric_limits<float>::max());
                p->velocity.Reset();
                if (!stopped) logic->StartFling(logic->Single(v));
            }
            p->queue.clear();
            p->running = false;
        }

        rt::Task<> TrackpadGestures(PointerInputScope& s, std::shared_ptr<ScrollingLogic> logic) {
            auto p = std::make_shared<PanLogic>();
            struct Guard { std::shared_ptr<PanLogic> p; ~Guard() { p->job.Cancel(); p->running = false; p->scrolling = false; } } guard{ p };
            auto can = [logic](float px) {
                const float directional = logic->Reverse(px);
                return directional < 0 ? logic->state->CanScrollBackward() : directional > 0 && logic->state->CanScrollForward();
            };
            // onScrollingEvent: queue the (negated) pan offsets this container can take.
            auto offer = [logic, p, can](PointerEvent& e) {
                if (!logic->CanStart(MutatePriority::UserInput)) return false;
                if (e.changes.empty()) return p->scrolling;
                const PointerInputChange& c = e.changes[0];
                bool sent = false;
                if (e.type == PointerEventType::PanStart && c.panOffset.x == 0 && c.panOffset.y == 0 &&
                    std::all_of(c.historical.begin(), c.historical.end(), [](const HistoricalChange& h) { return h.panOffset.x == 0 && h.panOffset.y == 0; }))
                    return p->scrolling;   // nothing yet: a descendant may want it
                for (const auto& h : c.historical) {
                    const float d = -logic->Axis(h.panOffset);
                    if (can(d)) { p->queue.push_back({ d, h.uptimeMillis, false }); sent = true; }
                }
                const float d = -logic->Axis(c.panOffset);
                const bool end = e.type == PointerEventType::PanEnd;
                if (can(d) || end) { p->queue.push_back({ d, c.uptimeMillis, end }); sent = true; }
                if (sent && !p->running) p->job = rt::Launch(rt::Dispatcher::Main(), RunPan(logic, p));
                return sent || p->scrolling;
            };
            auto isPan = [](const PointerEvent& e) {
                return e.type == PointerEventType::PanStart || e.type == PointerEventType::PanMove || e.type == PointerEventType::PanEnd;
            };
            auto isConsumed = [](const PointerEvent& e) {
                for (const auto& c : e.changes) if (c.IsConsumed()) return true;
                return false;
            };
            for (;;) {
                auto e = co_await s.AwaitPointerEvent(PointerEventPass::Initial);
                if (!isPan(*e) || isConsumed(*e)) continue;
                if (p->scrolling) {
                    if (offer(*e)) for (auto& c : e->changes) c.Consume();
                    continue;
                }
                auto m = co_await s.AwaitPointerEvent(PointerEventPass::Main);
                if (!isPan(*m) || isConsumed(*m) || p->scrolling) continue;
                if (offer(*m)) for (auto& c : m->changes) c.Consume();
            }
        }

        struct ScrollLayoutParams { ScrollState* state; bool vertical; bool reverse; bool operator==(const ScrollLayoutParams&) const = default; };
        struct ScrollLayoutNode final : ModifierNode, LayoutModifier {
            ScrollLayoutParams params;
            explicit ScrollLayoutNode(ScrollLayoutParams p) : params(p) {}
            int lastValue = -1;   // scrolling changes bounds below: tell accessibility
            void OnParamsChanged() { InvalidateMeasure(); }
            LayoutModifier* AsLayout() override { return this; }
            MeasureResult Measure(MeasureScope& s, Measurable& m, const Constraints& c) override {
                // An unbounded scroll axis is a programming error.
                CheckScrollableContainerConstraints(c, params.vertical ? Orientation::Vertical : Orientation::Horizontal);
                Constraints child = c;
                // The minimums pass through: content that fits fills the viewport (ScrollNode).
                if (params.vertical) child.maxHeight = Constraints::Infinity;
                else child.maxWidth = Constraints::Infinity;
                Placeable& p = m.Measure(child);
                const int w = std::min(p.Width(), c.maxWidth), h = std::min(p.Height(), c.maxHeight);
                const int scrollHeight = p.Height() - h, scrollWidth = p.Width() - w;
                const int side = params.vertical ? h : w;
                params.state->SetBounds(params.vertical ? scrollHeight : scrollWidth, side, params.vertical ? p.Height() : p.Width(), params.reverse);
                ScrollState* state = params.state;
                const bool vertical = params.vertical, reverse = params.reverse;
                return s.Layout(w, h, [this, &p, state, vertical, reverse, scrollHeight, scrollWidth](PlacementScope& place) {
                    // Reading the value here subscribes placement only: scrolling re-places, it
                    // does not re-measure.
                    const int value = std::clamp(state->Value(), 0, vertical ? scrollHeight : scrollWidth);
                    if (value != lastValue) { lastValue = value; InvalidateSemantics(true); }
                    const int abs = reverse ? value - (vertical ? scrollHeight : scrollWidth) : -value;
                    // The scroll offset is motion, not structure (withMotionFrameOfReferencePlacement).
                    place.WithMotionFrameOfReferencePlacement([&] {
                        if (vertical) place.PlaceRelative(p, 0, abs);
                        else place.PlaceRelative(p, abs, 0);
                    });
                });
            }
            // The content's intrinsics with the scroll axis unbounded (ScrollNode).
            int MinIntrinsicWidth(MeasureScope&, Measurable& m, int height) override { return m.MinIntrinsicWidth(params.vertical ? Constraints::Infinity : height); }
            int MaxIntrinsicWidth(MeasureScope&, Measurable& m, int height) override { return m.MaxIntrinsicWidth(params.vertical ? Constraints::Infinity : height); }
            int MinIntrinsicHeight(MeasureScope&, Measurable& m, int width) override { return m.MinIntrinsicHeight(params.vertical ? width : Constraints::Infinity); }
            int MaxIntrinsicHeight(MeasureScope&, Measurable& m, int width) override { return m.MaxIntrinsicHeight(params.vertical ? width : Constraints::Infinity); }
        };
    }

    namespace {
        rt::Task<> SemanticsScrollBy(ScrollableState* state, float amount) { co_await AnimateScrollBy(*state, amount); }

        // ScrollByOffset: what scroll capture drives. During a capture animations are off
        // (DisableAnimationMotionDurationScale) and nested scrolling is skipped, so the delta
        // goes to this state at once; otherwise it animates like ScrollBy.
        rt::Task<Offset> SemanticsScrollByOffset(std::shared_ptr<ScrollingLogic> logic, std::weak_ptr<const char> alive, Offset offset,
                                                 bool inCapture) {
            const float amount = logic->Axis(offset);
            if (amount == 0 || alive.expired() || !logic->state) co_return Offset{};
            if (inCapture) co_return logic->Single(logic->state->ScrollBy(amount));
            const float consumed = co_await AnimateScrollBy(*logic->state, amount);
            co_return logic->Single(consumed);
        }
    }

    Modifier Scrollable(Modifier m, ScrollableState& state, Orientation o, ScrollableOptions opt) {
        std::shared_ptr<ScrollingLogic> logic = std::make_shared<ScrollingLogic>();
        if (auto* c = rt::Composition::Current())
            logic = c->Remember<std::shared_ptr<ScrollingLogic>>([&] { return logic; }, rt::Keys(reinterpret_cast<std::uintptr_t>(&state)),
                                                                 rt::Key(std::int64_t(reinterpret_cast<std::uintptr_t>(&state))));   // by the state: not by order
        logic->state = &state;
        logic->stateAlive = state.AliveToken();
        logic->orientation = o;
        logic->reverse = opt.reverseDirection;
        logic->overscroll = opt.overscroll;
        logic->flingBehavior = opt.flingBehavior;
        logic->bringIntoViewSpec = opt.bringIntoViewSpec ? opt.bringIntoViewSpec : CurrentBringIntoViewSpec();
        logic->interactionSource = opt.interactionSource;
        m = m.With<NestedNode>(NestedParams{ logic });
        m = m.With<ScrollFocusGroup>(FocusGroupParams{});
        m = m.With<ContentInViewNode>(ContentInViewParams{ logic });
        if (!opt.enabled) return m;
        // PageUp / PageDown (ScrollableNode.onKeyEvent): a viewport at once, unless Ctrl is held.
        m = OnKeyEvent(std::move(m), [logic](const ui::KeyEvent& e) {
            if ((e.keyCode != ui::keys::PageUp && e.keyCode != ui::keys::PageDown) || e.type != ui::KeyEventType::KeyDown || e.Ctrl())
                return false;
            const IntSize v = logic->viewport;
            const float size = float(logic->orientation == Orientation::Vertical ? v.height : v.width);
            const float amount = e.keyCode == ui::keys::PageUp ? size : -size;   // in drag direction
            if (!logic->CanStart(MutatePriority::UserInput)) return false;
            ScrollSession session(*logic->state, {}, MutatePriority::UserInput);
            if (!session.Current()) return false;
            logic->Dispatch(logic->Single(amount), NestedScrollSource::UserInput, session.token);
            return true;
        });
        // SemanticsActions.ScrollBy (semanticsScrollBy): an animated scroll along our axis.
        m = Semantics(std::move(m), [logic, o](SemanticsConfiguration& c) {
            c.scrollByOffset = [logic](Offset offset) {
                ui::Owner* owner = logic->node && logic->node->Owner() ? logic->node->Owner()->GetOwner() : nullptr;
                return SemanticsScrollByOffset(logic, logic->stateAlive, offset, owner && owner->ScrollCaptureInProgress());
            };
            c.scrollBy = [logic, o](float x, float y) {
                const float amount = o == Orientation::Vertical ? y : x;
                if (amount == 0 || !logic->state) return false;
                logic->semanticsScroll = rt::Launch(rt::Dispatcher::Main(), SemanticsScrollBy(logic->state, amount));
                return true;
            };
        });
        // Pad drags scroll the way the finger moves: Scrollable's usual inversion, and the one
        // reverseDirection adds for horizontal scrolling in RTL, are undone.
        if (!logic->indirect) {
            logic->indirect = std::make_shared<IndirectDragDetector>();
            std::weak_ptr<ScrollingLogic> w = logic;
            auto& cb = logic->indirect->callbacks;
            cb.canStart = [w] { auto l = w.lock(); return l && l->CanStart(MutatePriority::UserInput); };
            cb.ownsDrag = [w] { auto l = w.lock(); return l && l->Owns(l->indirectDrag); };
            cb.startDragImmediately = [w] { auto l = w.lock(); return l && !l->stateAlive.expired() && l->state->IsScrollInProgress(); };
            cb.onStart = [w](Offset) { if (auto l = w.lock()) l->StartDrag(l->indirectDrag); };
            cb.onDelta = [w](Offset d) {
                if (auto l = w.lock()) l->Dispatch(l->Single(l->PadSign() * l->Axis(d)), NestedScrollSource::UserInput, l->indirectDrag);
            };
            cb.onStop = [w](Offset v) {
                if (auto l = w.lock(); l && l->EndDrag(l->indirectDrag)) l->StartFling(l->Single(l->PadSign() * l->Axis(v)));
            };
            cb.onCancel = [w] { if (auto l = w.lock()) l->EndDrag(l->indirectDrag); };
        }
        logic->indirect->orientation = o;
        m = IndirectDrag(std::move(m), logic->indirect);
        detail::DragGestureCallbacks drag;
        drag.allowMouse = false;
        drag.canStart = [logic] { return logic->CanStart(MutatePriority::UserInput); };
        drag.ownsDrag = [logic] { return logic->Owns(logic->directDrag); };
        drag.startImmediately = [logic] {
            return logic->state->IsScrollInProgress() || (logic->overscroll && logic->overscroll->IsInProgress());
        };
        drag.onStart = [logic](Offset, Density density, const ViewConfiguration& config) {
            logic->density = density;
            logic->friction = config.scrollFriction;
            logic->StartDrag(logic->directDrag);
        };
        drag.onDelta = [logic](Offset d) {
            logic->Dispatch(logic->Single(logic->Axis(d)), NestedScrollSource::UserInput, logic->directDrag);
        };
        drag.onStop = [logic](Offset v) {
            if (logic->EndDrag(logic->directDrag)) logic->StartFling(logic->Single(logic->Axis(v)));
        };
        drag.onReset = [logic] { logic->EndDrag(logic->directDrag); };
        m = detail::DragGesture(std::move(m), rt::Keys(reinterpret_cast<std::uintptr_t>(&state), opt.reverseDirection),
                                o, true, opt.interactionSource, std::move(drag));
        m = PointerInput(std::move(m), rt::Keys(reinterpret_cast<std::uintptr_t>(&state), int(o), 1), [logic](PointerInputScope& s) {
            logic->density = s.GetDensity();
            return WheelGestures(s, logic);
        });
        m = PointerInput(std::move(m), rt::Keys(reinterpret_cast<std::uintptr_t>(&state), int(o), 2), [logic](PointerInputScope& s) {
            return TrackpadGestures(s, logic);
        });
        return m;
    }

    namespace {
        Modifier ScrollModifier(Modifier m, ScrollState& state, bool vertical, bool enabled, bool reverseScrolling,
                                OverscrollParam overscroll, FlingBehavior flingBehavior) {
            // ScrollableDefaults.reverseDirection: dragging moves content with the finger, so the
            // drag delta is reversed unless reverseScrolling (RTL flips horizontal again; TODO when
            // the scrollable reads the layout direction).
            ScrollableOptions opt;
            opt.enabled = enabled;
            opt.flingBehavior = std::move(flingBehavior);
            opt.reverseDirection = !reverseScrolling;
            // ScrollableDefaults.reverseDirection: RTL flips horizontal scrolling again.
            if (!vertical && rt::Composition::Current() &&
                rt::Composition::Here().Read(ui::LocalLayoutDirection) == LayoutDirection::Rtl)
                opt.reverseDirection = !opt.reverseDirection;
            // rememberOverscrollEffect(): Android's default is the stretch.
            opt.overscroll = overscroll ? *overscroll : RememberOverscrollEffect();
            m = ClipToBounds(std::move(m));
            // Vertical/HorizontalScrollAxisRange (ScrollingContainer semantics).
            ScrollState* st = &state;
            m = Semantics(std::move(m), [st, vertical, reverseScrolling](SemanticsConfiguration& c) {
                c.isTraversalGroup = true;
                ui::ScrollAxisRange range{ [st] { return float(st->Value()); }, [st] { return float(st->MaxValue()); }, reverseScrolling };
                if (vertical) c.verticalScrollAxisRange = range; else c.horizontalScrollAxisRange = range;
            });
            m = Overscroll(std::move(m), opt.overscroll);
            m = Scrollable(std::move(m), state, vertical ? Orientation::Vertical : Orientation::Horizontal, opt);
            return m.With<ScrollLayoutNode>(ScrollLayoutParams{ &state, vertical, reverseScrolling });
        }
    }

    void CheckScrollableContainerConstraints(const Constraints& c, Orientation orientation) {
        const bool vertical = orientation == Orientation::Vertical;
        if ((vertical ? c.maxHeight : c.maxWidth) != Constraints::Infinity) return;
        throw std::logic_error(std::string(vertical ? "Vertically" : "Horizontally") + " scrollable component was measured with an infinity maximum " +
                               (vertical ? "height" : "width") + " constraints, which is disallowed. One of the common reasons is nesting layouts like " +
                               (vertical ? "LazyColumn and Column(Modifier.verticalScroll())" : "LazyRow and Row(Modifier.horizontalScroll())") +
                               ". Remove the source of infinite constraints in the hierarchy above the scrolling container.");
    }

    namespace {
        // HorizontalScrollableClipShape / VerticalScrollableClipShape.
        class ScrollableClipShape final : public gfx::Shape {
        public:
            explicit ScrollableClipShape(bool vertical) : m_Vertical(vertical) {}
            gfx::Outline CreateOutline(Size size, LayoutDirection, const Density& d) const override {
                const float inflate = float(d.RoundToPx(Dp(30)));
                return { m_Vertical ? Rect{ -inflate, 0, size.width + inflate, size.height } : Rect{ 0, -inflate, size.width, size.height + inflate } };
            }
            bool Equals(const gfx::Shape& o) const override {
                auto* other = dynamic_cast<const ScrollableClipShape*>(&o);
                return other && other->m_Vertical == m_Vertical;
            }

        private:
            bool m_Vertical;
        };
    }

    Modifier ClipScrollableContainer(Modifier m, Orientation orientation) {
        static const auto vertical = std::make_shared<const ScrollableClipShape>(true), horizontal = std::make_shared<const ScrollableClipShape>(false);
        return Clip(std::move(m), orientation == Orientation::Vertical ? vertical : horizontal);
    }

    Modifier ScrollableArea(Modifier m, ScrollableState& state, Orientation orientation, ScrollableAreaOptions o) {
        ScrollableOptions opt;
        opt.enabled = o.enabled;
        opt.flingBehavior = std::move(o.flingBehavior);
        opt.interactionSource = std::move(o.interactionSource);
        opt.bringIntoViewSpec = std::move(o.bringIntoViewSpec);
        // ScrollableDefaults.reverseDirection.
        opt.reverseDirection = !o.reverseScrolling;
        if (orientation == Orientation::Horizontal && rt::Composition::Current() &&
            rt::Composition::Here().Read(ui::LocalLayoutDirection) == LayoutDirection::Rtl)
            opt.reverseDirection = !opt.reverseDirection;
        opt.overscroll = o.overscroll ? *o.overscroll : RememberOverscrollEffect();
        m = ClipScrollableContainer(std::move(m), orientation);
        m = Overscroll(std::move(m), opt.overscroll);
        return Scrollable(std::move(m), state, orientation, opt);
    }

    Modifier VerticalScroll(Modifier m, ScrollState& s, bool enabled, bool reverse, OverscrollParam o, FlingBehavior f) {
        return ScrollModifier(std::move(m), s, true, enabled, reverse, std::move(o), std::move(f));
    }
    Modifier HorizontalScroll(Modifier m, ScrollState& s, bool enabled, bool reverse, OverscrollParam o, FlingBehavior f) {
        return ScrollModifier(std::move(m), s, false, enabled, reverse, std::move(o), std::move(f));
    }

}
