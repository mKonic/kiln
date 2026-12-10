#include "kiln/foundation/DragGesture.h"
#include "kiln/ui/VelocityTracker.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace kiln::foundation::detail {
    namespace {
        struct DragBinding {
            rt::Keys keys;
            std::optional<Orientation> orientation;
            bool enabled;
            std::shared_ptr<MutableInteractionSource> source;
            bool operator==(const DragBinding&) const = default;
        };

        struct DragParams {
            DragBinding binding;
            std::shared_ptr<const DragGestureCallbacks> callbacks;
            bool operator==(const DragParams&) const = default;
        };

        class DragGestureNode final : public ModifierNode, public PointerInputModifier, public TraversableNode {
        public:
            DragParams params;
            explicit DragGestureNode(DragParams p) : params(std::move(p)), m_Binding(params.binding) {}
            void OnParamsChanged() {
                if (m_Binding == params.binding) return;
                Reset();
                m_Binding = params.binding;
            }

            PointerInputModifier* AsPointerInput() override { return this; }
            TraversableNode* AsTraversable() override { return this; }
            const void* TraverseKey() const override { return &kDragKey; }
            void OnDetach() override { Reset(); }
            void OnViewConfigurationChange() override { Reset(); }
            void OnCancelPointerInput() override { Reset(true); }

            void OnPointerEvent(PointerEvent& event, PointerEventPass pass, IntSize) override {
                if (!m_Binding.enabled) return;
                if (m_Active && params.callbacks->ownsDrag && !params.callbacks->ownsDrag()) Reset(true);
                if (pass == PointerEventPass::Main) {
                    // Track each finger in window coordinates, including its history before it
                    // takes over the drag. Never fit a velocity across two fingers' positions.
                    for (const auto& c : event.changes) {
                        if (!c.pressed && !c.previousPressed) continue;
                        auto it = FindTracker(c.id);
                        if (it == m_Trackers.end()) it = m_Trackers.emplace(it, c.id, VelocityTracker{});
                        it->second.AddPointerInputChange(c);
                    }
                }
                switch (m_Phase) {
                    case Phase::Down: AwaitDown(event, pass); break;
                    case Phase::Slop: AwaitSlop(event, pass); break;
                    case Phase::Pickup: AwaitPickup(event, pass); break;
                    case Phase::Dragging: Drag(event, pass); break;
                }
                if (pass == PointerEventPass::Main) {
                    for (const auto& c : event.changes) {
                        if (!c.ChangedToUpIgnoreConsumed()) continue;
                        auto it = FindTracker(c.id);
                        if (it != m_Trackers.end()) m_Trackers.erase(it);
                    }
                }
            }

        private:
            enum class Phase { Down, Slop, Pickup, Dragging };
            using Trackers = std::vector<std::pair<std::int64_t, VelocityTracker>>;
            inline static const char kDragKey = 0;

            const ViewConfiguration& Config() const { return Owner()->GetOwner()->Config(); }
            Trackers::iterator FindTracker(std::int64_t id) {
                return std::find_if(m_Trackers.begin(), m_Trackers.end(), [id](const auto& pair) { return pair.first == id; });
            }

            void Cancel(bool notify) {
                auto reset = std::move(m_ResetActive);
                if (m_Interaction) m_Binding.source->Cancel(Interaction::Kind::Drag, std::exchange(m_Interaction, 0));
                if (!std::exchange(m_Active, false)) return;
                if (reset) reset();
                if (notify && params.callbacks->onCancel) params.callbacks->onCancel();
            }

            void AwaitNextDown() {
                m_Phase = Phase::Down;
                m_SawInitialDown = m_Immediate = m_ConsumedOnInitial = m_VerifyFinal = false;
                m_Total = m_DragAccumulator = {};
            }

            void Reset(bool notify = false) {
                Cancel(notify);
                AwaitNextDown();
                m_Trackers.clear();
            }

            void Start(Offset at, Offset delta) {
                m_Phase = Phase::Dragging;
                m_Active = true;
                m_ResetActive = params.callbacks->onReset;
                if (m_Binding.source) m_Interaction = m_Binding.source->Start(Interaction::Kind::Drag, at);
                if (params.callbacks->onStart) params.callbacks->onStart(at, Owner()->GetOwner()->GetDensity(), Config());
                if (params.callbacks->onDelta) params.callbacks->onDelta(delta);
            }

            bool CanStart() const { return !params.callbacks->canStart || params.callbacks->canStart(); }

            void AwaitDown(PointerEvent& e, PointerEventPass pass) {
                if (pass == PointerEventPass::Final || !CanStart()) return;
                // Hover pointers may coexist with the new touch; already pressed pointers may not.
                PointerInputChange* down = nullptr;
                for (auto& c : e.changes) {
                    if (!c.pressed) continue;
                    if (!c.ChangedToDownIgnoreConsumed()) return;
                    if (!down) down = &c;
                }
                if (!down || (!params.callbacks->allowMouse && down->type == PointerType::Mouse)) return;
                if (pass == PointerEventPass::Initial) {
                    m_SawInitialDown = true;
                    const auto& immediate = params.callbacks->startImmediately;
                    m_Immediate = immediate && immediate();
                    if (m_Immediate) down->Consume();
                    return;
                }
                m_Id = down->id;
                m_DownAt = down->position;
                if (m_Immediate) Start(m_DownAt, {});
                else m_Phase = Phase::Slop;
            }

            static PointerInputChange* FirstPressed(PointerEvent& e) {
                auto it = std::find_if(e.changes.begin(), e.changes.end(), [](const auto& c) { return c.pressed; });
                return it == e.changes.end() ? nullptr : &*it;
            }

            PointerInputChange* Tracked(PointerEvent& e) const {
                auto it = std::find_if(e.changes.begin(), e.changes.end(), [this](const auto& c) { return c.id == m_Id; });
                return it == e.changes.end() ? nullptr : &*it;
            }

            bool Waiting() const {
                return m_Binding.enabled && CanStart() && (m_Phase == Phase::Slop || m_Phase == Phase::Pickup ||
                                             (m_Phase == Phase::Down && m_SawInitialDown));
            }

            bool YieldToAncestor() const {
                if (!m_Binding.orientation) return false;   // 2D children always align
                // Draggable.kt: horizontal aligns through 30 degrees; vertical above it.
                const float angle = std::atan2(std::abs(m_DragAccumulator.y), std::abs(m_DragAccumulator.x)) *
                                    (180.0f / std::numbers::pi_v<float>);
                const Orientation aligned = angle <= 30.0f ? Orientation::Horizontal : Orientation::Vertical;
                if (aligned == *m_Binding.orientation) return false;
                bool yield = false;
                TraverseAncestors<DragGestureNode>(*this, [&](const DragGestureNode& parent) {
                    yield = parent.Waiting() && parent.m_Binding.orientation == aligned;
                    return !yield;
                });
                return yield;
            }

            std::optional<Offset> AfterSlop(float slop) const {
                if (m_Binding.orientation) {
                    const bool vertical = *m_Binding.orientation == Orientation::Vertical;
                    const float axis = vertical ? m_Total.y : m_Total.x;
                    if (std::abs(axis) < slop || axis == 0) return std::nullopt;
                    const float over = axis - std::copysign(slop, axis);
                    return vertical ? Offset{ m_Total.x, over } : Offset{ over, m_Total.y };
                }
                const float distance = std::hypot(m_Total.x, m_Total.y);
                if (distance < slop || distance == 0) return std::nullopt;
                return m_Total * ((distance - slop) / distance);
            }

            void AwaitSlop(PointerEvent& e, PointerEventPass pass) {
                if (pass == PointerEventPass::Initial) return;
                auto* c = Tracked(e);
                if (!c) {
                    c = FirstPressed(e);
                    if (!c) { AwaitNextDown(); return; }
                    m_Id = c->id;
                }
                if (pass == PointerEventPass::Final && !std::exchange(m_VerifyFinal, false)) return;
                // Children may consume in Main before us, ancestors in Main after us or in Final.
                if (c->IsConsumed()) { m_Phase = Phase::Pickup; return; }
                if (pass == PointerEventPass::Final) return;
                if (c->ChangedToUpIgnoreConsumed()) {
                    if (auto* other = FirstPressed(e)) m_Id = other->id;
                    else AwaitNextDown();
                    return;
                }
                const Offset delta = c->PositionChange();
                m_Total = m_Total + delta;
                m_DragAccumulator = m_DragAccumulator + delta;
                const auto over = AfterSlop(PointerSlop(Config(), c->type));
                if (!over || !CanStart() || YieldToAncestor()) {
                    m_VerifyFinal = true;
                    return;
                }
                c->Consume();
                Start(c->position - *over, *over);
            }

            void AwaitPickup(PointerEvent& e, PointerEventPass pass) {
                if (pass != PointerEventPass::Final) return;
                if (!FirstPressed(e)) { AwaitNextDown(); return; }
                if (std::any_of(e.changes.begin(), e.changes.end(), [](const auto& c) { return c.IsConsumed(); })) return;
                // The next event can cross slop from the original down, not just the movement
                // since the previous consumer let go of the gesture.
                m_Total = e.changes.front().position - m_DownAt;
                m_VerifyFinal = false;
                m_Phase = Phase::Slop;
            }

            void Drag(PointerEvent& e, PointerEventPass pass) {
                auto* c = Tracked(e);
                if (!c) return;
                if (pass == PointerEventPass::Initial && m_Immediate && !c->IsConsumed()) {
                    c->Consume();
                    m_ConsumedOnInitial = true;
                }
                if (pass != PointerEventPass::Main) return;
                const bool consumedOnInitial = std::exchange(m_ConsumedOnInitial, false);
                const bool consumedByOther = c->IsConsumed() && !consumedOnInitial;
                if (c->ChangedToUpIgnoreConsumed()) {
                    if (auto* other = FirstPressed(e)) { m_Id = other->id; return; }
                    if (consumedByOther) Cancel(true);
                    else if (std::exchange(m_Active, false)) {
                        if (m_Interaction) m_Binding.source->End(Interaction::Kind::Drag, std::exchange(m_Interaction, 0));
                        m_ResetActive = nullptr;
                        const auto tracker = FindTracker(c->id);
                        const float max = Config().maximumFlingVelocity;
                        const Offset v = tracker == m_Trackers.end() ? Offset{} : tracker->second.CalculateVelocity({ max, max });
                        if (params.callbacks->onStop) params.callbacks->onStop(v);
                    }
                    AwaitNextDown();
                } else if (consumedByOther) {
                    Cancel(true);
                } else {
                    if (m_Active && params.callbacks->onDelta) params.callbacks->onDelta(c->PositionChangeIgnoreConsumed());
                    c->Consume();
                }
            }

            DragBinding m_Binding;
            Phase m_Phase = Phase::Down;
            bool m_SawInitialDown = false, m_Immediate = false, m_ConsumedOnInitial = false;
            bool m_VerifyFinal = false, m_Active = false;
            std::int64_t m_Id = 0;
            Offset m_DownAt, m_Total, m_DragAccumulator;
            Trackers m_Trackers;
            std::uint64_t m_Interaction = 0;
            kiln::Function<void()> m_ResetActive;
        };
    }

    Modifier DragGesture(Modifier m, rt::Keys keys, std::optional<Orientation> orientation, bool enabled,
                         std::shared_ptr<MutableInteractionSource> source, DragGestureCallbacks callbacks) {
        return m.With<DragGestureNode>(DragParams{
            { std::move(keys), orientation, enabled, std::move(source) },
            std::make_shared<const DragGestureCallbacks>(std::move(callbacks))
        });
    }
}
