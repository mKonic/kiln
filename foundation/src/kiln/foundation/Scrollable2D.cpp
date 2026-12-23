#include "kiln/foundation/Scrollable2D.h"
#include <kiln/Function.h>

#include "kiln/foundation/DragGesture.h"
#include "kiln/foundation/MutationJob.h"
#include "kiln/animation/Animatable.h"
#include "kiln/animation/Decay.h"
#include "kiln/runtime/Composition.h"
#include "kiln/ui/NestedScroll.h"

#include <algorithm>
#include <cmath>

namespace kiln::foundation {

    using namespace ui;

    LambdaScrollableState& RememberScrollableState(kiln::Function<float(float)> consume, rt::Key key) {
        auto& s = rt::Composition::Here().RememberNew<LambdaScrollableState>({}, key, consume);
        s.SetConsume(std::move(consume));
        return s;
    }

    Scrollable2DState& RememberScrollable2DState(kiln::Function<Offset(Offset)> consume, rt::Key key) {
        auto& s = rt::Composition::Here().RememberNew<Scrollable2DState>({}, key, consume);
        s.SetConsume(std::move(consume));
        return s;
    }

    std::uint64_t Scrollable2DState::BeginScroll(MutatePriority priority, kiln::Function<void()> onInterrupt) {
        const auto token = m_Mutex.Acquire(priority, std::move(onInterrupt));
        if (token) {
            m_Priority = priority;
            SetScrollInProgress(true);
        }
        return token;
    }

    void Scrollable2DState::EndScroll(std::uint64_t token) {
        if (!m_Mutex.IsHeld(token)) return;
        m_Mutex.Release(token);
        SetScrollInProgress(false);
    }

    void Scrollable2DState::StopScroll(MutatePriority priority) {
        EndScroll(m_Mutex.Acquire(priority, {}));
    }

    namespace {
        struct Scroll2DMutation {
            Scrollable2DState& state;
            std::weak_ptr<const char> alive;
            std::uint64_t token;
            Scroll2DMutation(Scrollable2DState& s, MutatePriority priority, kiln::Function<void()> stop = {})
                : state(s), alive(s.AliveToken()), token(s.BeginScroll(priority, std::move(stop))) {}
            ~Scroll2DMutation() { if (!alive.expired()) state.EndScroll(token); }
            Scroll2DMutation(const Scroll2DMutation&) = delete;
            Scroll2DMutation& operator=(const Scroll2DMutation&) = delete;
            bool Current() const { return !alive.expired() && state.IsCurrentScroll(token); }
        };
    }

    rt::Task<> Scrollable2DState::Scroll(kiln::Function<rt::Task<>(const Scroll2DScope&)> block, MutatePriority priority) {
        Scroll2DMutation mutation(*this, priority, co_await detail::MutationJob{});
        if (!mutation.Current()) co_return;
        Scroll2DScope scope{ [this, &mutation](Offset d) {
            return mutation.Current() && !std::isnan(d.x) && !std::isnan(d.y) ? ConsumeScrollDelta(d) : Offset{};
        } };
        co_await block(scope);
    }

    rt::Task<Offset> ScrollBy(Scrollable2DState& state, Offset delta) {
        Offset consumed;
        co_await state.Scroll([&](const Scrollable2DState::Scroll2DScope& scope) -> rt::Task<> {
            consumed = scope.ScrollBy(delta);
            co_return;
        });
        co_return consumed;
    }

    rt::Task<Offset> AnimateScrollBy(Scrollable2DState& state, Offset delta, anim::SpecPtr spec) {
        Offset consumed;
        co_await state.Scroll([&](const Scrollable2DState::Scroll2DScope& scope) -> rt::Task<> {
            anim::Animatable animation(anim::Vec{}, 2);
            co_await animation.AnimateTo(anim::Vec{ delta.x, delta.y, 0, 0 }, std::move(spec), {}, [&](const anim::Vec& position) {
                consumed = consumed + scope.ScrollBy(Offset{ position[0], position[1] } - consumed);
            });
        });
        co_return consumed;
    }

    namespace {
        // Scrollable2DNode's scrolling logic: deltas in drag direction (the state gets them
        // reversed unless reverseDirection).
        struct Logic2D final : NestedScrollConnection {
            Scrollable2DState* state = nullptr;
            std::weak_ptr<const char> stateAlive;
            bool reverse = false, enabled = true;
            std::shared_ptr<OverscrollEffect> overscroll;
            FlingBehavior flingBehavior;
            NestedScrollNode* node = nullptr;
            float density = 1, friction = 0.015f;
            rt::Job flingJob;
            std::optional<Scroll2DMutation> drag;

            bool Dragging() const { return drag && drag->Current(); }

            Offset Reverse(Offset o) const { return reverse ? o : Offset{ -o.x, -o.y }; }
            Offset Dispatch(Offset delta, NestedScrollSource src) {
                if (overscroll) return overscroll->ApplyToScroll(delta, src, [this, src](Offset d) { return DispatchNested(d, src); });
                return DispatchNested(delta, src);
            }
            Offset DispatchNested(Offset delta, NestedScrollSource src) {
                const Offset pre = node ? node->DispatchPreScroll(delta, src) : Offset{};
                const Offset left = delta - pre;
                const Offset self = Reverse(state->ConsumeScrollDelta(Reverse(left)));
                if (node) node->DispatchOnScrollChanged(self);
                const Offset post = node ? node->DispatchPostScroll(self, left - self, src) : Offset{};
                return pre + self + post;
            }
            Offset OnPostScroll(Offset, Offset available, NestedScrollSource) override {
                if (!enabled || stateAlive.expired() || state->IsScrollInProgress()) return {};
                return Reverse(state->ConsumeScrollDelta(Reverse(available)));
            }
            rt::Task<Offset> OnPostFling(Offset, Offset available) override {
                if (!enabled || stateAlive.expired() || !state->CanStartScroll(MutatePriority::Default)) co_return Offset{};
                if (!flingJob.Active()) StartFling(available);
                co_return available;
            }
            void StopFling() { flingJob.Cancel(); }
            void StartFling(Offset velocity) { flingJob = rt::Launch(rt::Dispatcher::Main(), Fling(velocity)); }

            rt::Task<> Fling(Offset velocity) {
                if (stateAlive.expired()) co_return;
                Scroll2DMutation mutation(*state, MutatePriority::Default, co_await detail::MutationJob{});
                if (!mutation.Current()) co_return;
                const Offset relaxed = overscroll ? overscroll->ConsumePreFling(velocity) : Offset{};
                velocity = velocity - relaxed;
                const Offset pre = node ? co_await node->DispatchPreFling(velocity) : Offset{};
                const Offset available = velocity - pre;
                // Scrollable2D.doFlingAnimation: decay the speed and project each step onto
                // the release direction. The scalar behavior sees the magnitude consumed.
                const float speed = std::hypot(available.x, available.y);
                const Offset direction = speed > 0 && std::isfinite(speed) ? available / speed : Offset{};
                auto scrollBy = [this, &mutation, direction](float pixels) {
                    if (!mutation.Current() || !std::isfinite(pixels)) return 0.0f;
                    const Offset used = Dispatch(direction * std::abs(pixels), NestedScrollSource::SideEffect);
                    return std::hypot(used.x, used.y);
                };
                float remaining = speed;
                if (auto behavior = flingBehavior) {
                    remaining = co_await behavior(scrollBy, speed);
                } else if (speed > 1 && std::isfinite(speed)) {
                    anim::Animatable a(0.0f);
                    float last = 0;
                    auto decay = std::make_shared<anim::SplineDecay>(density, friction);
                    const auto result = co_await a.AnimateDecay(speed, decay, [&](float value) {
                        const float delta = value - last;
                        last = value;
                        if (std::abs(delta - scrollBy(delta)) > 0.5f) a.Stop();
                    });
                    remaining = result.endVelocity[0];
                }
                if (!mutation.Current()) co_return;
                Offset left = std::isfinite(remaining) ? direction * std::abs(remaining) : Offset{};
                if (node) left = left - co_await node->DispatchPostFling(available - left, left);
                if (mutation.Current() && overscroll) overscroll->AbsorbPostFling(left);
            }
        };

        struct NestedParams2D { std::shared_ptr<Logic2D> logic; bool operator==(const NestedParams2D& o) const { return logic == o.logic; } };
        struct NestedNode2D final : NestedScrollNode {
            NestedParams2D params;
            explicit NestedNode2D(NestedParams2D p) : params(std::move(p)) { Apply(); }
            void OnParamsChanged() { Apply(); }
            void Apply() { connection = params.logic.get(); params.logic->node = this; }
            bool IsScrollableContainer() const override { return true; }
            void OnAttach() override { params.logic->node = this; }
            void OnDetach() override { if (params.logic->node == this) params.logic->node = nullptr; params.logic->StopFling(); }
        };
    }

    Modifier Scrollable2D(Modifier m, Scrollable2DState& state, Scrollable2DOptions options) {
        auto logic = std::make_shared<Logic2D>();
        if (auto* c = rt::Composition::Current()) logic = c->Remember<std::shared_ptr<Logic2D>>([&] { return logic; }, {}, rt::Key(std::int64_t(reinterpret_cast<std::uintptr_t>(&state))));   // by the state: not by order
        if (logic->state != &state || !options.enabled) logic->StopFling();
        logic->state = &state;
        logic->stateAlive = state.AliveToken();
        logic->enabled = options.enabled;
        logic->reverse = options.reverseDirection;
        logic->overscroll = options.overscroll;
        logic->flingBehavior = std::move(options.flingBehavior);
        m = m.With<NestedNode2D>(NestedParams2D{ logic });
        detail::DragGestureCallbacks drag;
        drag.allowMouse = false;
        drag.startImmediately = [logic] {
            return !logic->stateAlive.expired() &&
                (logic->state->IsScrollInProgress() || (logic->overscroll && logic->overscroll->IsInProgress()));
        };
        drag.onStart = [logic](Offset, Density density, const ViewConfiguration& config) {
            logic->density = density.density;
            logic->friction = config.scrollFriction;
            if (!logic->stateAlive.expired()) logic->drag.emplace(*logic->state, MutatePriority::UserInput);
        };
        drag.onDelta = [logic](Offset d) {
            if (logic->Dragging()) logic->Dispatch(d, NestedScrollSource::UserInput);
        };
        drag.onStop = [logic](Offset v) {
            const bool dragging = logic->Dragging();
            logic->drag.reset();
            if (dragging) logic->StartFling(v);
        };
        drag.onReset = [logic] { logic->drag.reset(); };
        return detail::DragGesture(std::move(m), rt::Keys(reinterpret_cast<std::uintptr_t>(&state), options.reverseDirection),
                                   std::nullopt, options.enabled, std::move(options.interactionSource), std::move(drag));
    }

}
