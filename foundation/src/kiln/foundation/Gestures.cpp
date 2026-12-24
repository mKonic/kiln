#include "kiln/foundation/Gestures.h"
#include <kiln/Function.h>
#include "kiln/ui/Locals.h"

#include "kiln/runtime/Task.h"
#include "kiln/foundation/Focus.h"
#include "kiln/foundation/Semantics.h"

#include <cmath>
#include <map>

namespace kiln::foundation {

    namespace {

        struct PointerParams {
            rt::Keys keys;
            std::shared_ptr<PointerInputHandler> handler;
            std::optional<DpTouchBoundsExpansion> expansion;
            std::shared_ptr<void> newest = {};
            // Equal keys keep the running coroutine; the handler object is refreshed regardless.
            bool operator==(const PointerParams& o) const { return keys == o.keys && handler == o.handler && expansion == o.expansion; }
        };

        class PointerInputNode final : public SuspendingPointerInputModifierNode {
        public:
            PointerParams params;
            explicit PointerInputNode(PointerParams p) : SuspendingPointerInputModifierNode(*p.handler), params(std::move(p)) { m_StartedKeys = params.keys; m_Newest = params.newest; }
            void OnParamsChanged() {
                SetHandlerKeepingRun(*params.handler);
                if (!(params.keys == m_StartedKeys)) {
                    m_StartedKeys = params.keys;
                    ResetPointerInputHandler();
                }
                m_Newest = params.newest;   // after the reset: what stops there still ends with its own
            }
            std::optional<std::array<float, 4>> TouchBoundsExpansion(const Density& d, LayoutDirection dir) const override {
                if (!params.expansion) return std::nullopt;
                return params.expansion->Resolve(d, dir);
            }
        private:
            rt::Keys m_StartedKeys;
        };
    }

    SuspendingPointerInputModifierNode::SuspendingPointerInputModifierNode(PointerInputHandler handler) : m_Handler(std::move(handler)) {}

    void SuspendingPointerInputModifierNode::SetPointerInputEventHandler(PointerInputHandler handler) {
        m_Handler = std::move(handler);
        ResetPointerInputHandler();
    }

    void SuspendingPointerInputModifierNode::ResetPointerInputHandler() { Stop(); }

    void SuspendingPointerInputModifierNode::OnPointerEvent(PointerEvent& ev, PointerEventPass pass, IntSize bounds) {
        m_Size = bounds;
        const auto down = [](const PointerInputChange& c) { return c.pressed; };
        const bool anyDown = pass != PointerEventPass::Main && std::any_of(ev.changes.begin(), ev.changes.end(), down);
        if (pass == PointerEventPass::Initial && anyDown) m_Last = ev.changes;
        if (!m_Job.Active()) Start();
        Offer(ev, pass);
        if (pass == PointerEventPass::Final && !anyDown) m_Last.clear();
    }

    // SuspendingPointerInputModifierNodeImpl.onCancelPointerInput
    void SuspendingPointerInputModifierNode::OnCancelPointerInput() {
        PointerEvent ev;
        ev.type = PointerEventType::Release;
        ev.changes = std::exchange(m_Last, {});
        if (std::none_of(ev.changes.begin(), ev.changes.end(), [](const auto& c) { return c.pressed; })) return;
        for (PointerInputChange& c : ev.changes) {
            c.previousPosition = c.position;
            c.previousUptimeMillis = c.uptimeMillis;
            c.previousPressed = c.pressed;
            c.consumed = std::make_shared<bool>(c.pressed);
            c.pressed = false;
            c.historical.clear();
            c.scrollDelta = c.panOffset = {};
            c.scaleFactor = 1;
        }
        m_Current = ev;
        for (const auto pass : { PointerEventPass::Initial, PointerEventPass::Main, PointerEventPass::Final }) Offer(ev, pass);
    }

    void SuspendingPointerInputModifierNode::Offer(const PointerEvent& ev, PointerEventPass pass) {
        if (!m_Waiter || m_WaitPass != pass) return;
        auto h = m_Waiter;
        m_Waiter = nullptr;
        // The event came first: drop the timeout's timer.
        if (m_Job.Active() && m_JobState->unregister) {
            auto unregister = std::move(m_JobState->unregister);
            m_JobState->unregister = nullptr;
            unregister();
        }
        // The copy shares the consumption flags with the dispatch, so Consume() on it is
        // seen by later passes and nodes.
        m_Event = ev;
        m_Current = ev;
        rt::ResumeJob(m_JobState, h);
    }

    const ViewConfiguration& SuspendingPointerInputModifierNode::Config() const {
        static const ViewConfiguration fallback;
        return Owner() && Owner()->GetOwner() ? Owner()->GetOwner()->Config() : fallback;
    }
    Density SuspendingPointerInputModifierNode::GetDensity() const {
        return Owner() && Owner()->GetOwner() ? Owner()->GetOwner()->GetDensity() : Density{};
    }
    bool SuspendingPointerInputModifierNode::InScrollableContainer() const {
        for (const LayoutNode* n = Owner(); n; n = n->Parent())
            for (const ModifierNode* m : n->ModifierNodes())
                if (m->IsScrollableContainer()) return true;
        return false;
    }

    void SuspendingPointerInputModifierNode::Suspend(std::coroutine_handle<> h, PointerEventPass pass, std::int64_t timeout,
                                                     const std::shared_ptr<rt::JobState>& job) {
        m_Waiter = h;
        m_WaitPass = pass;
        m_JobState = job;
        // A timeout is a dispatcher timer on the waiting coroutine itself: it resumes it
        // with nullopt unless an event came first (which removes the timer).
        kiln::Function<void()> removeTimer;
        if (timeout >= 0) {
            job->dispatcher->AddTimer(job->dispatcher->Now() + std::chrono::milliseconds(timeout), h, job);
            removeTimer = std::move(job->unregister);
        }
        job->unregister = [this, removeTimer = std::move(removeTimer)] {
            m_Waiter = nullptr;
            if (removeTimer) removeTimer();
        };
    }
    std::optional<PointerEvent> SuspendingPointerInputModifierNode::TakeEvent() {
        // Still waiting: the timer resumed us.
        if (m_Waiter) {
            m_Waiter = nullptr;
            return std::nullopt;
        }
        auto e = std::move(m_Event);
        m_Event.reset();
        return e;
    }

    void SuspendingPointerInputModifierNode::Stop() {
        m_Waiter = nullptr;
        m_Job.Cancel();
    }
    void SuspendingPointerInputModifierNode::Start() {
        Stop();
        if (!m_Handler) return;
        m_Job = rt::Launch(rt::Dispatcher::Main(), m_Handler(*this));
    }

    Modifier PointerInput(Modifier m, rt::Keys keys, PointerInputHandler handler) {
        // The handler is stored behind a shared_ptr so the element compares by keys only; a new
        // lambda with the same keys keeps the running gesture (pointerInput(key) semantics).
        auto h = std::make_shared<PointerInputHandler>(std::move(handler));
        return m.With<PointerInputNode>(PointerParams{ std::move(keys), std::move(h), std::nullopt });
    }
    Modifier PointerInput(Modifier m, rt::Keys keys, PointerInputHandler handler, DpTouchBoundsExpansion expansion) {
        auto h = std::make_shared<PointerInputHandler>(std::move(handler));
        return m.With<PointerInputNode>(PointerParams{ std::move(keys), std::move(h), expansion });
    }

    Modifier detail::PointerInputWithNewest(Modifier m, rt::Keys keys, std::shared_ptr<void> newest, PointerInputHandler handler,
                                            std::optional<DpTouchBoundsExpansion> expansion) {
        return m.With<PointerInputNode>(PointerParams{ std::move(keys), std::make_shared<PointerInputHandler>(std::move(handler)), expansion, std::move(newest) });
    }

    // --- TapGestureDetector.kt:125-260, 386-457 -----------------------------------------------

    namespace {
        bool OutsidePressBounds(const PointerInputScope& s, const PointerInputChange& c) {
            // The same minimum touch target applies when following a press, not only on down.
            const auto padding = c.type == PointerType::Touch ? s.ExtendedTouchPadding() : ui::Size{};
            return c.IsOutOfBounds(s.Size(), padding);
        }
    }

    rt::Task<std::optional<PointerInputChange>> WaitForUpOrCancellation(PointerInputScope& s, PointerEventPass pass) {
        auto r = co_await WaitForUpOrCancellationWithTimeout(s, -1, pass);
        co_return std::move(r.up);
    }

    rt::Task<UpOrCancellation> WaitForUpOrCancellationWithTimeout(PointerInputScope& s, std::int64_t timeoutMillis, PointerEventPass pass) {
        auto& dispatcher = rt::Dispatcher::Main();
        const auto deadline = dispatcher.Now() + std::chrono::milliseconds(std::max<std::int64_t>(timeoutMillis, 0));
        // Each wait gets the time left, so the timeout covers the whole call (withTimeout).
        const auto remaining = [&]() -> std::int64_t {
            if (timeoutMillis < 0) return -1;
            return std::max<std::int64_t>(0, std::chrono::duration_cast<std::chrono::milliseconds>(deadline - dispatcher.Now()).count());
        };
        for (;;) {
            auto e = co_await s.AwaitPointerEventWithTimeout(remaining(), pass);
            if (!e) co_return UpOrCancellation{ std::nullopt, true };
            bool allUp = true;
            for (const auto& c : e->changes) if (!c.ChangedToUp()) allUp = false;
            if (allUp) co_return UpOrCancellation{ e->changes[0], false };
            for (const auto& c : e->changes)
                if (c.IsConsumed() || OutsidePressBounds(s, c)) co_return UpOrCancellation{};
            // The Final pass of the same event comes after `pass`: position consumed there cancels.
            auto check = co_await s.AwaitPointerEventWithTimeout(remaining(), PointerEventPass::Final);
            if (!check) co_return UpOrCancellation{ std::nullopt, true };
            for (const auto& c : check->changes) if (c.IsConsumed()) co_return UpOrCancellation{};
        }
    }

    namespace {
        bool AllUp(const PointerEvent& e) {
            for (const auto& c : e.changes) if (c.pressed) return false;
            return true;
        }
        std::int64_t RemainingTapTime(rt::Dispatcher::Clock::time_point deadline) {
            return std::max<std::int64_t>(0, std::chrono::ceil<std::chrono::milliseconds>(deadline - rt::Dispatcher::Main().Now()).count());
        }
        enum class LongPress { Success, Released, Canceled };
        struct LongPressResult { LongPress kind; std::optional<PointerInputChange> up; };
        rt::Task<LongPressResult> WaitForLongPress(PointerInputScope& s) {
            const auto deadline = rt::Dispatcher::Main().Now() + std::chrono::milliseconds(s.Config().longPressTimeoutMillis);
            for (;;) {
                auto e = co_await s.AwaitPointerEventWithTimeout(RemainingTapTime(deadline), PointerEventPass::Main);
                if (!e) co_return { LongPress::Success, {} };
                if (!e->changes.empty() && std::all_of(e->changes.begin(), e->changes.end(), [](const auto& c) { return c.ChangedToUp(); }))
                    co_return { LongPress::Released, e->changes[0] };
                if (e->classification == 2) co_return { LongPress::Success, {} };   // deep press
                for (const auto& c : e->changes)
                    if (c.IsConsumed() || OutsidePressBounds(s, c)) co_return { LongPress::Canceled, {} };
                auto check = co_await s.AwaitPointerEventWithTimeout(RemainingTapTime(deadline), PointerEventPass::Final);
                if (!check) co_return { LongPress::Success, {} };
                for (const auto& c : check->changes) if (c.IsConsumed()) co_return { LongPress::Canceled, {} };
            }
        }
        rt::Task<> ConsumeUntilUp(PointerInputScope& s) {
            for (;;) {
                auto e = co_await s.AwaitPointerEvent(PointerEventPass::Main);
                for (auto& c : e->changes) c.Consume();
                bool any = false;
                for (const auto& c : e->changes) if (c.pressed) any = true;
                if (!any) co_return;
            }
        }
        rt::Task<std::optional<PointerInputChange>> AwaitSecondDown(PointerInputScope& s, const PointerInputChange& firstUp) {
            const std::int64_t minUptime = firstUp.uptimeMillis + s.Config().doubleTapMinTimeMillis;
            const auto timeout = s.Config().doubleTapTimeoutMillis;
            const auto deadline = rt::Dispatcher::Main().Now() + std::chrono::milliseconds(timeout);
            for (;;) {
                auto e = co_await s.AwaitPointerEventWithTimeout(RemainingTapTime(deadline), PointerEventPass::Main);
                if (!e) co_return std::nullopt;
                if (!e->changes.empty() && e->changes[0].uptimeMillis - firstUp.uptimeMillis > timeout) co_return std::nullopt;
                bool allDown = !e->changes.empty();
                for (const auto& c : e->changes) if (!c.ChangedToDown()) allDown = false;
                if (allDown && e->changes[0].uptimeMillis >= minUptime) co_return e->changes[0];
            }
        }
        rt::Task<> AwaitAllUp(PointerInputScope& s) {
            for (;;) {
                auto e = co_await s.AwaitPointerEvent(PointerEventPass::Final);
                if (AllUp(*e)) co_return;
            }
        }
    }

    rt::Task<> AwaitAllPointersUp(PointerInputScope& s) {
        if (AllUp(s.CurrentEvent())) co_return;
        co_await AwaitAllUp(s);
    }

    rt::Task<bool> PressGestureScope::TryAwaitRelease() {
        if (!m_Result) {
            auto ended = m_Ended;
            if (auto r = co_await ended->Next()) m_Result = *r;
            else m_Result = false;
        }
        co_return *m_Result;
    }
    rt::Task<> PressGestureScope::AwaitRelease() {
        if (!co_await TryAwaitRelease()) job.Cancel();
    }
    void PressGestureScope::End(bool released) {
        if (m_Result) return;
        m_Ended->TrySend(released);
    }

    rt::Task<> DetectTapGestures(PointerInputScope& s, TapCallbacks cb) {
        // The current press's scope: ended (released or cancelled) when its press is.
        std::shared_ptr<PressGestureScope> press;
        // The onPress tasks still running: launched in the detector's scope, they end with it
        // (each holds its scope, whose job holds the task: cancelling breaks that cycle).
        struct Running {
            std::vector<std::shared_ptr<PressGestureScope>> all;
            ~Running() { for (auto& p : all) p->job.Cancel(); }
        } running;
        auto startPress = [&](Offset at) {
            if (cb.onPress) cb.onPress(at);
            if (!cb.onPressScoped) return;
            std::erase_if(running.all, [](const auto& p) {
                if (!p->job.Done()) return false;
                p->job.Cancel();   // a finished task still holds the scope
                return true;
            });
            press = std::make_shared<PressGestureScope>();
            running.all.push_back(press);
            static_cast<ui::Density&>(*press) = s.GetDensity();
            auto keep = press;
            auto onPress = cb.onPressScoped;
            press->job = rt::Launch(rt::Dispatcher::Main(), [](std::shared_ptr<PressGestureScope> scope, kiln::Function<rt::Task<>(PressGestureScope&, Offset)> f,
                                                               Offset at) -> rt::Task<> { co_await f(*scope, at); }(keep, onPress, at));
        };
        // `then`: the tap this ends in. It is told before what waits in onPress goes on (Compose
        // resumes that later), but after onPressEnd.
        auto endPress = [&](bool released, const kiln::Function<void(Offset)>& then = {}, Offset at = {}) {
            if (cb.onPressEnd) cb.onPressEnd(released);
            auto ended = press;
            if (then) then(at);
            if (ended) ended->End(released);
        };
        for (;;) {   // awaitEachGesture
            auto downOpt = co_await AwaitFirstDown(s);
            PointerInputChange down = *downOpt;
            down.Consume();
            startPress(down.position);
            std::optional<PointerInputChange> upOrCancel;
            bool gestureDone = false;
            if (!cb.onLongPress) {
                upOrCancel = co_await WaitForUpOrCancellation(s);
            } else {
                LongPressResult r = co_await WaitForLongPress(s);
                if (r.kind == LongPress::Success) {
                    cb.onLongPress(down.position);
                    co_await ConsumeUntilUp(s);
                    endPress(true);
                    gestureDone = true;
                } else if (r.kind == LongPress::Released) {
                    upOrCancel = r.up;
                }
            }
            if (!gestureDone) {
                if (!upOrCancel) {
                    endPress(false);
                } else {
                    upOrCancel->Consume();
                    if (!cb.onDoubleTap) {
                        endPress(true, cb.onTap, upOrCancel->position);
                    } else {
                        endPress(true);
                        auto second = co_await AwaitSecondDown(s, *upOrCancel);
                        if (!second) {
                            if (cb.onTap) cb.onTap(upOrCancel->position);
                        } else {
                            startPress(second->position);
                            std::optional<PointerInputChange> secondUp;
                            if (!cb.onLongPress) {
                                secondUp = co_await WaitForUpOrCancellation(s);
                            } else {
                                auto result = co_await WaitForLongPress(s);
                                if (result.kind == LongPress::Success) {
                                    cb.onLongPress(second->position);
                                    co_await ConsumeUntilUp(s);
                                    endPress(true);
                                    continue;   // a long second press suppresses the first tap
                                }
                                secondUp = std::move(result.up);
                            }
                            if (secondUp) {
                                secondUp->Consume();
                                endPress(true, cb.onDoubleTap, secondUp->position);
                            } else {
                                endPress(false, cb.onTap, upOrCancel->position);
                            }
                        }
                    }
                }
            }
            co_await AwaitAllPointersUp(s);   // the tap's own up may already be the current event
        }
    }

    // --- drag ---------------------------------------------------------------------------------

    float PointerSlop(const ViewConfiguration& c, PointerType type) {
        return type == PointerType::Mouse ? c.touchSlop * (0.125f / 18.0f) : c.touchSlop;
    }

    namespace {
        const PointerInputChange* Find(const PointerEvent& e, std::int64_t id) {
            for (const auto& c : e.changes) if (c.id == id) return &c;
            return nullptr;
        }
        PointerInputChange* Find(PointerEvent& e, std::int64_t id) {
            for (auto& c : e.changes) if (c.id == id) return &c;
            return nullptr;
        }
        const PointerInputChange* FirstPressed(const PointerEvent& e) {
            for (const auto& c : e.changes) if (c.pressed) return &c;
            return nullptr;
        }
        bool IsPointerUp(const PointerEvent& e, std::int64_t id) {
            const auto* c = Find(e, id);
            return !c || !c->pressed;
        }
        float Length(Offset o) { return std::sqrt(o.x * o.x + o.y * o.y); }

        struct TouchSlopDetector {
            std::optional<Orientation> orientation;
            Offset total;
            float Main(Offset o) const { return orientation == Orientation::Horizontal ? o.x : o.y; }
            float Cross(Offset o) const { return orientation == Orientation::Horizontal ? o.y : o.x; }
            std::optional<Offset> PostSlop(Offset change, float slop) {
                total = total + change;
                const float inDir = orientation ? std::abs(Main(total)) : Length(total);
                if (!(inDir > 0 && inDir >= slop)) return std::nullopt;
                if (!orientation) {
                    const float len = Length(total);
                    return Offset{ total.x - total.x / len * slop, total.y - total.y / len * slop };
                }
                const float m = Main(total) - (Main(total) > 0 ? 1 : -1) * slop;
                const float c = Cross(total);
                return *orientation == Orientation::Horizontal ? Offset{ m, c } : Offset{ c, m };
            }
        };

        // awaitPointerSlopOrCancellation: returns the change that crossed slop, consumed by the
        // callback, or nullopt if cancelled.
        rt::Task<std::optional<PointerInputChange>> AwaitSlop(PointerInputScope& s, std::int64_t id, PointerType type,
                                                              std::optional<Orientation> o, Offset initial,
                                                              kiln::Function<void(PointerInputChange&, Offset)> onSlop) {
            if (IsPointerUp(s.CurrentEvent(), id)) co_return std::nullopt;
            const float slop = PointerSlop(s.Config(), type);
            std::int64_t pointer = id;
            TouchSlopDetector det{ o, initial };
            for (;;) {
                auto e = co_await s.AwaitPointerEvent(PointerEventPass::Main);
                PointerInputChange* drag = Find(*e, pointer);
                if (!drag) co_return std::nullopt;
                if (drag->IsConsumed()) co_return std::nullopt;
                if (drag->ChangedToUpIgnoreConsumed()) {
                    const auto* other = FirstPressed(*e);
                    if (!other) co_return std::nullopt;
                    pointer = other->id;
                } else if (auto over = det.PostSlop(drag->PositionChangeIgnoreConsumed(), slop)) {
                    onSlop(*drag, *over);
                    if (drag->IsConsumed()) co_return *drag;
                    det.total = {};
                } else {
                    co_await s.AwaitPointerEvent(PointerEventPass::Final);
                    if (drag->IsConsumed()) co_return std::nullopt;
                }
            }
        }

        // drag(): follows the pointer until it lifts (returns the up) or motion is consumed (nullopt).
        rt::Task<std::optional<PointerInputChange>> Drag(PointerInputScope& s, std::int64_t id,
                                                         kiln::Function<void(PointerInputChange&)> onDrag) {
            if (IsPointerUp(s.CurrentEvent(), id)) co_return std::nullopt;
            std::int64_t pointer = id;
            for (;;) {
                // awaitDragOrUp
                std::optional<PointerInputChange> change;
                for (;;) {
                    auto e = co_await s.AwaitPointerEvent(PointerEventPass::Main);
                    PointerInputChange* c = Find(*e, pointer);
                    if (!c) co_return std::nullopt;
                    if (c->ChangedToUpIgnoreConsumed()) {
                        const auto* other = FirstPressed(*e);
                        if (!other) { change = *c; break; }
                        pointer = other->id;
                    } else if (Length(c->PositionChangeIgnoreConsumed()) != 0) {
                        change = *c;
                        break;
                    }
                }
                if (change->IsConsumed()) co_return std::nullopt;
                if (change->ChangedToUpIgnoreConsumed()) co_return change;
                onDrag(*change);
                pointer = change->id;
            }
        }

    }

    rt::Task<std::optional<PointerInputChange>> AwaitFirstDown(PointerInputScope& s, bool requireUnconsumed, PointerEventPass pass) {
        for (;;) {
            auto e = co_await s.AwaitPointerEvent(pass);
            bool all = !e->changes.empty();
            for (const auto& c : e->changes)
                if (!(requireUnconsumed ? c.ChangedToDown() : c.ChangedToDownIgnoreConsumed())) all = false;
            if (all) co_return e->changes[0];
        }
    }

    rt::Task<std::optional<PointerInputChange>> AwaitTouchSlopOrCancellation(PointerInputScope& s, std::int64_t pointerId,
                                                                             kiln::Function<void(PointerInputChange&, Offset)> onSlop) {
        const auto* c = Find(s.CurrentEvent(), pointerId);
        co_return co_await AwaitSlop(s, pointerId, c ? c->type : PointerType::Touch, std::nullopt, {}, std::move(onSlop));
    }

    rt::Task<std::optional<PointerInputChange>> DragPointer(PointerInputScope& s, std::int64_t pointerId,
                                                            kiln::Function<void(PointerInputChange&)> onDrag) {
        co_return co_await Drag(s, pointerId, std::move(onDrag));
    }

    namespace {
        // awaitDragOrUp(pointer, hasDragged): the next change of the pointer that moved (along
        // `axis` when given) or lifted for good; follows another pressed pointer when it lifts.
        rt::Task<std::optional<PointerInputChange>> AwaitDragOrUp(PointerInputScope& s, std::int64_t pointer, std::optional<Orientation> axis) {
            for (;;) {
                auto e = co_await s.AwaitPointerEvent(PointerEventPass::Main);
                PointerInputChange* c = Find(*e, pointer);
                if (!c) co_return std::nullopt;
                if (c->ChangedToUpIgnoreConsumed()) {
                    const auto* other = FirstPressed(*e);
                    if (!other) co_return *c;
                    pointer = other->id;
                    continue;
                }
                const Offset d = c->PositionChangeIgnoreConsumed();
                const bool moved = !axis ? (d.x != 0 || d.y != 0) : *axis == Orientation::Horizontal ? d.x != 0 : d.y != 0;
                if (moved) co_return *c;
            }
        }
        rt::Task<std::optional<PointerInputChange>> AwaitDragOrCancellationOn(PointerInputScope& s, std::int64_t pointerId, std::optional<Orientation> axis) {
            if (IsPointerUp(s.CurrentEvent(), pointerId)) co_return std::nullopt;
            auto change = co_await AwaitDragOrUp(s, pointerId, axis);
            if (change && !change->IsConsumed()) co_return change;
            co_return std::nullopt;
        }
        rt::Task<bool> AxisDrag(PointerInputScope& s, std::int64_t pointerId, Orientation axis, kiln::Function<void(PointerInputChange&)> onDrag) {
            std::int64_t pointer = pointerId;
            for (;;) {
                auto change = co_await AwaitDragOrCancellationOn(s, pointer, axis);
                if (!change) co_return false;
                if (change->ChangedToUpIgnoreConsumed()) co_return true;
                onDrag(*change);   // copies share their consumed state
                pointer = change->id;
            }
        }
        rt::Task<std::optional<PointerInputChange>> AxisSlop(PointerInputScope& s, std::int64_t pointerId, PointerType type, Orientation axis,
                                                             kiln::Function<void(PointerInputChange&, float)> onSlop) {
            co_return co_await AwaitSlop(s, pointerId, type, axis, {}, [axis, onSlop = std::move(onSlop)](PointerInputChange& c, Offset over) {
                onSlop(c, axis == Orientation::Horizontal ? over.x : over.y);
            });
        }
    }

    rt::Task<std::optional<PointerInputChange>> AwaitDragOrCancellation(PointerInputScope& s, std::int64_t id) { return AwaitDragOrCancellationOn(s, id, std::nullopt); }
    rt::Task<std::optional<PointerInputChange>> AwaitHorizontalDragOrCancellation(PointerInputScope& s, std::int64_t id) { return AwaitDragOrCancellationOn(s, id, Orientation::Horizontal); }
    rt::Task<std::optional<PointerInputChange>> AwaitVerticalDragOrCancellation(PointerInputScope& s, std::int64_t id) { return AwaitDragOrCancellationOn(s, id, Orientation::Vertical); }
    rt::Task<std::optional<PointerInputChange>> AwaitHorizontalTouchSlopOrCancellation(PointerInputScope& s, std::int64_t id, kiln::Function<void(PointerInputChange&, float)> f) {
        return AxisSlop(s, id, PointerType::Touch, Orientation::Horizontal, std::move(f));
    }
    rt::Task<std::optional<PointerInputChange>> AwaitVerticalTouchSlopOrCancellation(PointerInputScope& s, std::int64_t id, kiln::Function<void(PointerInputChange&, float)> f) {
        return AxisSlop(s, id, PointerType::Touch, Orientation::Vertical, std::move(f));
    }
    rt::Task<std::optional<PointerInputChange>> AwaitHorizontalPointerSlopOrCancellation(PointerInputScope& s, std::int64_t id, PointerType type,
                                                                                         kiln::Function<void(PointerInputChange&, float)> f) {
        return AxisSlop(s, id, type, Orientation::Horizontal, std::move(f));
    }
    rt::Task<std::optional<PointerInputChange>> AwaitVerticalPointerSlopOrCancellation(PointerInputScope& s, std::int64_t id, PointerType type,
                                                                                       kiln::Function<void(PointerInputChange&, float)> f) {
        return AxisSlop(s, id, type, Orientation::Vertical, std::move(f));
    }
    rt::Task<bool> HorizontalDrag(PointerInputScope& s, std::int64_t id, kiln::Function<void(PointerInputChange&)> f) { return AxisDrag(s, id, Orientation::Horizontal, std::move(f)); }
    rt::Task<bool> VerticalDrag(PointerInputScope& s, std::int64_t id, kiln::Function<void(PointerInputChange&)> f) { return AxisDrag(s, id, Orientation::Vertical, std::move(f)); }

    rt::Task<std::optional<PointerInputChange>> AwaitLongPressOrCancellation(PointerInputScope& s, std::int64_t pointerId) {
        if (IsPointerUp(s.CurrentEvent(), pointerId)) co_return std::nullopt;
        const PointerInputChange* initial = Find(s.CurrentEvent(), pointerId);
        if (!initial) co_return std::nullopt;
        const PointerInputChange initialDown = *initial;
        std::optional<PointerInputChange> longPress;
        PointerInputChange currentDown = initialDown;
        // withTimeout(longPressTimeout) from the down; each wait gets what is left of it.
        const std::int64_t deadline = initialDown.uptimeMillis + s.Config().longPressTimeoutMillis;
        std::int64_t now = initialDown.uptimeMillis;
        bool deepPress = false;
        for (;;) {
            auto e = co_await s.AwaitPointerEventWithTimeout(std::max<std::int64_t>(0, deadline - now), PointerEventPass::Main);
            if (!e) co_return longPress ? longPress : std::optional(initialDown);
            if (!e->changes.empty()) now = e->changes[0].uptimeMillis;
            bool finished = true;
            for (const auto& c : e->changes) if (!c.ChangedToUpIgnoreConsumed()) finished = false;
            for (const auto& c : e->changes) if (c.IsConsumed() || OutsidePressBounds(s, c)) finished = true;
            if (e->classification == 2) { deepPress = true; finished = true; }
            auto check = co_await s.AwaitPointerEventWithTimeout(std::max<std::int64_t>(0, deadline - now), PointerEventPass::Final);
            if (!check) co_return longPress ? longPress : std::optional(initialDown);
            for (const auto& c : check->changes) if (c.IsConsumed()) finished = true;
            if (IsPointerUp(*e, currentDown.id)) {
                if (const auto* p = FirstPressed(*e)) { currentDown = *p; longPress = currentDown; }
                else finished = true;
            } else if (const auto* c = Find(*e, currentDown.id)) {
                longPress = *c;
            }
            if (finished) co_return deepPress ? (longPress ? longPress : std::optional(initialDown)) : std::nullopt;
        }
    }

    rt::Task<> DetectDragGestures(PointerInputScope& s, std::optional<Orientation> lock, DragCallbacks cb) {
        for (;;) {
            auto initialDown = co_await AwaitFirstDown(s, false, PointerEventPass::Initial);
            auto down = co_await AwaitFirstDown(s, false, PointerEventPass::Main);
            std::optional<PointerInputChange> drag;
            Offset overSlop;
            do {
                drag = co_await AwaitSlop(s, down->id, down->type, lock, {}, [&](PointerInputChange& c, Offset over) {
                    c.Consume();
                    overSlop = over;
                });
            } while (drag && !drag->IsConsumed());
            // Gesture pickup: someone else consumed the slop crossing; wait for them to let go.
            while (!drag && FirstPressed(s.CurrentEvent())) {
                PointerEvent e;
                do {
                    e = *co_await s.AwaitPointerEvent(PointerEventPass::Final);
                    bool anyConsumed = false;
                    for (const auto& c : e.changes) if (c.IsConsumed()) anyConsumed = true;
                    if (!(anyConsumed && FirstPressed(e))) break;
                } while (true);
                if (FirstPressed(e)) {
                    const Offset initial = (e.changes.empty() ? down->position : e.changes[0].position) - down->position;
                    drag = co_await AwaitSlop(s, down->id, down->type, lock, initial, [&](PointerInputChange& c, Offset) {
                        c.Consume();
                        overSlop = c.PositionChange();
                    });
                }
            }
            (void)initialDown;
            if (drag) {
                if (cb.onDragStart) cb.onDragStart(*down, *drag, overSlop);
                if (cb.onDrag) cb.onDrag(*drag, overSlop);
                auto up = co_await Drag(s, drag->id, [&](PointerInputChange& c) {
                    if (cb.onDrag) cb.onDrag(c, c.PositionChange());
                    c.Consume();
                });
                if (!up) { if (cb.onDragCancel) cb.onDragCancel(); }
                else if (cb.onDragEnd) cb.onDragEnd(*up);
            }
            // awaitEachGesture: wait until every pointer is up before the next gesture.
            while (FirstPressed(s.CurrentEvent())) co_await s.AwaitPointerEvent(PointerEventPass::Final);
        }
    }

    rt::Task<> DetectDragGesturesAfterLongPress(PointerInputScope& s, DragCallbacks cb) {
        for (;;) {
            auto down = co_await AwaitFirstDown(s, false, PointerEventPass::Main);
            auto longPress = co_await AwaitLongPressOrCancellation(s, down->id);
            if (longPress) {
                if (cb.onDragStart) cb.onDragStart(*longPress, *longPress, {});
                auto up = co_await Drag(s, longPress->id, [&](PointerInputChange& c) {
                    if (cb.onDrag) cb.onDrag(c, c.PositionChange());
                    c.Consume();
                });
                if (!up) { if (cb.onDragCancel) cb.onDragCancel(); }
                else if (cb.onDragEnd) cb.onDragEnd(*up);
            }
            while (FirstPressed(s.CurrentEvent())) co_await s.AwaitPointerEvent(PointerEventPass::Final);
        }
    }

    namespace {
        // The shared clickable core: interactions, indication, keys, focus, semantics, taps.
        // What one composition gives a clickable: its element's node takes the newest.
        struct ClickState;
        struct ClickConfig {
            kiln::Function<void()> onClick;
            kiln::Function<void(bool)> onPressed;
            kiln::Function<void(SemanticsConfiguration&)> extraSemantics;
            kiln::Function<void()> onLongClick, onDoubleClick;
            std::shared_ptr<ui::SoundEffect> sound;   // LocalSoundEffect
            std::shared_ptr<ui::HapticFeedback> longPressHaptics;
            std::shared_ptr<MutableInteractionSource> source;
            bool ownsSource = false;   // made here, not the caller's
            std::vector<std::weak_ptr<ClickState>> states;   // of the elements with this modifier
        };
        // What goes on in it. The node's: content that comes before the element moves what is
        // remembered by order to other elements, and a press must stay with its own.
        struct ClickState {
            std::shared_ptr<const ClickConfig> c;
            void Take(const std::shared_ptr<ClickConfig>& next) {
                c = next;
                if (source == c->source) return;
                if (!source || !ownsSource || !c->ownsSource) {
                    DisposeInteractions();
                    source = c->source;
                } else {
                    // Only the source for our own indication: it shows on what goes on.
                    const auto from = std::exchange(source, c->source);
                    const auto move = [&](std::uint64_t& id, Offset at) {
                        if (!id) return;
                        from->Cancel(Interaction::Kind::Press, id);
                        id = source->Start(Interaction::Kind::Press, at);
                    };
                    move(press, pressPosition);
                    move(indirectPress, indirectDown ? indirectDown->position : Offset{});
                    for (auto& [key, id] : keyPresses) move(id, {});
                    if (hover) {
                        from->End(Interaction::Kind::Hover, hover);
                        hover = source->Start(Interaction::Kind::Hover);
                    }
                }
                ownsSource = c->ownsSource;
            }
            void PerformTouchLongClick() const {
                const auto now = c;
                if (!now->onLongClick) return;
                now->onLongClick();
                if (now->longPressHaptics) now->longPressHaptics->PerformHapticFeedback(ui::HapticFeedbackType::LongPress);
            }
            void PlayClickSound() const { if (c->sound) c->sound->PlayClickSound(); }
            // performClick: the sound, then the click.
            void PerformClick() const {
                const auto now = c;
                PlayClickSound();
                if (now->onClick) now->onClick();
            }
            std::shared_ptr<MutableInteractionSource> source;
            bool ownsSource = false, pointerPressed = false;
            std::uint64_t press = 0, hover = 0;
            Offset pressPosition;
            rt::Job delayJob;
            ui::ViewConfiguration config;   // the owner's, once pointer input has started
            // Key presses (CombinedClickableNode): per key, the press interaction, the pending
            // long click, and the first click of a possible double click.
            struct DoubleKey { rt::Job job; bool minTimeElapsed = false; };
            std::map<int, std::uint64_t> keyPresses;
            std::map<int, rt::Job> longKeyJobs;
            std::map<int, std::shared_ptr<DoubleKey>> doubleKeys;
            void ResetKeyPresses() {
                if (source) for (auto& [key, id] : keyPresses) if (id) source->Cancel(Interaction::Kind::Press, id);
                keyPresses.clear();
                longKeyJobs.clear();      // ~Job cancels
                doubleKeys.clear();
            }
            void EndPointerPress(bool released) {
                const bool pressed = std::exchange(pointerPressed, false);
                const auto active = source;
                auto id = std::exchange(press, 0);
                const bool quickRelease = delayJob.Active() && released;
                delayJob.Cancel();
                if (active && !id && quickRelease) id = active->Start(Interaction::Kind::Press, pressPosition);
                if (active && id) {
                    if (released) active->End(Interaction::Kind::Press, id);
                    else active->Cancel(Interaction::Kind::Press, id);
                }
                if (pressed && c->onPressed) c->onPressed(false);
            }
            void EndHover() {
                const auto id = std::exchange(hover, 0);
                if (source && id) source->End(Interaction::Kind::Hover, id);
            }
            // disposeInteractions (Clickable.kt): the node left the tree, was disabled or got
            // another source, so nothing will end what the old source still shows.
            void DisposeInteractions() {
                EndPointerPress(false);
                EndHover();
                indirectDelayJob.Cancel();
                if (source && indirectPress) source->Cancel(Interaction::Kind::Press, indirectPress);
                indirectPress = 0;
                ResetKeyPresses();
            }
            // Indirect pointer (CombinedClickableNode): the press, and the long / double click
            // state of that stream.
            struct IndirectDown { Offset position; };
            std::optional<IndirectDown> indirectDown;
            bool indirectDownThisEvent = false;   // the down change is this event's first change
            rt::Job indirectLongJob, indirectTapJob, indirectDelayJob;
            bool indirectIsSecondTap = false, indirectLongTriggered = false, indirectIgnoreNextUp = false;
            bool indirectPressedReported = false;   // onPressed(true) went out for this press
            std::int64_t indirectFirstTapUpTime = -1;
            std::uint64_t indirectPress = 0;
        };

        // The timers hold the state weakly: a finished frame lives as long as its Job, which the
        // state owns.
        rt::Task<> LongKeyPress(std::weak_ptr<ClickState> w, std::int64_t ms) {
            co_await rt::Delay(ms);
            auto st = w.lock();
            if (!st) co_return;
            if (st->c->onLongClick) st->c->onLongClick();
        }

        rt::Task<> IndirectLongPress(std::weak_ptr<ClickState> w, std::int64_t ms) {
            co_await rt::Delay(ms);
            auto st = w.lock();
            if (!st) co_return;
            st->PerformTouchLongClick();
            st->indirectLongTriggered = true;
            st->indirectTapJob.Cancel();
        }

        rt::Task<> IndirectTap(std::weak_ptr<ClickState> w, std::int64_t ms) {
            co_await rt::Delay(ms);
            auto st = w.lock();
            if (!st) co_return;
            if (st->c->onClick) st->c->onClick();   // the sound already played on release
        }

        rt::Task<> IndirectDelayedPress(std::weak_ptr<ClickState> w, Offset at, std::int64_t ms) {
            co_await rt::Delay(ms);
            auto st = w.lock();
            if (!st) co_return;
            if (st->source && !st->indirectPress) st->indirectPress = st->source->Start(Interaction::Kind::Press, at);
        }

        struct ClickParams {
            std::shared_ptr<ClickConfig> c;
            bool operator==(const ClickParams& o) const { return c == o.c; }
        };

        rt::Task<> FirstKeyClick(std::weak_ptr<ClickState> w, std::weak_ptr<ClickState::DoubleKey> wdk, std::int64_t minMs, std::int64_t timeoutMs);

        // AbstractClickableNode (Clickable.kt): the state, the keys, and the indirect pointer: a press on
        // the pad clicks the focused clickable unless it moves past the touch slop or something consumes it.
        class ClickNode final : public ModifierNode, public ui::IndirectPointerInputModifier, public ui::KeyInputModifier {
        public:
            ClickParams params;
            const std::shared_ptr<ClickState> state = std::make_shared<ClickState>();
            explicit ClickNode(ClickParams p) : params(std::move(p)) { OnParamsChanged(); }
            void OnParamsChanged() {
                state->Take(params.c);
                auto& states = params.c->states;
                if (std::none_of(states.begin(), states.end(), [&](const auto& w) { return w.lock() == state; })) states.push_back(state);
            }
            ui::IndirectPointerInputModifier* AsIndirectPointerInput() override { return this; }
            ui::KeyInputModifier* AsKeyInput() override { return this; }
            void OnAttach() override { state->config = Config(); }
            void OnDetach() override { Cancel(); state->DisposeInteractions(); }
            // That of the clickable `s` is a part of: the nearest before it.
            static std::shared_ptr<ClickState> StateOf(PointerInputScope& s) {
                const auto* self = dynamic_cast<const ModifierNode*>(&s);
                std::shared_ptr<ClickState> found;
                if (self && self->Owner())
                    for (const ModifierNode* n : self->Owner()->ModifierNodes()) {
                        if (n == self) break;
                        if (auto* click = dynamic_cast<const ClickNode*>(n)) found = click->state;
                    }
                return found;
            }
            bool OnKeyEvent(const KeyEvent& e) override {
                const auto& st = state;
                const bool activate = e.keyCode == keys::Enter || e.keyCode == keys::NumpadEnter ||
                                      e.keyCode == keys::DpadCenter || e.keyCode == keys::Space;
                if (!activate) return false;
                const int key = e.keyCode;
                auto& dispatcher = rt::Dispatcher::Main();
                if (e.type == KeyEventType::KeyDown) {
                    if (e.repeatCount != 0 || st->keyPresses.count(key)) return true;
                    if (st->c->onPressed) st->c->onPressed(true);
                    st->keyPresses[key] = st->source ? st->source->Start(Interaction::Kind::Press) : 0;
                    // onClickKeyDownEvent: arm the long click; a second press inside the double
                    // tap minimum time is a plain click instead.
                    if (st->c->onLongClick && !st->longKeyJobs.count(key))
                        st->longKeyJobs[key] = rt::Launch(dispatcher, LongKeyPress(st, st->config.longPressTimeoutMillis));
                    if (auto it = st->doubleKeys.find(key); it != st->doubleKeys.end()) {
                        if (it->second->job.Active()) {
                            it->second->job.Cancel();
                            if (!it->second->minTimeElapsed) { st->PerformClick(); st->doubleKeys.erase(it); }
                        } else {
                            st->doubleKeys.erase(it);
                        }
                    }
                    return true;
                }
                if (e.type == KeyEventType::KeyUp) {
                    auto pressed = st->keyPresses.find(key);
                    if (pressed == st->keyPresses.end()) return false;
                    if (st->c->onPressed) st->c->onPressed(false);
                    if (st->source && pressed->second) st->source->End(Interaction::Kind::Press, pressed->second);
                    st->keyPresses.erase(pressed);
                    bool longClicked = false;
                    if (auto it = st->longKeyJobs.find(key); it != st->longKeyJobs.end()) {
                        if (it->second.Active()) it->second.Cancel();
                        else longClicked = true;
                        st->longKeyJobs.erase(it);
                    }
                    if (st->c->onDoubleClick) {
                        auto it = st->doubleKeys.find(key);
                        if (it == st->doubleKeys.end()) {
                            if (!longClicked) {
                                st->PlayClickSound();
                                auto dk = std::make_shared<ClickState::DoubleKey>();
                                dk->job = rt::Launch(dispatcher, FirstKeyClick(st, dk, st->config.doubleTapMinTimeMillis,
                                                                               st->config.doubleTapTimeoutMillis));
                                st->doubleKeys[key] = std::move(dk);
                            }
                        } else {
                            if (!longClicked) { st->PlayClickSound(); st->c->onDoubleClick(); }
                            st->doubleKeys.erase(it);
                        }
                    } else if (!longClicked) {
                        st->PerformClick();
                    }
                    return true;
                }
                return false;
            }

            void OnIndirectPointerEvent(ui::IndirectPointerEvent& e, PointerEventPass pass) override {
                ClickState& st = *state;
                st.config = Config();
                if (e.changes.empty()) return;
                if (pass == PointerEventPass::Main) {
                    if (!st.indirectDown) {
                        for (const auto& c : e.changes)
                            if (c.ChangedToDownIgnoreConsumed()) { Down(e.changes[0]); break; }
                        return;
                    }
                    const bool allUp = std::all_of(e.changes.begin(), e.changes.end(), [](const auto& c) { return c.ChangedToUp(); });
                    if (st.indirectLongTriggered) {
                        // After the long click, every event is ours until the pointers lift.
                        if (std::all_of(e.changes.begin(), e.changes.end(), [](const auto& c) { return c.ChangedToUpIgnoreConsumed(); })) {
                            e.changes[0].Consume();
                            Up(e.changes[0].uptimeMillis);
                        } else {
                            for (auto& c : e.changes) c.Consume();
                        }
                        return;
                    }
                    if (allUp) {
                        e.changes[0].Consume();
                        Up(e.changes[0].uptimeMillis);
                        return;
                    }
                    const float slop = st.config.touchSlop;
                    for (const auto& c : e.changes) {
                        const Offset d{ c.position.x - st.indirectDown->position.x, c.position.y - st.indirectDown->position.y };
                        if (c.isConsumed || std::hypot(d.x, d.y) > slop) { Cancel(); return; }
                    }
                } else if (pass == PointerEventPass::Final) {
                    // Consumed by someone else: cancelled (not the down change we consumed ourselves).
                    if (st.indirectDown && !st.indirectLongTriggered) {
                        for (std::size_t i = 0; i < e.changes.size(); ++i) {
                            if (i == 0 && st.indirectDownThisEvent) continue;
                            if (e.changes[i].isConsumed) { Cancel(); break; }
                        }
                    }
                    st.indirectDownThisEvent = false;
                }
            }
            void OnCancelIndirectPointerInput() override { Cancel(); }

        private:
            const ViewConfiguration& Config() const {
                static const ViewConfiguration fallback;
                return Owner() && Owner()->GetOwner() ? Owner()->GetOwner()->Config() : fallback;
            }
            bool InScrollableContainer() const {
                for (const LayoutNode* n = Owner(); n; n = n->Parent())
                    for (const ModifierNode* m : n->ModifierNodes())
                        if (m->IsScrollableContainer()) return true;
                return false;
            }

            void Down(ui::IndirectPointerInputChange& down) {
                ClickState& st = *state;
                auto self = state;
                down.Consume();
                st.indirectDown = ClickState::IndirectDown{ down.position };
                st.indirectDownThisEvent = true;
                if (st.indirectTapJob.Active()) {
                    if (down.uptimeMillis - st.indirectFirstTapUpTime < st.config.doubleTapMinTimeMillis) {
                        // Too soon after the first tap: ignore this press entirely.
                        st.indirectIgnoreNextUp = true;
                        return;
                    }
                    st.indirectIsSecondTap = true;
                    st.indirectTapJob.Cancel();
                }
                st.indirectLongTriggered = false;
                if (st.c->onPressed) { st.c->onPressed(true); st.indirectPressedReported = true; }
                if (st.source) {
                    if (InScrollableContainer())
                        st.indirectDelayJob = rt::Launch(rt::Dispatcher::Main(), IndirectDelayedPress(self, down.position, st.config.tapTimeoutMillis));
                    else
                        st.indirectPress = st.source->Start(Interaction::Kind::Press, down.position);
                }
                if (st.c->onLongClick)
                    st.indirectLongJob = rt::Launch(rt::Dispatcher::Main(), IndirectLongPress(self, st.config.longPressTimeoutMillis));
            }

            void Up(std::int64_t uptime) {
                ClickState& st = *state;
                if (!st.indirectIgnoreNextUp) {
                    ReleasePress(true);
                    st.indirectFirstTapUpTime = uptime;
                    if (!st.indirectLongTriggered) {
                        if (st.indirectIsSecondTap) {
                            if (st.c->onDoubleClick) st.c->onDoubleClick();
                        } else if (st.c->onDoubleClick) {
                            st.PlayClickSound();
                            st.indirectTapJob = rt::Launch(rt::Dispatcher::Main(), IndirectTap(state, st.config.doubleTapTimeoutMillis));
                        } else {
                            st.PerformClick();
                        }
                    }
                }
                st.indirectDown.reset();
                st.indirectIgnoreNextUp = false;
                st.indirectIsSecondTap = false;
                st.indirectLongJob.Cancel();
                st.indirectLongTriggered = false;
            }

            // handlePressInteractionRelease / Cancel for the indirect press.
            void ReleasePress(bool released) {
                ClickState& st = *state;
                if (st.indirectPressedReported) { st.indirectPressedReported = false; if (st.c->onPressed) st.c->onPressed(false); }
                if (!st.source) return;
                if (st.indirectDelayJob.Active()) {
                    st.indirectDelayJob.Cancel();
                    // Released before the delay: a brief press still shows.
                    if (released && st.indirectDown) {
                        const auto id = st.source->Start(Interaction::Kind::Press, st.indirectDown->position);
                        st.source->End(Interaction::Kind::Press, id);
                    }
                } else if (st.indirectPress) {
                    if (released) st.source->End(Interaction::Kind::Press, st.indirectPress);
                    else st.source->Cancel(Interaction::Kind::Press, st.indirectPress);
                }
                st.indirectPress = 0;
            }

            void Cancel() {
                ClickState& st = *state;
                ReleasePress(false);
                st.indirectDown.reset();
                st.indirectDownThisEvent = false;
                st.indirectLongJob.Cancel();
                st.indirectTapJob.Cancel();
                st.indirectIsSecondTap = false;
                st.indirectLongTriggered = false;
                st.indirectFirstTapUpTime = -1;
                st.indirectIgnoreNextUp = false;
            }
        };

        rt::Task<> FirstKeyClick(std::weak_ptr<ClickState> w, std::weak_ptr<ClickState::DoubleKey> wdk,
                                 std::int64_t minMs, std::int64_t timeoutMs) {
            co_await rt::Delay(minMs);
            if (auto dk = wdk.lock()) dk->minTimeElapsed = true;
            else co_return;
            co_await rt::Delay(timeoutMs - minMs);
            auto st = w.lock();
            if (!st) co_return;
            if (st->c->onClick) st->c->onClick();
        }

        rt::Task<> HoverLoop(PointerInputScope& s) {
            struct Exit { std::shared_ptr<ClickState> st; ~Exit() { if (st) st->EndHover(); } } hovered;
            for (;;) {
                auto e = co_await s.AwaitPointerEvent(PointerEventPass::Main);
                if (!e) continue;
                if (e->type == PointerEventType::Enter) {
                    const auto st = hovered.st = ClickNode::StateOf(s);
                    if (st && st->source && !st->hover) st->hover = st->source->Start(Interaction::Kind::Hover);
                } else if (e->type == PointerEventType::Exit && hovered.st) hovered.st->EndHover();
            }
        }

        rt::Task<> DelayedPress(std::weak_ptr<ClickState> w, Offset at, std::int64_t delayMs) {
            co_await rt::Delay(delayMs);
            auto st = w.lock();
            if (!st) co_return;
            if (st->source && !st->press) st->press = st->source->Start(Interaction::Kind::Press, at);
        }

        rt::Task<> ClickTapLoop(PointerInputScope& s, bool hasLong, bool hasDouble) {
            // The state the press began with: the rest of the gesture is about that one.
            struct Pressed { std::shared_ptr<ClickState> st; ~Pressed() { if (st) st->EndPointerPress(false); } } pressed;
            auto& st = pressed.st;
            TapCallbacks cb;
            if (hasLong) cb.onLongPress = [&st](Offset) { if (st) st->PerformTouchLongClick(); };
            if (hasDouble) cb.onDoubleTap = [&st](Offset) { if (st && st->c->onDoubleClick) st->c->onDoubleClick(); };
            cb.onPress = [&st, &s](Offset at) {
                st = ClickNode::StateOf(s);
                if (!st) return;
                st->config = s.Config();
                st->pointerPressed = true;
                if (st->c->onPressed) st->c->onPressed(true);
                if (!st->source) return;
                st->pressPosition = at;
                if (s.InScrollableContainer()) {
                    st->delayJob = rt::Launch(rt::Dispatcher::Main(), DelayedPress(st, at, s.Config().tapTimeoutMillis));
                } else st->press = st->source->Start(Interaction::Kind::Press, at);
            };
            cb.onPressEnd = [&st](bool released) { if (st) st->EndPointerPress(released); };
            cb.onTap = [&st](Offset) { if (st) st->PerformClick(); };
            co_await DetectTapGestures(s, std::move(cb));
        }

        Modifier ClickableCore(Modifier m, kiln::Function<void()> onClick, kiln::Function<void(bool)> onPressed,
                               kiln::Function<void(SemanticsConfiguration&)> extra, ClickableOptions o) {
            const auto cfg = std::make_shared<ClickConfig>();
            cfg->onClick = std::move(onClick);
            cfg->onPressed = std::move(onPressed);
            cfg->extraSemantics = std::move(extra);
            cfg->onLongClick = o.onLongClick;
            cfg->onDoubleClick = o.onDoubleClick;
            if (auto* c = rt::Composition::Current()) {
                cfg->sound = c->Read(ui::LocalSoundEffect);
                cfg->longPressHaptics = o.onLongClick && o.hapticFeedbackEnabled ? c->Read(ui::LocalHapticFeedback) : nullptr;
            }
            const bool hasLong = bool(o.onLongClick), hasDouble = bool(o.onDoubleClick);
            const std::optional<std::string> longLabel = o.onLongClickLabel;
            // An indication needs a source; create one when the caller passed none.
            IndicationPtr indication = o.indication;
            if (!indication && o.useLocalIndication) {
                if (auto* c = rt::Composition::Current()) indication = c->Read(LocalIndication);
                if (!indication) indication = DefaultDebugIndication();
            }
            cfg->source = o.interactionSource;
            cfg->ownsSource = !cfg->source && bool(indication);
            std::shared_ptr<MutableInteractionSource> fresh;
            auto& owned = rt::Composition::Current() ? rt::Composition::Current()->Remember<std::shared_ptr<MutableInteractionSource>>([] { return nullptr; }) : fresh;
            if (!cfg->ownsSource) owned.reset();
            else if (!owned) owned = std::make_shared<MutableInteractionSource>();
            if (cfg->ownsSource) cfg->source = owned;
            const std::optional<Role> role = o.role;
            const std::optional<std::string> label = o.onClickLabel;
            const bool enabled = o.enabled;

            // Semantics come first so they hold even when disabled (applySemantics: role, onClick
            // with label, focusable or disabled).
            m = Semantics(std::move(m), [cfg, role, label, enabled, hasLong, longLabel](SemanticsConfiguration& c) {
                if (role) c.role = *role;
                c.onClick = [cfg] { if (cfg->onClick) cfg->onClick(); return true; };
                if (label) c.onClickLabel = *label;
                if (hasLong) {
                    c.onLongClick = [cfg] { if (cfg->onLongClick) cfg->onLongClick(); return true; };
                    if (longLabel) c.onLongClickLabel = *longLabel;
                }
                if (!enabled) c.disabled = true;
                if (cfg->extraSemantics) cfg->extraSemantics(c);
            }, true);
            if (indication && cfg->source) m = indication->Create(std::move(m), cfg->source);
            if (!enabled) return m;

            m = m.With<ClickNode>(ClickParams{ cfg });
            // Losing focus ends key presses and the indirect press (onFocusChange).
            m = Focusable(std::move(m), Focusability::SystemDefined, [cfg](FocusState s) {
                if (IsFocused(s)) return;
                for (const auto& w : cfg->states) {
                    const auto st = w.lock();
                    if (!st) continue;
                    st->ResetKeyPresses();
                    if (st->source && st->indirectPress) st->source->Cancel(Interaction::Kind::Press, st->indirectPress);
                    st->indirectPress = 0;
                }
            }, cfg->source);
            // Hover: Enter / Exit events become hover interactions (AbstractClickableNode).
            // Keep the input chain stable when the interaction source changes mid-press.
            m = PointerInput(std::move(m), rt::Keys(1), [](PointerInputScope& s) { return HoverLoop(s); });
            return PointerInput(std::move(m), rt::Keys(0, hasLong, hasDouble), [hasLong, hasDouble](PointerInputScope& s) {
                return ClickTapLoop(s, hasLong, hasDouble);
            });
        }
    }

    namespace {
        // DelegatingSoundEffect: passes through to the underlying effect unless disabled.
        struct DelegatingSoundEffect final : ui::SoundEffect {
            std::shared_ptr<ui::SoundEffect> delegate;
            bool enabled;
            DelegatingSoundEffect(std::shared_ptr<ui::SoundEffect> d, bool e) : delegate(std::move(d)), enabled(e) {}
            void PlayClickSound() override { if (enabled && delegate) delegate->PlayClickSound(); }
        };
    }

    void SoundEffectOnInteraction(bool enabled, kiln::Function<void()> content) {
        auto& c = rt::Composition::Here();
        std::shared_ptr<ui::SoundEffect> current = c.Read(ui::LocalSoundEffect);
        // Unwrap delegating wrappers so the chain stays one deep.
        while (auto* d = dynamic_cast<DelegatingSoundEffect*>(current.get())) current = d->delegate;
        auto& wrapper = c.Remember<std::shared_ptr<ui::SoundEffect>>(
            [&] { return std::make_shared<DelegatingSoundEffect>(current, enabled); }, rt::Keys(std::uintptr_t(current.get()), enabled));
        c.Provide(ui::LocalSoundEffect, wrapper, std::move(content));
    }

    Modifier Clickable(Modifier m, kiln::Function<void()> onClick, ClickableOptions o) {
        return ClickableCore(std::move(m), std::move(onClick), {}, {}, std::move(o));
    }

    Modifier Clickable(Modifier m, kiln::Function<void()> onClick, kiln::Function<void(bool)> onPressedChange, bool enabled) {
        ClickableOptions o;
        o.enabled = enabled;
        return ClickableCore(std::move(m), std::move(onClick), std::move(onPressedChange), {}, o);
    }

    Modifier Toggleable(Modifier m, bool value, kiln::Function<void(bool)> onValueChange, ClickableOptions o) {
        return ClickableCore(std::move(m), [value, onValueChange] { if (onValueChange) onValueChange(!value); }, {},
                             [value](SemanticsConfiguration& c) { c.toggleableState = value ? 1 : 0; }, std::move(o));
    }

    Modifier TriStateToggleable(Modifier m, int state, kiln::Function<void()> onClick, ClickableOptions o) {
        return ClickableCore(std::move(m), std::move(onClick), {}, [state](SemanticsConfiguration& c) { c.toggleableState = state; }, std::move(o));
    }

    Modifier Selectable(Modifier m, bool selected, kiln::Function<void()> onClick, ClickableOptions o) {
        return ClickableCore(std::move(m), std::move(onClick), {}, [selected](SemanticsConfiguration& c) { c.selected = selected; }, std::move(o));
    }

    Modifier SelectableGroup(Modifier m) {
        return Semantics(std::move(m), [](SemanticsConfiguration& c) { c.isTraversalGroup = true; c.selectableGroup = true; });
    }

    // --- TransformGestureDetector.kt ---------------------------------------------------------

    namespace {
        bool Both(const PointerInputChange& c) { return c.pressed && c.previousPressed; }
    }

    Offset CalculateCentroid(const PointerEvent& e, bool useCurrent) {
        Offset sum{};
        int n = 0;
        for (const auto& c : e.changes)
            if (Both(c)) { sum = sum + (useCurrent ? c.position : c.previousPosition); ++n; }
        if (n == 0) return { std::nanf(""), std::nanf("") };
        return { sum.x / float(n), sum.y / float(n) };
    }

    float CalculateCentroidSize(const PointerEvent& e, bool useCurrent) {
        const Offset centroid = CalculateCentroid(e, useCurrent);
        if (std::isnan(centroid.x)) return 0;
        float d = 0;
        int n = 0;
        for (const auto& c : e.changes)
            if (Both(c)) { const Offset p = (useCurrent ? c.position : c.previousPosition) - centroid; d += std::hypot(p.x, p.y); ++n; }
        return d / float(n);
    }

    Offset CalculatePan(const PointerEvent& e) {
        const Offset cur = CalculateCentroid(e, true);
        if (std::isnan(cur.x)) return {};
        return cur - CalculateCentroid(e, false);
    }

    float CalculateZoom(const PointerEvent& e) {
        const float cur = CalculateCentroidSize(e, true), prev = CalculateCentroidSize(e, false);
        if (cur == 0 || prev == 0) return 1;
        return cur / prev;
    }

    float CalculateRotation(const PointerEvent& e) {
        int count = 0;
        for (const auto& c : e.changes) if (Both(c)) ++count;
        if (count < 2) return 0;
        const Offset curC = CalculateCentroid(e, true), prevC = CalculateCentroid(e, false);
        auto angle = [](Offset o) { return (o.x == 0 && o.y == 0) ? 0.0f : -std::atan2(o.x, o.y) * 180.0f / 3.14159265358979f; };
        float rotation = 0, weight = 0;
        for (const auto& c : e.changes) {
            if (!Both(c)) continue;
            const Offset prevO = c.previousPosition - prevC, curO = c.position - curC;
            float diff = angle(curO) - angle(prevO);
            if (diff > 180) diff -= 360; else if (diff < -180) diff += 360;
            const Offset sum = curO + prevO;
            const float w = std::hypot(sum.x, sum.y) / 2;
            rotation += diff * w;
            weight += w;
        }
        return weight == 0 ? 0 : rotation / weight;
    }

    rt::Task<> DetectTransformGestures(PointerInputScope& s, bool panZoomLock, kiln::Function<void(Offset, Offset, float, float)> onGesture) {
        for (;;) {
            // awaitFirstDown(requireUnconsumed = false)
            for (;;) {
                auto e = co_await s.AwaitPointerEvent(PointerEventPass::Main);
                bool down = false;
                for (const auto& c : e->changes) if (c.ChangedToDownIgnoreConsumed()) down = true;
                if (down) break;
            }
            float rotation = 0, zoom = 1;
            Offset pan{};
            bool pastSlop = false, locked = false;
            const float slop = s.Config().touchSlop;
            for (;;) {
                auto e = co_await s.AwaitPointerEvent(PointerEventPass::Main);
                bool canceled = false, anyPressed = false;
                for (const auto& c : e->changes) { canceled = canceled || c.IsConsumed(); anyPressed = anyPressed || c.pressed; }
                if (!canceled) {
                    const float zoomChange = CalculateZoom(*e), rotationChange = CalculateRotation(*e);
                    const Offset panChange = CalculatePan(*e);
                    if (!pastSlop) {
                        zoom *= zoomChange;
                        rotation += rotationChange;
                        pan = pan + panChange;
                        const float size = CalculateCentroidSize(*e, false);
                        const float zoomMotion = std::abs(1 - zoom) * size;
                        const float rotationMotion = std::abs(rotation * 3.14159265358979f * size / 180.0f);
                        const float panMotion = std::hypot(pan.x, pan.y);
                        if (zoomMotion > slop || rotationMotion > slop || panMotion > slop) {
                            pastSlop = true;
                            locked = panZoomLock && rotationMotion < slop;
                        }
                    }
                    if (pastSlop) {
                        const Offset centroid = CalculateCentroid(*e, false);
                        const float effectiveRotation = locked ? 0 : rotationChange;
                        if (effectiveRotation != 0 || zoomChange != 1 || !(panChange == Offset{})) onGesture(centroid, panChange, zoomChange, effectiveRotation);
                        for (auto& c : e->changes) if (!(c.position == c.previousPosition)) c.Consume();
                    }
                }
                if (canceled || !anyPressed) break;
            }
        }
    }

}
