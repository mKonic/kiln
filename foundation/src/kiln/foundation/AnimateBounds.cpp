#include "kiln/foundation/AnimateBounds.h"
#include "kiln/foundation/detail/LookaheadAnimationVisualDebugHelper.h"

#include "kiln/animation/Animatable.h"
#include "kiln/runtime/State.h"
#include "kiln/runtime/Task.h"

#include <memory>
#include <optional>
#include <vector>

namespace kiln::foundation {

    using ui::Constraints;
    using ui::IntSize;
    using ui::LayoutCoordinates;
    using ui::Offset;
    using ui::Rect;
    using ui::Size;

    namespace {
        anim::Vec ToVec(const Rect& r) { return { r.left, r.top, r.right, r.bottom }; }
        Rect FromVec(const anim::Vec& v) { return { v[0], v[1], v[2], v[3] }; }
        // Offset.round: each component rounded half up (fastRoundToInt).
        ui::IntOffset Round(Offset o) { return { ui::RoundJava(o.x), ui::RoundJava(o.y) }; }
        Rect RectOf(Offset topLeft, Size size) { return { topLeft.x, topLeft.y, topLeft.x + size.width, topLeft.y + size.height }; }

        // DefaultBoundsTransform: spring(NoBouncy, MediumLow, Rect.VisibilityThreshold (1 px)).
        anim::SpecPtr DefaultBoundsSpec() {
            static const anim::SpecPtr spec = anim::Spring(anim::spring::DampingRatioNoBouncy, anim::spring::StiffnessMediumLow, 1.0f);
            return spec;
        }

        rt::Task<> AnimateRect(anim::Animatable* a, anim::Vec target, anim::SpecPtr spec) { co_await a->AnimateTo(target, std::move(spec)); }

        // BoundsTransformDeferredAnimation: the target bounds come from the lookahead pass (size at
        // the measurement check, offset at the placement check); a change of either, once both are
        // known, starts an animation from the current bounds.
        class DeferredBoundsAnimation {
        public:
            void UpdateTargetSize(Size size) {
                if (m_TargetSize.Specified() && !(ui::RoundToIntSize(size) == ui::RoundToIntSize(m_TargetSize))) m_Pending = true;
                m_TargetSize = size;
                if (!currentSize.Specified()) currentSize = size;
            }
            std::optional<Rect> CurrentBounds() const {
                if (m_CurrentPosition.Specified() && currentSize.Specified()) return RectOf(m_CurrentPosition, currentSize);
                return std::nullopt;
            }
            void UpdateCurrentBounds(Offset position, Size size) { m_CurrentPosition = position; currentSize = size; }
            bool IsIdle() const { return !m_Pending && !(m_Animatable && m_Animatable->IsRunning()); }
            std::optional<Rect> Value() const { return IsIdle() ? std::nullopt : m_AnimatedValue.Get(); }

            void UpdateTargetOffsetAndAnimate(const ui::LookaheadScope& scope, ui::PlacementScope& place, bool parentsDirty,
                                              bool includeMotionFrameOfReference, const BoundsTransform& transform) {
                const auto coordinates = place.Coordinates();
                if (!coordinates) return;
                const LayoutCoordinates scopeCoordinates = scope.LookaheadScopeCoordinates(place);
                const LayoutCoordinates scopeLookahead = scope.ToLookaheadCoordinates(scopeCoordinates);
                Offset delta{};
                if (!includeMotionFrameOfReference && parentsDirty) {
                    // The offsets the motion frame of reference (scrolling) places between here and
                    // the scope, tracked so the target follows them without animating.
                    std::size_t index = 0;
                    std::optional<LayoutCoordinates> current = *coordinates;
                    while (current && !(scope.ToLookaheadCoordinates(*current) == scopeLookahead)) {
                        if (current->IntroducesMotionFrameOfReference()) {
                            if (m_Parents.size() == index) {
                                m_Parents.push_back(*current);
                                delta = delta + current->PositionInParent();
                            } else if (!(m_Parents[index] == *current)) {
                                delta = delta - m_Parents[index].PositionInParent();
                                m_Parents[index] = *current;
                                delta = delta + current->PositionInParent();
                            }
                            ++index;
                        }
                        current = current->ParentCoordinates();
                    }
                    while (m_Parents.size() > index) {
                        delta = delta - m_Parents.back().PositionInParent();
                        m_Parents.pop_back();
                    }
                }
                m_AdditionalOffset = m_AdditionalOffset + delta;
                const Offset target = scope.LocalLookaheadPositionOf(scopeCoordinates, *coordinates, {}, includeMotionFrameOfReference);
                UpdateTargetOffset(target + m_AdditionalOffset);
                const Rect animated = Animate(transform).Translate(-m_AdditionalOffset);
                if (m_AnimatedValue.Peek() != std::optional(animated)) m_AnimatedValue.Set(animated);
            }

            std::unique_ptr<detail::LookaheadAnimationVisualDebugHelper> debug;
            Rect TargetBounds() const { return RectOf(m_TargetOffset - m_AdditionalOffset, m_TargetSize); }
            void Cancel() { m_Job.Cancel(); }
            Size currentSize = Size::Unspecified();

        private:
            void UpdateTargetOffset(Offset offset) {
                if (m_TargetOffset.Specified() && !(Round(offset) == Round(m_TargetOffset))) m_Pending = true;
                m_TargetOffset = offset;
                if (!m_CurrentPosition.Specified()) m_CurrentPosition = offset;
            }
            Rect Animate(const BoundsTransform& transform) {
                if (m_TargetOffset.Specified() && m_TargetSize.Specified()) {
                    // Created on the first pass, whose lookahead bounds are where an animation will
                    // start from; the first pass itself does not animate.
                    const Rect target = RectOf(m_TargetOffset, m_TargetSize);
                    if (!m_Animatable) m_Animatable = std::make_unique<anim::Animatable>(ToVec(target), 4);
                    if (m_Pending) {
                        m_Pending = false;
                        const Rect from = CurrentBounds().value_or(target);
                        anim::SpecPtr spec = transform ? transform(from, target) : DefaultBoundsSpec();
                        if (debug) debug->CalculatePath(spec, from, target, m_Animatable->Velocity());
                        // Starts at once (Launch runs to the first suspension), so IsIdle is accurate
                        // for the approach checks that follow.
                        m_Job = rt::Launch(rt::Dispatcher::Main(), AnimateRect(m_Animatable.get(), ToVec(target), std::move(spec)));
                    }
                }
                return m_Animatable ? FromVec(m_Animatable->Value()) : Rect{};
            }

            std::unique_ptr<anim::Animatable> m_Animatable;
            Size m_TargetSize = Size::Unspecified();
            Offset m_TargetOffset = Offset::Unspecified();
            Offset m_CurrentPosition = Offset::Unspecified();
            bool m_Pending = false;
            rt::State<std::optional<Rect>> m_AnimatedValue{ std::nullopt };
            std::vector<LayoutCoordinates> m_Parents;
            Offset m_AdditionalOffset{};
            rt::Job m_Job;
        };

        struct BoundsAnimationParams {
            const ui::LookaheadScope* scope;
            BoundsTransform transform;
            bool inner;   // measures what it wraps at the animated size (the target layout)
            bool animateMotionFrameOfReference;
            bool operator==(const BoundsAnimationParams&) const { return false; }   // the transform is a closure
        };

        // BoundsAnimationModifierNode.
        struct BoundsAnimationNode final : ui::ModifierNode, ui::ApproachLayoutModifier, ui::DrawModifier {
            BoundsAnimationParams params;
            DeferredBoundsAnimation bounds;
            bool parentsDirty = true;
            explicit BoundsAnimationNode(BoundsAnimationParams p) : params(std::move(p)) {}
            void OnParamsChanged() {}
            void OnAttach() override { parentsDirty = true; }
            void OnDetach() override { bounds.Cancel(); }
            ui::LayoutModifier* AsLayout() override { return this; }

            ui::DrawModifier* AsDraw() override { return params.inner ? this : nullptr; }
            Offset childOffset;
            Size childSize;
            void Draw(ui::ContentDrawScope& s) override {
                s.DrawContent();
                const auto& config = detail::VisualDebugConfig(*this);
                if (!config.isEnabled || !bounds.debug) return;
                const auto id = Owner()->CompositeKeyHash();
                const auto label = config.showKeyLabels ? std::to_string(id) : std::string{};
                s.Save();
                s.Translate(childOffset);
                if (auto current = bounds.Value()) {
                    // Draw the border around the actual measured content. The animation may
                    // already have advanced by the time placement reads its offset.
                    const Rect placed = RectOf({ current->left, current->top }, childSize);
                    bounds.debug->DrawActive(s, *this, placed, bounds.TargetBounds(), id, label);
                } else bounds.debug->DrawInactive(s, *this, childSize, label);
                s.Restore();
            }

            bool IsMeasurementApproachInProgress(IntSize lookaheadSize) override {
                bounds.UpdateTargetSize({ float(lookaheadSize.width), float(lookaheadSize.height) });
                return !bounds.IsIdle();
            }
            bool IsPlacementApproachInProgress(ui::PlacementScope& place, const LayoutCoordinates&) override {
                if (params.inner) {
                    if (!detail::VisualDebugConfig(*this).isEnabled) bounds.debug.reset();
                    else if (!bounds.debug) bounds.debug = std::make_unique<detail::LookaheadAnimationVisualDebugHelper>();
                }
                bounds.UpdateTargetOffsetAndAnimate(*params.scope, place, parentsDirty, params.animateMotionFrameOfReference, params.transform);
                parentsDirty = params.animateMotionFrameOfReference;
                return !bounds.IsIdle();
            }
            ui::MeasureResult ApproachMeasure(ui::ApproachMeasureScope& s, ui::Measurable& m, const Constraints& c) override {
                // No animated value on the first frame (the bounds are known at placement), nor
                // when measured for intrinsics before the approach check: the current size.
                const Size fallback = bounds.currentSize.Specified()
                                          ? bounds.currentSize
                                          : Size{ float(s.lookaheadSize.width), float(s.lookaheadSize.height) };
                const auto value = bounds.Value();
                const IntSize animated = ui::RoundToIntSize(value ? value->GetSize() : fallback);
                const Constraints chosen = params.inner ? Constraints::Fixed(animated.width, animated.height) : c;
                ui::Placeable& p = m.Measure(chosen);
                // Kept within the chosen constraints so the parent does not centre a non-conforming
                // size (which it might not animate).
                const IntSize size = chosen.Constrain(animated);
                return s.Layout(size.width, size.height, [this, &p](ui::PlacementScope& place) {
                    const auto animatedBounds = bounds.Value();
                    std::optional<Offset> positionInScope;
                    if (const auto coordinates = place.Coordinates())
                        positionInScope = params.scope->LookaheadScopeCoordinates(place).LocalPositionOf(*coordinates, {}, params.animateMotionFrameOfReference);
                    Offset topLeft{};
                    if (animatedBounds) {
                        bounds.UpdateCurrentBounds({ animatedBounds->left, animatedBounds->top }, animatedBounds->GetSize());
                        topLeft = { animatedBounds->left, animatedBounds->top };
                    } else if (const auto current = bounds.CurrentBounds()) {
                        topLeft = { current->left, current->top };
                    }
                    const Offset at = positionInScope ? topLeft - *positionInScope : Offset{};
                    const auto offset = Round(at);
                    childOffset = { float(offset.x), float(offset.y) };
                    childSize = { float(p.Width()), float(p.Height()) };
                    place.Place(p, offset.x, offset.y);
                });
            }
        };
    }

    ui::Modifier AnimateBounds(ui::Modifier m, const ui::LookaheadScope& lookaheadScope, ui::Modifier modifier, BoundsTransform boundsTransform,
                               bool animateMotionFrameOfReference) {
        // Outer: measured with the original constraints (its layout is still the animated size);
        // inner: what follows `modifier` gets the animated size as fixed constraints.
        return m.With<BoundsAnimationNode>(BoundsAnimationParams{ &lookaheadScope, boundsTransform, false, animateMotionFrameOfReference })
            .Then(modifier)
            .With<BoundsAnimationNode>(BoundsAnimationParams{ &lookaheadScope, std::move(boundsTransform), true, animateMotionFrameOfReference });
    }

}
