// compose animation's CrossfadeTest (androidDeviceTest), ported case by case on kiln's
// ComposeUiTest (the same test clock rules).
#include "Check.h"

#include "kiln/test/ComposeUiTest.h"
#include "kiln/runtime/Saveable.h"
#include "kiln/animation/Spec.h"
#include "kiln/foundation/AnimatedVisibility.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Transition.h"
#include "kiln/foundation/text/BasicText.h"

#include <vector>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::test;
using ui::Modifier;

namespace {
    constexpr const char* First = "first";
    constexpr const char* Second = "second";
    constexpr std::int64_t DefaultDurationMillis = 300;
    rt::Key K(std::int64_t v) { return rt::Key(v); }
    bool IsFirst(rt::Key k) { return k == K(1); }
}

TEST(CrossfadeShowsContent) {
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([] { Crossfade(K(1), Modifier{}, [](rt::Key k) { BasicText(IsFirst(k) ? First : Second); }); });
    rule.MainClock().AdvanceTimeBy(DefaultDurationMillis);
    rule.OnNodeWithText(First).AssertExists();
}

TEST(CrossfadeDisposesContentOnChange) {
    bool disposed = false;
    rt::State<bool> showFirst(true);
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        Crossfade(K(showFirst.Get() ? 1 : 2), Modifier{}, [&](rt::Key k) {
            BasicText(IsFirst(k) ? First : Second);
            rt::Composition::Current()->DisposableEffect({}, [&] { return kiln::Function<void()>([&] { disposed = true; }); });
        });
    });
    rule.MainClock().AdvanceTimeByFrame();   // kick off the animation
    rule.MainClock().AdvanceTimeBy(DefaultDurationMillis);
    showFirst.Set(false);
    rule.MainClock().AdvanceTimeUntil([&] { return disposed; });   // the content is disposed
    rule.OnNodeWithText(First).AssertDoesNotExist();
    rule.OnNodeWithText(Second).AssertExists();
}

TEST(CrossfadeDurationFollowsTheAnimationSpec) {
    const int duration = 100;   // smaller than the default 300
    bool disposed = false;
    rt::State<bool> showFirst(true);
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        Crossfade(K(showFirst.Get() ? 1 : 2), Modifier{}, [&](rt::Key k) {
            BasicText(IsFirst(k) ? First : Second);
            rt::Composition::Current()->DisposableEffect({}, [&] { return kiln::Function<void()>([&] { disposed = true; }); });
        }, anim::Tween(duration));
    });
    rule.MainClock().AdvanceTimeByFrame();   // kick off the animation
    rule.MainClock().AdvanceTimeBy(duration);
    showFirst.Set(false);
    rule.MainClock().AdvanceTimeBy(duration);
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();   // the changes propagate
    CHECK(disposed);
}

TEST(CrossfadeNullInitialValue) {
    // String? states: null is 0 here, "other" 1.
    rt::State<std::int64_t> current(0);
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] { Crossfade(K(current.Get()), Modifier{}, [](rt::Key k) { BasicText(k == K(0) ? First : Second); }); });
    rule.MainClock().AdvanceTimeByFrame();   // kick off the animation
    rule.MainClock().AdvanceTimeBy(DefaultDurationMillis);
    rule.OnNodeWithText(First).AssertExists();
    rule.OnNodeWithText(Second).AssertDoesNotExist();
    current.Set(1);
    rule.MainClock().AdvanceTimeBy(DefaultDurationMillis);
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();   // the changes propagate
    rule.OnNodeWithText(First).AssertDoesNotExist();
    rule.OnNodeWithText(Second).AssertExists();
}

TEST(CrossfadeRememberSaveableIsNotRecreatedForScreens) {
    const int duration = 100;
    rt::State<bool> showFirst(true);
    int counter = 1, counter1 = 0, counter2 = 0;
    ComposeUiTest rule;
    rule.MainClock().autoAdvance = false;
    rule.SetContent([&] {
        auto& holder = rt::RememberSaveableStateHolder();
        Crossfade(K(showFirst.Get() ? 1 : 2), Modifier{}, [&](rt::Key k) {
            const bool first = IsFirst(k);
            rt::SaveableStateProvider(holder, first ? "1" : "2", [&, first] {
                if (first) counter1 = rt::RememberSaveable<int>([&] { return counter++; });
                else counter2 = rt::RememberSaveable<int>([&] { return counter++; });
            });
        }, anim::Tween(duration));
    });
    rule.MainClock().AdvanceTimeByFrame();   // kick off the animation
    rule.MainClock().AdvanceTimeBy(duration);
    showFirst.Set(false);
    rule.MainClock().AdvanceTimeBy(duration);
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();   // the changes propagate
    // Back to the first screen.
    showFirst.Set(true);
    rule.MainClock().AdvanceTimeBy(duration);
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    CHECK_EQ(counter1, 1);
    CHECK_EQ(counter2, 2);
}

TEST(CrossfadeContentKey) {
    rt::State<std::int64_t> targetState(1);
    std::vector<int> list;
    std::vector<std::string> failures;
    Transition<std::uint64_t>* transition = nullptr;
    ComposeUiTest rule;
    rule.SetContent([&] {
        auto& c = *rt::Composition::Current();
        auto& t = UpdateTransition<std::uint64_t>(std::uint64_t(targetState.Get()));
        transition = &t;
        auto& holder = rt::RememberSaveableStateHolder();
        Crossfade(t, Modifier{}, [&](rt::Key k) {
            if (std::int64_t(k.value) > 0) {
                rt::SaveableStateProvider(holder, "true", [&] {
                    auto& count = rt::RememberSaveable<int>([] { return 0; });
                    int* cp = &count;
                    rt::Composition::Current()->LaunchedEffect({}, [&list, cp]() -> rt::Task<> { list.push_back(++*cp); co_return; });
                });
            }
            Box(RequiredSize(Modifier{}, ui::Dp(200), ui::Dp(200)));
        }, anim::Tween(), [](std::uint64_t s) -> std::uint64_t { return std::int64_t(s) > 0 ? 1 : 0; });
        auto* tp = &t;
        auto* ts = &targetState;
        auto* fails = &failures;
        c.LaunchedEffect({}, [tp, ts, fails]() -> rt::Task<> {
            return [](Transition<std::uint64_t>* t, rt::State<std::int64_t>* target, std::vector<std::string>* f) -> rt::Task<> {
                // No animation when the target changes while the contentKey stays.
                if (t->IsRunning()) f->push_back("running before");
                target->Set(2);
                co_await rt::NextFrame{};
                if (t->IsRunning()) f->push_back("running after 2");
                if (t->CurrentState() != t->TargetState()) f->push_back("not settled at 2");
                // This change changes the contentKey, so it animates.
                target->Set(-1);
                co_await rt::NextFrame{};
                if (!t->IsRunning()) f->push_back("not running after -1");
            }(tp, ts, fails);
        });
    });
    rule.WaitForIdle();
    for (const auto& f : failures) std::printf("  effect: %s\n", f.c_str());
    CHECK(failures.empty());
    CHECK_EQ(list.size(), std::size_t(1));
    CHECK_EQ(list[0], 1);
    // Back to 1: a target change in the transition.
    targetState.Set(1);
    rule.WaitForIdle();
    // The save worked.
    CHECK_EQ(list.size(), std::size_t(2));
    CHECK_EQ(list[0], 1);
    CHECK_EQ(list[1], 2);
    (void)transition;
}
