// RunOnEachSnapshotApplyTest: the state being checked outlives the test's final sync.
#include "Check.h"
#include "kiln/test/ComposeUiTest.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Gestures.h"
#include "kiln/foundation/Semantics.h"

using namespace kiln;
using namespace kiln::test;
using namespace kiln::foundation;

namespace {
    template<class Error = AssertionError, class F>
    std::string ErrorFrom(F f) {
        try { f(); }
        catch (const Error& e) { return e.what(); }
        CHECK(false);
        return {};
    }
}

TEST(UiTestSnapshotApplyChecksFutureWritesUntilDisposed) {
    rt::State<int> count(0);
    std::vector<int> seen;
    ComposeUiTest test;
    test.SetContent([&] {
        Box(TestTag(Clickable(SizeMod({}, ui::Dp(40), ui::Dp(40)), [&] { count.Set(count.Peek() + 1); }), "add"));
    });
    auto handle = test.RunOnEachSnapshotApply([&] {
        seen.push_back(count.Get());
        if (count.Get() > 3) throw AssertionError("out of range");
    });
    CHECK(seen.empty());
    for (int i = 0; i < 3; ++i) test.OnNodeWithTag("add").PerformClick();
    handle.Dispose();
    CHECK(!seen.empty() && seen.back() == 3);
    const auto before = seen.size();
    test.OnNodeWithTag("add").PerformClick();
    test.WaitForIdle();
    CHECK_EQ(count.Get(), 4);
    CHECK_EQ(seen.size(), before);
}

TEST(UiTestSnapshotApplyFlushesPendingWriteOnDisposeAndOnlyThrowsAtNextSync) {
    rt::State<int> count(0);
    ComposeUiTest test;
    auto handle = test.RunOnEachSnapshotApply([&] { if (count.Get() != 0) throw AssertionError("count changed"); });
    test.RunOnUiThread([&] { count.Set(1); handle.Dispose(); });
    handle.Dispose();
    CHECK_EQ(ErrorFrom([&] { test.WaitForIdle(); }), "count changed");
    test.WaitForIdle();
}

TEST(UiTestSnapshotApplyReportsFirstFailureAndKeepsOtherObservers) {
    rt::State<int> count(0);
    ComposeUiTest test;
    auto one = test.RunOnEachSnapshotApply([&] { if (count.Get() == 1) throw AssertionError("one"); });
    test.RunOnEachSnapshotApply([&] { if (count.Get() == 2) throw AssertionError("two"); });
    auto apply = [&](int n) { count.Set(n); rt::Observation::ApplyChanges(); };
    apply(1); apply(2); apply(0);
    CHECK_EQ(ErrorFrom([&] { test.WaitForIdle(); }), "one");
    test.WaitForIdle();
    one.Dispose(); one.Dispose();
    apply(1);
    test.WaitForIdle();
    apply(2); apply(0);
    CHECK_EQ(ErrorFrom([&] { test.WaitUntil([] { return false; }, 0); }), "two");
    apply(2); apply(0);
    CHECK_EQ(ErrorFrom([&] { test.WaitUntil([] { return true; }); }), "two");
}

TEST(UiTestSnapshotApplyChecksFinalWriteAndReportsRegistration) {
    rt::State<int> count(0);
    ComposeUiTestOptions options;
    std::string trace;
    options.failurePolicy.failureHandlers.push_back([&](const FailureContext& c) { trace = c.snapshotTrace; });
    const auto error = ErrorFrom([&] {
        RunComposeUiTest([&](ComposeUiTest& test) {
            test.RunOnEachSnapshotApply([&] { if (count.Get() != 0) throw AssertionError("final"); });
            count.Set(1);
        }, options);
    });
    CHECK_EQ(error, "final");
    CHECK(trace.contains("SnapshotApplyTests.cpp:"));
    if (trace.contains("State was written")) CHECK(trace.find("SnapshotApplyTests.cpp", trace.find("State was written")) != std::string::npos);
}

TEST(UiTestSnapshotApplyRejectsWritesNodeLookupsAndSynchronization) {
    rt::State<int> count(0), other(0);
    ComposeUiTest test;
    auto forbidden = [&](kiln::Function<void()> action) {
        auto handle = test.RunOnEachSnapshotApply(std::move(action));
        count.Set(count.Peek() + 1);
        handle.Dispose();
        return ErrorFrom<std::logic_error>([&] { test.WaitForIdle(); });
    };
    CHECK(!forbidden([&] { other.Set(1); }).empty());
    CHECK_EQ(other.Get(), 0);
    CHECK(forbidden([&] { test.WaitForIdle(); }).contains("RunOnEachSnapshotApply"));
    CHECK(forbidden([&] { test.OnNodeWithTag("x").AssertExists(); }).contains("RunOnEachSnapshotApply"));
    CHECK(forbidden([&] { test.MainClock().AdvanceTimeByFrame(); }).contains("RunOnEachSnapshotApply"));
}

TEST(UiTestSnapshotApplyReadsStaySeparateFromApplyingScope) {
    rt::State<int> count(0);
    int calls = 0;
    ComposeUiTest test;
    test.RunOnEachSnapshotApply([&] { CHECK(count.Get() >= 0); ++calls; });
    struct Scope : rt::Subscriber {
        void OnStateChanged() override {}
        bool Empty() { return Reads().empty(); }
    } outer;
    rt::Observation::Track(outer, [&] {
        count.Set(1);
        count.Set(2);
        rt::Observation::ApplyChanges();
    });
    CHECK(outer.Empty());
    CHECK_EQ(calls, 1);
}
