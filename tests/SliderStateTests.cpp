#include "Check.h"
#include "kiln/material3/Slider.h"

#include <memory>

using kiln::foundation::DragScope;
using kiln::foundation::MutatePriority;
using kiln::material3::SliderState;
namespace rt = kiln::rt;

TEST(SliderStateProgrammaticDragHonorsPriorityAndCancelsThePreviousJob) {
    rt::Dispatcher dispatcher;
    SliderState state;
    state.UpdateDimensions(100, 44, 0, 0);
    auto hold = [](const DragScope& scope) -> rt::Task<> {
        scope.DragBy(20);
        co_await rt::AwaitCancellation{};
    };
    auto first = rt::Launch(dispatcher, state.Drag(hold));
    CHECK(first.Active());
    CHECK(state.IsDragging());

    auto protectedDrag = rt::Launch(dispatcher, state.Drag(hold, MutatePriority::PreventUserInput));
    CHECK(!first.Active());
    CHECK(protectedDrag.Active());
    CHECK(state.IsDragging());
    CHECK_EQ(state.Value(), 0.4f);

    auto rejected = rt::Launch(dispatcher, state.Drag(hold, MutatePriority::UserInput));
    CHECK(!rejected.Active());
    CHECK(protectedDrag.Active());
    CHECK_EQ(state.Value(), 0.4f);

    auto replacement = rt::Launch(dispatcher, state.Drag(hold, MutatePriority::PreventUserInput));
    CHECK(!protectedDrag.Active());
    CHECK(replacement.Active());
    CHECK_EQ(state.Value(), 0.6f);
    replacement.Cancel();
    CHECK(!state.IsDragging());
}

TEST(SliderStateProgrammaticDragDoesNotClearPointerDragFeedback) {
    rt::Dispatcher dispatcher;
    SliderState state;
    auto job = rt::Launch(dispatcher, state.Drag([](const DragScope&) -> rt::Task<> {
        co_await rt::AwaitCancellation{};
    }));
    state.SetDragging(false);  // pointer node reset must not end a programmatic drag
    CHECK(state.IsDragging());
    state.SetDragging(true);
    job.Cancel();
    CHECK(state.IsDragging());
    state.SetDragging(false);
    CHECK(!state.IsDragging());
}

TEST(SliderStateDestructionCancelsAnActiveDragAndPreventsAQueuedDrag) {
    rt::Dispatcher dispatcher;
    auto state = std::make_unique<SliderState>();
    auto active = rt::Launch(dispatcher, state->Drag([](const DragScope&) -> rt::Task<> {
        co_await rt::AwaitCancellation{};
    }));
    bool queuedRan = false;
    auto queued = state->Drag([&](const DragScope&) -> rt::Task<> {
        queuedRan = true;
        co_return;
    });
    CHECK(active.Active());
    state.reset();
    CHECK(!active.Active());
    auto late = rt::Launch(dispatcher, std::move(queued));
    CHECK(!late.Active());
    CHECK(!queuedRan);
}
