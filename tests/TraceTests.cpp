// kiln::trace: sections reach the installed tracer only while it records, and kiln's own
// recomposition is marked with Compose's names.
#include "Check.h"

#include "kiln/Trace.h"
#include "kiln/runtime/Composition.h"
#include "kiln/runtime/State.h"
#include "kiln/ui/LayoutNode.h"

#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace kiln;

namespace {
    std::vector<std::string> g_Events;
    bool g_Recording = false;
}

TEST(TraceSectionsReachTheTracerWhileItRecords) {
    trace::SetTracer({
        .enabled = [] { return g_Recording; },
        .begin = [](const char* n) { g_Events.push_back(std::string("B ") + n); },
        .end = [] { g_Events.push_back("E"); },
        .counter = [](const char* n, std::int64_t v) { g_Events.push_back(std::string("C ") + n + "=" + std::to_string(v)); },
    });
    g_Events.clear();
    { trace::Section s("off"); }
    CHECK(g_Events.empty());
    g_Recording = true;
    {
        trace::Section outer("outer");
        { trace::Section inner("inner"); }
        trace::Counter("items", 3);
    }
    trace::AsyncBegin("async", 1);   // no async calls installed: nothing
    CHECK(g_Events == (std::vector<std::string>{ "B outer", "B inner", "E", "C items=3", "E" }));

    // A recomposition is a Compose:recompose section.
    g_Events.clear();
    ui::Owner owner;
    rt::Composition composition{ owner.Root(), rt::Dispatcher::Main() };
    rt::State<int> n(0);
    composition.SetContent([&] { (void)n.Get(); });
    composition.Recompose();
    g_Events.clear();
    n.Set(1);
    rt::Observation::ApplyChanges();
    rt::Composition::RecomposeAll();
    bool recomposed = false;
    for (const auto& e : g_Events) recomposed = recomposed || e == "B Compose:recompose";
    CHECK(recomposed);
    g_Recording = false;
    trace::SetTracer({});
}

namespace {
    struct DispatchTrace final : rt::UiDispatcherTracer {
        bool enabled = true;
        std::vector<std::int64_t> queued, started, sizes;
        std::vector<std::string> sections;
        bool IsEnabled() const override { return enabled; }
        void Instant(std::string_view name, std::span<const std::int64_t> flows) override {
            CHECK(name == "UiDispatcher:Queued");
            CHECK_EQ(flows.size(), 1u);
            queued.append_range(flows);
        }
        void BeginSection(std::string_view name, std::span<const std::int64_t> flows) override {
            sections.emplace_back(name);
            CHECK_EQ(flows.size(), name == "UiDispatcher:UiTask" ? 1u : 0u);
            started.append_range(flows);
        }
        void EndSection() override { sections.emplace_back("end"); }
        void Counter(std::string_view name, std::int64_t value) override {
            CHECK(name == "UiDispatcher:QueueSize");
            sizes.push_back(value);
        }
    };
    rt::Task<> AtFrame(std::vector<int>& order) {
        co_await rt::NextFrame();
        order.push_back(4);
    }
}

TEST(UiDispatcherRunsPostedWorkBeforeFrameCallback) {
    rt::Dispatcher d;
    std::vector<int> order;
    auto waiter = rt::Launch(d, AtFrame(order));
    auto trace = std::make_shared<DispatchTrace>();
    rt::Dispatcher::SetTracer(trace);
    // Joins make the worker and UI thread trace events strictly sequential.
    std::thread([&] { d.PostFromAnyThread([&] {
        order.push_back(1);
        std::thread([&] { d.PostFromAnyThread([&] { order.push_back(3); }); }).join();
    }); }).join();
    d.Post([&] { order.push_back(2); });
    d.RunFrame(123);
    rt::Dispatcher::RemoveTracer();
    CHECK(waiter.Done());
    CHECK(order == (std::vector<int>{ 1, 2, 3, 4 }));
    CHECK(trace->queued == trace->started);
    CHECK_EQ(trace->queued.size(), 3u);
    if (trace->queued.size() == 3) CHECK(trace->queued[0] != trace->queued[1] && trace->queued[1] != trace->queued[2]);
    CHECK(trace->sizes == (std::vector<std::int64_t>{ 1, 2, 1, 2, 1, 0, 0 }));
    CHECK(trace->sections == (std::vector<std::string>{ "UiDispatcher:ChoreographerFrame", "UiDispatcher:UiTask", "end",
        "UiDispatcher:UiTask", "end", "UiDispatcher:UiTask", "end", "end" }));
}

TEST(UiDispatcherClosesSectionsOnTheOriginalTracerEvenOnFailure) {
    rt::Dispatcher d;
    auto first = std::make_shared<DispatchTrace>(), second = std::make_shared<DispatchTrace>();
    first->enabled = false;
    rt::Dispatcher::SetTracer(first);
    d.Post([] {});
    d.RunPending();
    CHECK(first->sections.empty() && first->sizes.empty() && first->queued.empty());
    first->enabled = true;
    d.Post([&] { rt::Dispatcher::SetTracer(second); throw std::runtime_error("posted"); });
    d.Post([] {});
    bool threw = false;
    try { d.RunPending(); } catch (const std::runtime_error&) { threw = true; }
    d.RunPending();
    rt::Dispatcher::RemoveTracer();
    d.RunFrame(1);
    CHECK(threw);
    CHECK(first->sections == (std::vector<std::string>{ "UiDispatcher:HandlerRun", "UiDispatcher:UiTask", "end", "end" }));
    CHECK(second->sections == first->sections);
    CHECK_EQ(second->started.size(), 1u);
    if (!second->started.empty() && !first->queued.empty()) CHECK_EQ(second->started.front(), first->queued.back());
}
