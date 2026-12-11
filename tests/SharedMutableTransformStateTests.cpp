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
    state.CombinedSlide({}, { 200, 200 });
    state.CombinedSlide({}, { 200, 200 });
    time.now = 7;
    state.CombinedSlide({}, { 200, 200 });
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
    CHECK(state.CombinedSlide({ 200, 100 }, { 300, 300 }) == (IntOffset{ 0, 0 }));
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
    CHECK(state.CombinedSlide({ 200, 100 }, { 300, 300 }) == (IntOffset{ 200, 100 }));
    CHECK(state.CombinedTransformOrigin(TransformOrigin{ 0, 0 }) == (TransformOrigin{ 0, 0 }));
    CHECK(state.CombinedVeil(Color::Red()) == Color::Red());
}
