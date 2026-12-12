#pragma once

// SharedMutableTransformState (animation DeferredEnterExitTransition.kt): the hand-set
// transform of a deferred AnimatedVisibility / AnimatedContent, its catch-up and its hand-off to
// the transition's animations. Internal; in a header for its tests.

#include "kiln/foundation/AnimatedVisibility.h"
#include "kiln/Function.h"
#include "kiln/animation/Animatable.h"
#include "kiln/runtime/Task.h"
#include "kiln/ui/ColorSpace.h"
#include "kiln/ui/VelocityTracker.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>

namespace kiln::foundation::detail {

    using namespace ui;

        // --- SharedMutableTransformState (DeferredEnterExitTransition.kt) ----------------------

        enum class MutationPhase : std::uint8_t { Idle, MutatingPendingCatchUp, MutatingCatchingUp, Mutating, Handoff };

        inline anim::Vec OklabVec(Color c) { const auto v = ui::ToOklab(c); return { v[0], v[1], v[2], v[3] }; }
        inline Color FromVec(const anim::Vec& v) { return ui::FromOklab({ v[0], v[1], v[2], v[3] }); }
        // testTimeSource (@VisibleForTesting): when set, the clock the velocity samples use.
        inline kiln::Function<std::int64_t()>& TestTimeSource() { static kiln::Function<std::int64_t()> source; return source; }
        inline std::int64_t NowMillis() {
            if (TestTimeSource()) return TestTimeSource()();
            return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }

        class SharedMutableTransformState final : public detail::SharedTransformView {
        public:
            float ActiveScale() const override { return transformScope.ScaleMutated() ? transformScope.Scale() : 1.0f; }
            IntOffset ActiveOffset() const override { return transformScope.OffsetMutated() ? transformScope.Offset() : IntOffset{}; }
            TransformOrigin ActiveTransformOrigin() const override { return transformScope.OriginMutated() ? transformScope.GetTransformOrigin() : TransformOrigin::Center(); }
            float LastManualScale() const override { return lastManualScale; }
            IntOffset LastManualSlide() const override { return lastManualSlide; }
            TransformOrigin LastTransformOriginValue() const override { return lastTransformOrigin; }
            std::optional<float> ScaleHandoffVelocityValue() const override { return scaleHandoffVelocity; }
            std::optional<ui::Offset> SlideHandoffVelocityValue() const override { return slideHandoffVelocity; }
            float SharedElementProgressHandoffVelocityValue() const override { return sharedElementProgressHandoffVelocity; }
            float ResolveSharedElementProgressValue() override { return ResolveSharedElementProgress(); }
            bool ObserveMutating() const override {
                const MutationPhase p = mutationPhase.Get();
                return p == MutationPhase::MutatingPendingCatchUp || p == MutationPhase::MutatingCatchingUp || p == MutationPhase::Mutating;
            }
            float lastManualScale = 1;
            IntOffset lastManualSlide{};
            rt::State<MutationPhase> mutationPhase{ MutationPhase::Idle };
            TransformScope transformScope;
            std::shared_ptr<MutableTransform> mutableData, lastMutableData;

            bool IsMutating() const override {
                const MutationPhase p = mutationPhase.Peek();
                return p == MutationPhase::MutatingPendingCatchUp || p == MutationPhase::MutatingCatchingUp || p == MutationPhase::Mutating;
            }
            bool IsHandoffActive() const override { return mutationPhase.Peek() == MutationPhase::Handoff; }

            void SetMutableData(std::shared_ptr<MutableTransform> v) {
                if (v) lastMutableData = v;
                mutableData = std::move(v);
            }

            void UpdateMutationState(bool isMutating, bool isSettled) {
                const MutationPhase current = mutationPhase.Peek();
                if (isMutating) {
                    if (current == MutationPhase::Idle || current == MutationPhase::Handoff) {
                        transformScope.Reset();
                        mutationPhase.Set(isSettled ? MutationPhase::Mutating : MutationPhase::MutatingPendingCatchUp);
                        ResetVelocityTracking();
                    }
                } else if (IsMutating()) {
                    mutationPhase.Set(MutationPhase::Handoff);
                    CalculateHandoffVelocities();
                }
            }

            float ResolveSharedElementProgress() {
                if (!mutableData || !mutableData->sharedElementProgressProvider) return 0;
                const float progress = std::clamp(mutableData->sharedElementProgressProvider(), 0.0f, 1.0f);
                if (IsMutating()) {
                    m_LastProgress = progress;
                    Track(m_ProgressTracker, m_LastProgressMillis, { progress, 0 });
                }
                return progress;
            }

            // The values last shown, and those the transition had when the phase began.
            Color lastVeil = Color::Transparent();
            float lastAlpha = 1, lastScale = 1;
            TransformOrigin lastTransformOrigin;
            IntOffset lastSlide{};
            float activeTransitionAlpha = 1, activeTransitionScale = 1;
            IntOffset activeTransitionSlide{};
            Color activeTransitionVeil = Color::Transparent();
            TransformOrigin activeTransitionTransformOrigin;
            float initialManualAlpha = 1, initialManualScale = 1;
            IntOffset initialManualSlide{};
            Color initialManualVeil = Color::Transparent();
            TransformOrigin initialManualTransformOrigin;
            anim::Animatable catchUpAlpha{ 1.0f }, catchUpScale{ 1.0f };
            anim::Animatable catchUpSlide{ anim::Vec{}, 2 }, catchUpVeil{ OklabVec(Color::Transparent()), 4 };
            anim::Animatable catchUpTransformOrigin{ anim::Vec{ 0.5f, 0.5f, 0, 0 }, 2 };
            std::optional<float> scaleHandoffVelocity;
            std::optional<ui::Offset> slideHandoffVelocity;
            float sharedElementProgressHandoffVelocity = 0;

            // startCatchUp: an interrupted transition catches up with the hand-set values with
            // springs, the hand-set changes applied on top.
            static rt::Task<> StartCatchUp(std::shared_ptr<SharedMutableTransformState> self) {
                auto& s = *self;
                const float initialAlpha = s.activeTransitionAlpha, initialScale = s.activeTransitionScale;
                const IntOffset initialSlide = s.activeTransitionSlide;
                const Color initialVeil = s.activeTransitionVeil;
                const TransformOrigin initialOrigin = s.activeTransitionTransformOrigin;
                s.initialManualAlpha = s.transformScope.Alpha();
                s.initialManualScale = s.transformScope.Scale();
                s.initialManualSlide = s.transformScope.Offset();
                s.initialManualVeil = s.transformScope.VeilMutated() ? s.transformScope.Veil() : initialVeil.WithAlpha(0);
                s.initialManualTransformOrigin = s.transformScope.GetTransformOrigin();
                s.catchUpAlpha.SnapTo(initialAlpha);
                s.catchUpScale.SnapTo(initialScale);
                s.catchUpSlide.SnapTo(anim::Vec{ float(initialSlide.x), float(initialSlide.y), 0, 0 });
                s.catchUpVeil.SnapTo(OklabVec(initialVeil));
                s.catchUpTransformOrigin.SnapTo(anim::Vec{ initialOrigin.pivotFractionX, initialOrigin.pivotFractionY, 0, 0 });
                if (s.mutationPhase.Peek() != MutationPhase::MutatingPendingCatchUp) co_return;
                s.mutationPhase.Set(MutationPhase::MutatingCatchingUp);
                std::vector<rt::Job> jobs;
                auto run = [](anim::Animatable* a, anim::Vec to) -> rt::Task<> { co_await a->AnimateTo(to); };
                if (initialAlpha != s.initialManualAlpha) jobs.push_back(rt::Launch(rt::Dispatcher::Main(), run(&s.catchUpAlpha, { s.initialManualAlpha, 0, 0, 0 })));
                if (initialScale != s.initialManualScale) jobs.push_back(rt::Launch(rt::Dispatcher::Main(), run(&s.catchUpScale, { s.initialManualScale, 0, 0, 0 })));
                if (!(initialSlide == s.initialManualSlide))
                    jobs.push_back(rt::Launch(rt::Dispatcher::Main(), run(&s.catchUpSlide, { float(s.initialManualSlide.x), float(s.initialManualSlide.y), 0, 0 })));
                if (!(initialVeil == s.initialManualVeil)) jobs.push_back(rt::Launch(rt::Dispatcher::Main(), run(&s.catchUpVeil, OklabVec(s.initialManualVeil))));
                if (!(initialOrigin == s.initialManualTransformOrigin))
                    jobs.push_back(rt::Launch(rt::Dispatcher::Main(), run(&s.catchUpTransformOrigin,
                                                                           { s.initialManualTransformOrigin.pivotFractionX, s.initialManualTransformOrigin.pivotFractionY, 0, 0 })));
                // coroutineScope { launch ... }: wait for every catch-up.
                while (std::any_of(jobs.begin(), jobs.end(), [](const rt::Job& j) { return !j.Done(); })) co_await rt::NextFrame();
                if (s.mutationPhase.Peek() == MutationPhase::MutatingCatchingUp) s.mutationPhase.Set(MutationPhase::Mutating);
            }

            bool HasBlock() const { return lastMutableData && lastMutableData->block; }
            std::optional<Color> VeilHandoffValue() const { return IsHandoffActive() ? std::optional(lastVeil) : std::nullopt; }
            std::optional<float> AlphaHandoffValue() const { return IsHandoffActive() ? std::optional(lastAlpha) : std::nullopt; }
            std::optional<float> ScaleHandoffValue() const { return IsHandoffActive() ? std::optional(lastScale) : std::nullopt; }
            std::optional<TransformOrigin> TransformOriginHandoffValue() const {
                return IsHandoffActive() ? std::optional(lastTransformOrigin) : std::nullopt;
            }
            std::optional<IntOffset> SlideHandoffValue() const { return IsHandoffActive() ? std::optional(lastSlide) : std::nullopt; }

            void EvaluateTransformBlock(IntSize fullSize) {
                if (IsMutating() && mutableData && mutableData->block) mutableData->block(transformScope, fullSize);
            }

            float CombinedAlpha(float transitionValue) {
                activeTransitionAlpha = transitionValue;
                const MutationPhase p = mutationPhase.Get();
                float combined = transitionValue;
                if (p == MutationPhase::MutatingCatchingUp && catchUpAlpha.IsRunning())
                    combined = catchUpAlpha.Float() + (transformScope.Alpha() - initialManualAlpha);
                else if (p == MutationPhase::MutatingCatchingUp || p == MutationPhase::Mutating) combined = transformScope.Alpha();
                if (IsMutating()) lastAlpha = combined;
                return combined;
            }

            float CombinedScale(float transitionValue) {
                activeTransitionScale = transitionValue;
                // Shared elements observe scale and origin. The container doesn't: placement
                // refreshes its layer explicitly after evaluating the gesture.
                bool mutated = false;
                float manual = 1;
                if (IsMutating()) rt::Observation::Untracked([&] {
                    mutated = transformScope.ScaleMutated();
                    if (mutated) manual = transformScope.Scale();
                });
                const MutationPhase p = mutationPhase.Get();
                float combined = transitionValue;
                if (p == MutationPhase::MutatingCatchingUp && catchUpScale.IsRunning())
                    combined = catchUpScale.Float() + (manual - initialManualScale);
                else if (p == MutationPhase::MutatingCatchingUp || p == MutationPhase::Mutating) combined = manual;
                if (IsMutating()) {
                    lastScale = combined;
                    lastManualScale = manual;
                    if (mutated) Track(m_ScaleTracker, m_LastScaleMillis, { combined, 0 });
                }
                return combined;
            }

            TransformOrigin CombinedTransformOrigin(TransformOrigin transitionValue) {
                activeTransitionTransformOrigin = transitionValue;
                const MutationPhase p = mutationPhase.Get();
                TransformOrigin combined = transitionValue;
                if (p == MutationPhase::MutatingCatchingUp && catchUpTransformOrigin.IsRunning()) {
                    const anim::Vec& v = catchUpTransformOrigin.Value();
                    combined = { v[0], v[1] };
                } else if (p == MutationPhase::MutatingCatchingUp || p == MutationPhase::Mutating) {
                    rt::Observation::Untracked([&] { combined = ActiveTransformOrigin(); });
                }
                if (IsMutating()) lastTransformOrigin = combined;
                return combined;
            }

            IntOffset CombinedSlide(IntOffset transitionValue) {
                activeTransitionSlide = transitionValue;
                const bool mutated = IsMutating() && transformScope.OffsetMutated();
                const MutationPhase p = mutationPhase.Get();
                IntOffset combined = transitionValue;
                if (p == MutationPhase::MutatingCatchingUp && catchUpSlide.IsRunning()) {
                    const anim::Vec& v = catchUpSlide.Value();
                    const IntOffset o = transformScope.Offset();
                    combined = { int(std::lround(v[0])) + (o.x - initialManualSlide.x), int(std::lround(v[1])) + (o.y - initialManualSlide.y) };
                } else if (p == MutationPhase::MutatingCatchingUp || p == MutationPhase::Mutating) {
                    combined = transformScope.Offset();
                }
                if (IsMutating()) {
                    lastSlide = combined;
                    lastManualSlide = mutated ? transformScope.Offset() : IntOffset{};
                    if (mutated) Track(m_OffsetTracker, m_LastSlideMillis, { float(combined.x), float(combined.y) });
                }
                return combined;
            }

            Color CombinedVeil(Color transitionValue) {
                activeTransitionVeil = transitionValue;
                const Color targetVeil = transformScope.VeilMutated() ? transformScope.Veil() : transitionValue.WithAlpha(0);
                const MutationPhase p = mutationPhase.Get();
                Color combined = transitionValue;
                if (p == MutationPhase::MutatingCatchingUp && catchUpVeil.IsRunning()) combined = FromVec(catchUpVeil.Value());
                else if (p == MutationPhase::MutatingCatchingUp || p == MutationPhase::Mutating) combined = targetVeil;
                if (IsMutating()) lastVeil = combined;
                return combined;
            }

            void Clear() {
                if (mutationPhase.Peek() != MutationPhase::Idle) mutationPhase.Set(MutationPhase::Idle);
                transformScope.Reset();
                lastVeil = Color::Transparent();
                lastAlpha = 1;
                lastScale = 1;
                lastTransformOrigin = TransformOrigin::Center();
                lastSlide = {};
                lastManualScale = 1;
                lastManualSlide = {};
                ResetVelocityTracking();
                lastMutableData.reset();
                mutableData.reset();
            }

            // getHandoffExit / getHandoffEnter: transitions that hold (exit) or start from (enter)
            // the last hand-set values of the properties the phase set.
            ExitTransition HandoffExit() const {
                ExitTransition t;
                if (!HasBlock() || !IsHandoffActive()) return t;
                if (transformScope.ScaleMutated()) t = t + ScaleOut(DefaultEnterExitSpring(), lastScale);
                if (transformScope.AlphaMutated()) t = t + FadeOut(DefaultEnterExitSpring(), lastAlpha);
                if (transformScope.OffsetMutated()) { const IntOffset o = lastSlide; t = t + SlideOut([o](IntSize) { return o; }); }
                if (transformScope.VeilMutated()) t = t + VeilOut(DefaultEnterExitSpring(), lastVeil, lastMutableData->veilMatchParentSize);
                return t;
            }
            EnterTransition HandoffEnter() const {
                EnterTransition t;
                if (!HasBlock() || !IsHandoffActive()) return t;
                if (transformScope.ScaleMutated()) t = t + ScaleIn(DefaultEnterExitSpring(), lastScale);
                if (transformScope.AlphaMutated()) t = t + FadeIn(DefaultEnterExitSpring(), lastAlpha);
                if (transformScope.OffsetMutated()) { const IntOffset o = lastSlide; t = t + SlideIn([o](IntSize) { return o; }); }
                if (transformScope.VeilMutated()) {
                    EnterTransition v;
                    v.config.veil = VeilConfig{ lastVeil, lastVeil.WithAlpha(0), DefaultEnterExitSpring(), lastMutableData->veilMatchParentSize };
                    t = t + v;
                }
                return t;
            }

        private:
            float m_LastProgress = 0;
            void ResetVelocityTracking() {
                m_ScaleTracker.Reset();
                m_OffsetTracker.Reset();
                m_ProgressTracker.Reset();
                m_LastScaleMillis = m_LastSlideMillis = m_LastProgressMillis = std::numeric_limits<std::int64_t>::min();
                m_LastProgress = 0;
                scaleHandoffVelocity.reset();
                slideHandoffVelocity.reset();
                sharedElementProgressHandoffVelocity = 0;
            }
            void CalculateHandoffVelocities() {
                // Preserve an explicit velocity. Drop inferred momentum after a pause, or
                // when a component is already within its resting visibility threshold.
                const auto now = NowMillis();
                auto recent = [now](std::int64_t t) { return t != std::numeric_limits<std::int64_t>::min() && now - t <= 40; };
                const float threshold = anim::SpringVisibilityThreshold(DefaultScaleSpring()).value_or(0);
                const float sv = std::abs(lastScale - activeTransitionScale) > threshold && recent(m_LastScaleMillis)
                                     ? m_ScaleTracker.CalculateVelocity().x : 0;
                scaleHandoffVelocity = std::isnan(sv) ? 0.0f : sv;
                std::optional<ui::Offset> v;
                if (lastMutableData && lastMutableData->offsetVelocityProvider) v = lastMutableData->offsetVelocityProvider();
                if (v && !std::isnan(v->x) && !std::isnan(v->y)) {
                    slideHandoffVelocity = *v;
                } else {
                    const bool x = std::abs(std::int64_t(lastSlide.x) - activeTransitionSlide.x) > 1;
                    const bool y = std::abs(std::int64_t(lastSlide.y) - activeTransitionSlide.y) > 1;
                    const ui::Offset t = (x || y) && recent(m_LastSlideMillis) ? m_OffsetTracker.CalculateVelocity() : ui::Offset{};
                    slideHandoffVelocity = ui::Offset{ x && !std::isnan(t.x) ? t.x : 0.0f, y && !std::isnan(t.y) ? t.y : 0.0f };
                }
                constexpr float resting = .002f;
                const float pv = m_LastProgress > resting && m_LastProgress < 1 - resting && recent(m_LastProgressMillis)
                                     ? m_ProgressTracker.CalculateVelocity().x : 0;
                sharedElementProgressHandoffVelocity = std::isnan(pv) ? 0.0f : pv;
            }
            static void Track(ui::VelocityTracker& tracker, std::int64_t& last, ui::Offset value) {
                const std::int64_t now = NowMillis();
                if (now <= last) return;
                last = now;
                tracker.AddPosition(now, value);
            }
            ui::VelocityTracker m_ScaleTracker, m_OffsetTracker, m_ProgressTracker;
            std::int64_t m_LastScaleMillis = std::numeric_limits<std::int64_t>::min(), m_LastSlideMillis = m_LastScaleMillis,
                         m_LastProgressMillis = m_LastScaleMillis;
        };

}
