// compose animation's SharedMutableTransformStateTest (androidHostTest), on kiln's internal
// detail::SharedMutableTransformState. mutableContentTransform_fromTwoMutableTransforms checks
// a constructor kiln's aggregate MutableContentTransform has as plain initialization.
#include "Check.h"

#include "kiln/foundation/detail/SharedMutableTransformState.h"
#include "kiln/test/ComposeUiTest.h"

using namespace kiln;
using namespace kiln::foundation;
using kiln::foundation::detail::MutationPhase;
using kiln::foundation::detail::SharedMutableTransformState;
using ui::Color;
using ui::IntOffset;
using ui::IntSize;

namespace {
    // testTimeSource for one test (tearDown clears it).
    struct TestTime {
        std::int64_t now = 0;
        TestTime() { kiln::foundation::detail::TestTimeSource() = [this] { return now; }; }
        ~TestTime() { kiln::foundation::detail::TestTimeSource() = {}; }
    };

    struct Handoff {
        TestTime time;
        float progress = 0;
        SharedMutableTransformState state;
        Handoff() {
            auto data = std::make_shared<MutableTransform>();
            data->sharedElementProgressProvider = [this] { return progress; };
            state.SetMutableData(data);
            state.UpdateMutationState(true, true);
        }
        void Sample(float scale, IntOffset offset, float p, float restingScale = 1, IntOffset restingOffset = {}) {
            time.now += 16;
            progress = p;
            state.transformScope.SetScale(scale);
            state.transformScope.SetOffset(offset);
            state.CombinedScale(restingScale);
            state.CombinedSlide(restingOffset);
            state.ResolveSharedElementProgress();
        }
        void Moving() {
            for (float p : { .1f, .3f, .5f }) Sample(1 - p * .3f, { int(p * 200), 0 }, p);
        }
        void Stop() { state.UpdateMutationState(false, false); }
        void CheckStopped() {
            Stop();
            CHECK(state.scaleHandoffVelocity == 0.f);
            CHECK(state.slideHandoffVelocity == ui::Offset{});
            CHECK_EQ(state.sharedElementProgressHandoffVelocity, 0.f);
        }
    };
}

TEST(SharedMutableTransformStateHandoffWithinRestingVisibilityThreshold) {
    Handoff h;
    h.Sample(.95f, { 120, -120 }, .4f);
    h.Sample(.98f, { 60, -60 }, .15f);
    h.Sample(.995f, { 20, -20 }, .03f);
    h.Sample(.999f, { 1, -1 }, .001f);
    h.CheckStopped();
}

TEST(SharedMutableTransformStateHandoffAtNonZeroPreEnterRestingValues) {
    Handoff h;
    for (int i = 0; i < 4; ++i) h.Sample(.95f - .05f * i, { -300 - 80 * i, 0 }, 0, .8f, { -540, 0 });
    h.CheckStopped();
}

TEST(SharedMutableTransformStateHandoffNearSharedElementProgressOne) {
    Handoff h;
    for (float p : { .6f, .75f, .9f, .999f }) h.Sample(1, {}, p);
    h.CheckStopped();
}

TEST(SharedMutableTransformStateHandoffAwayFromRestPreservesTrackedVelocity) {
    Handoff h;
    h.Moving();
    h.Stop();
    CHECK(h.state.scaleHandoffVelocity.value_or(0) < 0);
    CHECK(h.state.slideHandoffVelocity && h.state.slideHandoffVelocity->x > 0 && h.state.slideHandoffVelocity->y == 0);
    CHECK_NEAR(h.state.sharedElementProgressHandoffVelocity, 12.5f, .5f);
}

TEST(SharedMutableTransformStateHandoffExplicitOffsetVelocityAtRest) {
    Handoff h;
    h.state.mutableData->offsetVelocityProvider = [] { return ui::Offset{ -500, 250 }; };
    h.Sample(1, {}, 0);
    h.Stop();
    CHECK(h.state.slideHandoffVelocity == (ui::Offset{ -500, 250 }));
}

TEST(SharedMutableTransformStateHandoffAfterStalePause) {
    Handoff h;
    h.Moving();
    h.time.now += 50;
    h.CheckStopped();
}

TEST(SharedMutableTransformStateFromHandoffToMutatingResetsTransformScope) {
    SharedMutableTransformState state;
    // A gesture moves the offset.
    state.UpdateMutationState(true, false);
    state.transformScope.SetOffset({ -150, 0 });
    CHECK(state.transformScope.OffsetMutated());
    // Released into the hand-off: still mutated.
    state.UpdateMutationState(false, false);
    CHECK(state.mutationPhase.Peek() == MutationPhase::Handoff);
    CHECK(state.transformScope.OffsetMutated());
    // A second gesture during the hand-off starts clean.
    state.UpdateMutationState(true, false);
    CHECK(!state.transformScope.OffsetMutated());
    CHECK(state.transformScope.Offset() == (IntOffset{ 0, 0 }));
}

TEST(SharedMutableTransformStateFromIdleToMutatingResetsTransformScope) {
    SharedMutableTransformState state;
    state.transformScope.SetOffset({ 100, 200 });
    CHECK(state.transformScope.OffsetMutated());
    CHECK(state.mutationPhase.Peek() == MutationPhase::Idle);
    state.UpdateMutationState(true, false);
    CHECK(!state.transformScope.OffsetMutated());
    CHECK(state.transformScope.Offset() == (IntOffset{ 0, 0 }));
}

TEST(SharedMutableTransformStateStartCatchUpEndsMutating) {
    test::ComposeUiTest rule;   // the frame clock the catch-up animations run on
    auto state = std::make_shared<SharedMutableTransformState>();
    state->transformScope.SetOffset({ 100, 0 });
    state->UpdateMutationState(true, false);
    CHECK(state->mutationPhase.Peek() == MutationPhase::MutatingPendingCatchUp);
    bool done = false;
    auto job = rt::Launch(rt::Dispatcher::Main(), [](std::shared_ptr<SharedMutableTransformState> s, bool* d) -> rt::Task<> {
        co_await SharedMutableTransformState::StartCatchUp(s);
        *d = true;
    }(state, &done));
    rule.WaitForIdle();
    CHECK(done);
    CHECK(state->mutationPhase.Peek() == MutationPhase::Mutating);
}

TEST(SharedMutableTransformStateMutableContentTransformPreservesInstances) {
    auto initialTransform = std::make_shared<MutableTransform>();
    initialTransform->Update([](TransformScope& s, IntSize) { s.SetAlpha(0.5f); });
    auto targetTransform = std::make_shared<MutableTransform>();
    targetTransform->veilMatchParentSize = true;
    targetTransform->Update([](TransformScope& s, IntSize) { s.SetScale(0.8f); });
    const MutableContentTransform contentTransform{ initialTransform, targetTransform };
    CHECK(contentTransform.initialTransform == initialTransform);
    CHECK(contentTransform.targetTransform == targetTransform);
}

TEST(SharedMutableTransformStateScaleDuplicateTimestampsHandoffVelocityIsZero) {
    // Three samples over two timestamps (0, 30, 30): the layout and layer passes of one frame
    // (b/574451802).
    TestTime time;
    SharedMutableTransformState state;
    state.UpdateMutationState(true, true);
    state.transformScope.SetScale(0.5f);
    time.now = 0;
    state.CombinedScale(1);
    time.now = 30;
    state.CombinedScale(1);
    state.CombinedScale(1);
    state.UpdateMutationState(false, true);
    CHECK(state.scaleHandoffVelocity.has_value());
    CHECK_EQ(state.scaleHandoffVelocity.value_or(NAN), 0.0f);
}

TEST(SharedMutableTransformStateSlideDuplicateTimestampsHandoffVelocityIsZero) {
    TestTime time;
    SharedMutableTransformState state;
    state.UpdateMutationState(true, true);
    state.transformScope.SetOffset({ 100, -50 });
    time.now = 0;
    state.CombinedSlide({});
    state.CombinedSlide({});
    time.now = 7;
    state.CombinedSlide({});
    state.UpdateMutationState(false, true);
    CHECK(state.slideHandoffVelocity.has_value());
    CHECK_EQ(state.slideHandoffVelocity.value_or(ui::Offset{ NAN, NAN }).x, 0.0f);
    CHECK_EQ(state.slideHandoffVelocity.value_or(ui::Offset{ NAN, NAN }).y, 0.0f);
}

TEST(SharedMutableTransformStateSharedElementProgressDuplicateTimestampsHandoffVelocityIsZero) {
    TestTime time;
    SharedMutableTransformState state;
    auto data = std::make_shared<MutableTransform>();
    data->sharedElementProgressProvider = [] { return 0.5f; };
    state.SetMutableData(data);
    state.UpdateMutationState(true, true);
    time.now = 0;
    state.ResolveSharedElementProgress();
    time.now = 30;
    state.ResolveSharedElementProgress();
    state.ResolveSharedElementProgress();
    state.UpdateMutationState(false, true);
    CHECK_EQ(state.sharedElementProgressHandoffVelocity, 0.0f);
}

TEST(SharedMutableTransformStateMutatingWithoutMutationsOverridesToRestingValues) {
    SharedMutableTransformState state;
    state.UpdateMutationState(true, true);
    CHECK_EQ(state.CombinedAlpha(0), 1.0f);
    CHECK_EQ(state.CombinedScale(0.5f), 1.0f);
    CHECK(state.CombinedSlide({ 200, 100 }) == (IntOffset{ 0, 0 }));
    CHECK(state.CombinedTransformOrigin(TransformOrigin{ 0, 0 }) == TransformOrigin::Center());
    CHECK(state.CombinedVeil(Color::Red()) == Color::Red().WithAlpha(0));

    state.UpdateMutationState(false, false);
    CHECK(state.AlphaHandoffValue() == std::optional(1.0f));
    CHECK(state.ScaleHandoffValue() == std::optional(1.0f));
    CHECK(state.SlideHandoffValue() == std::optional(IntOffset{ 0, 0 }));
    CHECK(state.TransformOriginHandoffValue() == std::optional(TransformOrigin::Center()));
    CHECK(state.VeilHandoffValue() == std::optional(Color::Red().WithAlpha(0)));
}

TEST(SharedMutableTransformStateNotMutatingPreservesTransitionValues) {
    SharedMutableTransformState state;
    CHECK_EQ(state.CombinedAlpha(0), 0.0f);
    CHECK_EQ(state.CombinedScale(0.5f), 0.5f);
    CHECK(state.CombinedSlide({ 200, 100 }) == (IntOffset{ 200, 100 }));
    CHECK(state.CombinedTransformOrigin(TransformOrigin{ 0, 0 }) == (TransformOrigin{ 0, 0 }));
    CHECK(state.CombinedVeil(Color::Red()) == Color::Red());
}
