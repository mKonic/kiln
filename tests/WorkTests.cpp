// Background work: WorkSpec.calculateNextRunTime (androidx work-runtime's WorkSpecTest), Data
// (DataTest) and the input mergers (ArrayCreatingInputMergerTest), the request clamps, and the
// scheduler flow against a fake platform host: retries with backoff, periods, unique-work
// policies, chains, updates, queries, the system stopping a job, and the works' database.
#include "Check.h"

#include "kiln/ui/Notifications.h"
#include "kiln/work/Work.h"
#include <kiln/kiln_platform.h>

#include <filesystem>
#include <map>
#include <unistd.h>

using namespace kiln;
using namespace kiln::work;
using State = WorkInfo::State;

namespace {
    constexpr std::int64_t kInitialDelay = 900;
    constexpr std::int64_t kBackoffDelay = kMinBackoffMillis + 2000;
    constexpr std::int64_t kLastEnqueue = 10000;
    constexpr std::int64_t kFlex = kMinPeriodicFlexMillis + 5000;
    constexpr std::int64_t kInterval = kMinPeriodicIntervalMillis + 5000;

    WorkSpec Spec(WorkRequest r, int attempts = 0, int periods = 0) {
        WorkSpec s;
        s.id = "w";
        s.request = Clamped(std::move(r));
        s.runAttemptCount = attempts;
        s.periodCount = periods;
        s.lastEnqueueTime = kLastEnqueue;
        return s;
    }

    template<typename E, typename F>
    bool Throws(F f) {
        try {
            f();
        } catch (const E&) {
            return true;
        } catch (...) {
            return false;
        }
        return false;
    }

    // JobScheduler as the tests see it: scheduled jobs, finished calls, a settable clock.
    struct FakeScheduler {
        std::map<int, std::pair<WorkSpec, std::int64_t>> jobs;   // job id: spec, delay
        std::vector<std::pair<int, bool>> finished;
        std::int64_t now = 1000000;
        explicit FakeScheduler(std::string database = {}) {
            WorkHost h;
            h.schedule = [this](const WorkSpec& s, std::int64_t delay) { jobs[JobId(s.id)] = { s, delay }; };
            h.cancel = [this](int id) { jobs.erase(id); };
            h.finished = [this](int id, bool reschedule) { finished.push_back({ id, reschedule }); };
            h.now = [this] { return now; };
            if (!database.empty()) h.databasePath = [database] { return database; };
            SetWorkHost(std::move(h));
        }
        bool Scheduled(const std::string& id) const { return jobs.count(JobId(id)) != 0; }
        const WorkSpec& Job(const std::string& id) const { return jobs.at(JobId(id)).first; }
        std::int64_t Delay(const std::string& id) const { return jobs.at(JobId(id)).second; }
        // The system runs the work's job.
        void Start(const std::string& id) {
            jobs.erase(JobId(id));
            StartJob(id);
            rt::Dispatcher::Main().RunPending();
        }
        ~FakeScheduler() {
            CancelAllWork();
            rt::Dispatcher::Main().RunPending();
            SetWorkHost({});
        }
    };

    std::string IdOf(const std::string& uniqueName) {
        std::vector<WorkInfo> infos = GetWorkInfosForUniqueWork(uniqueName);
        return infos.empty() ? std::string() : infos.back().id;
    }
    WorkInfo Info(const std::string& id) { return GetWorkInfoById(id).value(); }
    Data In(std::string v) { return WorkDataOf({ { "v", std::move(v) } }); }
}

TEST(WorkNextRunTimeFollowsWorkSpec) {
    // One-off: the initial delay.
    CHECK(NextRunTime(Spec({ .initialDelayMillis = kInitialDelay })) == kLastEnqueue + kInitialDelay);
    // Periodic, first run: at once, or at the flex window's start.
    CHECK(NextRunTime(Spec({ .repeatIntervalMillis = kInterval, .flexMillis = kFlex })) == kLastEnqueue + kInterval - kFlex);
    CHECK(NextRunTime(Spec({ .repeatIntervalMillis = kInterval, .flexMillis = kInterval })) == kLastEnqueue);
    // Later runs: an interval after the last.
    CHECK(NextRunTime(Spec({ .repeatIntervalMillis = kInterval, .flexMillis = kFlex }, 0, 1)) == kLastEnqueue + kInterval);
    CHECK(NextRunTime(Spec({ .repeatIntervalMillis = kInterval, .flexMillis = kInterval }, 0, 1)) == kLastEnqueue + kInterval);
    // With an initial delay.
    CHECK(NextRunTime(Spec({ .initialDelayMillis = 10000, .repeatIntervalMillis = kInterval, .flexMillis = kInterval })) == kLastEnqueue + 10000);
    CHECK(NextRunTime(Spec({ .initialDelayMillis = 10000, .repeatIntervalMillis = kInterval, .flexMillis = kFlex })) == kLastEnqueue + 10000 + kInterval - kFlex);
    // Backoff: exponential grows, linear steps evenly, both at most kMaxBackoffMillis.
    auto backoff = [](BackoffPolicy p, std::int64_t delay, int attempt) {
        return NextRunTime(Spec({ .backoffPolicy = p, .backoffDelayMillis = delay }, attempt));
    };
    std::int64_t e1 = backoff(BackoffPolicy::Exponential, kBackoffDelay, 1), e2 = backoff(BackoffPolicy::Exponential, kBackoffDelay, 2),
                 e3 = backoff(BackoffPolicy::Exponential, kBackoffDelay, 3);
    CHECK(e1 == kLastEnqueue + kBackoffDelay && e3 - e2 > e2 - e1 && e2 == kLastEnqueue + 2 * kBackoffDelay);
    std::int64_t l1 = backoff(BackoffPolicy::Linear, kBackoffDelay, 1), l2 = backoff(BackoffPolicy::Linear, kBackoffDelay, 2),
                 l3 = backoff(BackoffPolicy::Linear, kBackoffDelay, 3);
    CHECK(l2 - l1 == l3 - l2 && l3 == kLastEnqueue + 3 * kBackoffDelay);
    CHECK(backoff(BackoffPolicy::Linear, kMaxBackoffMillis + 1, 1) == kLastEnqueue + kMaxBackoffMillis);
    CHECK(backoff(BackoffPolicy::Exponential, kMaxBackoffMillis + 1, 1) == kLastEnqueue + kMaxBackoffMillis);
    CHECK(backoff(BackoffPolicy::Exponential, kBackoffDelay, 30) == kLastEnqueue + kMaxBackoffMillis);
    // Blocked work (never enqueued) is not scheduled; a blocked one does not back off.
    WorkSpec blocked = Spec({});
    blocked.lastEnqueueTime = -1;
    CHECK(NextRunTime(blocked) == std::numeric_limits<std::int64_t>::max());
    blocked = Spec({}, 2);
    blocked.state = State::Blocked;
    CHECK(!blocked.BackedOff());

    // The schedule override (WorkSpecTest's testNextScheduleTimeOverride_* and
    // testCalculateNextRunTime_nextRun_minimumDelay_*).
    constexpr std::int64_t kOverride = kLastEnqueue + kMinPeriodicIntervalMillis + 6000, kSooner = kLastEnqueue + kInterval - 2000;
    auto overridden = [](std::int64_t at, int periods, int attempts = 0) {
        WorkSpec s = Spec({ .repeatIntervalMillis = kInterval, .flexMillis = kFlex }, attempts, periods);
        s.nextScheduleTimeOverride = at;
        return NextRunTime(s);
    };
    CHECK(overridden(kSooner, 0) == kSooner);                  // the first run: at the override, ignoring flex
    CHECK(overridden(kLastEnqueue, 0) == kLastEnqueue);        // at once
    CHECK(overridden(kLastEnqueue - 2000, 0) == kLastEnqueue - 2000);   // in the past
    CHECK(overridden(kSooner, 1) == kSooner);                  // later runs: sooner than the interval is fine
    CHECK(overridden(kLastEnqueue, 1) == kLastEnqueue + kMinPeriodicIntervalMillis);   // but not sooner than the minimum
    CHECK(overridden(kOverride, 1, 3) == kOverride);           // ahead of backoff
    WorkSpec oneTime = Spec({ .initialDelayMillis = kInitialDelay });
    oneTime.nextScheduleTimeOverride = kOverride;
    CHECK(NextRunTime(oneTime) == kLastEnqueue + kInitialDelay);   // one-time work ignores it
}

TEST(WorkRequestsAreClampedAndEncoded) {
    WorkRequest r = Clamped({ .backoffDelayMillis = 1, .repeatIntervalMillis = 1000, .flexMillis = 10, .expedited = true });
    CHECK(r.backoffDelayMillis == kMinBackoffMillis && r.repeatIntervalMillis == kMinPeriodicIntervalMillis);
    CHECK(r.flexMillis == kMinPeriodicFlexMillis && !r.expedited);
    CHECK(Clamped({ .repeatIntervalMillis = kInterval }).flexMillis == kInterval);   // no flex: the whole interval
    CHECK(Clamped({ .initialDelayMillis = 5, .expedited = true }).expedited == false);
    CHECK(Clamped({ .expedited = true }).expedited);
    CHECK(!Clamped({ .nextScheduleTimeOverride = 5 }).nextScheduleTimeOverride);   // periodic work only

    WorkSpec s;
    s.id = "4a7e";
    s.name = "sync ✓";
    s.request = { .id = "4a7e", .worker = "sync", .input = WorkDataOf({ { "url", std::string("a\0b", 3) }, { "n", 7 } }), .tags = { "t" },
                  .constraints = { .requiredNetwork = NetworkType::Unmetered, .requiresCharging = true, .requiresStorageNotLow = true,
                                   .contentUriTriggers = { { "content://media/external", true } }, .contentTriggerUpdateDelayMillis = 300 },
                  .initialDelayMillis = 7, .backoffPolicy = BackoffPolicy::Linear, .backoffDelayMillis = 12345,
                  .backoffForSystemInterruptions = true, .repeatIntervalMillis = kInterval, .flexMillis = kFlex,
                  .nextScheduleTimeOverride = 77, .outOfQuotaPolicy = OutOfQuotaPolicy::DropWorkRequest,
                  .inputMerger = std::string(kArrayCreatingInputMerger), .keepResultsForAtLeastMillis = 5 };
    s.state = State::Blocked;
    s.prerequisites = { "a", "b" };
    s.output = WorkDataOf({ { "done", true } });
    s.runAttemptCount = 2;
    s.periodCount = 5;
    s.generation = 3;
    s.lastEnqueueTime = 99;
    s.nextScheduleTimeOverride = 1234;
    s.overrideGeneration = 2;
    s.stopReason = kStopReasonQuota;
    CHECK(Decode(Encode(s)) == s);
    std::vector<std::uint8_t> bad = Encode(s);
    bad.push_back(0);
    CHECK(Throws<std::exception>([&] { (void)Decode(bad); }));
    // Job ids: stable, in the high range, distinct for different works.
    CHECK(JobId("sync") == JobId("sync") && JobId("sync") != JobId("sync2") && JobId("sync") >= 0x40000000);
}

TEST(WorkDataHoldsTypedValues) {
    // DataTest's testDataExtensions.
    Data d = WorkDataOf({ { "one", 1 }, { "two", std::int64_t(2) }, { "three", "Three" }, { "four", std::vector<std::int64_t>{ 1, 2 } } });
    CHECK(d.GetInt("one", 0) == 1 && d.GetLong("two", 0) == 2 && d.GetString("three") == "Three");
    CHECK(d.GetLongArray("four") == std::vector<std::int64_t>({ 1, 2 }));
    CHECK(d.HasKeyWithValueOfType<std::int32_t>("one") && d.HasKeyWithValueOfType<std::int64_t>("two"));
    CHECK(d.HasKeyWithValueOfType<std::string>("three") && d.HasKeyWithValueOfType<std::vector<std::int64_t>>("four"));
    CHECK(!d.HasKeyWithValueOfType<float>("two") && !d.HasKeyWithValueOfType<std::string>("nothing"));
    // Another type's key: the default.
    CHECK(d.GetInt("two", -1) == -1 && !d.GetString("one") && d.GetFloat("missing", 1.5f) == 1.5f);
    // getNullableStringArray_*.
    Data s = Data::Builder()
                 .PutStringArray("mixed", { "a", std::nullopt, "c" })
                 .PutStringArray("nulls", { std::nullopt, std::nullopt })
                 .PutStringArray("empty", {})
                 .PutString("null", std::nullopt)
                 .PutIntArray("ints", { 1 })
                 .Build();
    CHECK(s.GetNullableStringArray("mixed") == Data::StringArray({ "a", std::nullopt, "c" }));
    CHECK(s.GetNullableStringArray("nulls") == Data::StringArray({ std::nullopt, std::nullopt }));
    CHECK(s.GetNullableStringArray("empty") == Data::StringArray{});
    CHECK(!s.GetNullableStringArray("missing") && !s.GetNullableStringArray("ints") && !s.GetNullableStringArray("null"));
    CHECK(!s.GetString("null") && s.KeyValueMap().count("null") && !s.HasKeyWithValueOfType<std::string>("null"));

    // WorkManager's bytes (Data_.kt version 1): magic, version, count, then type, value, key.
    Data one = WorkDataOf({ { "a", 1 } });
    CHECK(one.ToByteArray() == std::vector<std::uint8_t>({ 0xAB, 0xEF, 0, 1, 0, 0, 0, 1, 3, 0, 0, 0, 1, 0, 1, 'a' }));
    // Modified UTF-8: U+0000 takes two bytes, a code point past U+FFFF two surrogates of three.
    std::vector<std::uint8_t> nul = WorkDataOf({ { "s", std::string("\0", 1) } }).ToByteArray();
    CHECK(std::vector<std::uint8_t>(nul.begin() + 8, nul.end()) == std::vector<std::uint8_t>({ 7, 0, 2, 0xC0, 0x80, 0, 1, 's' }));
    Data all = Data::Builder()
                   .PutBoolean("b", true).PutByte("y", -3).PutInt("i", -7).PutLong("l", 1ll << 40).PutFloat("f", 0.5f).PutDouble("d", -2.25)
                   .PutString("s", "żółw 🐢").PutString("n", std::nullopt).PutBooleanArray("ba", { true, false }).PutByteArray("ya", { 1, -1 })
                   .PutIntArray("ia", { 3 }).PutLongArray("la", {}).PutFloatArray("fa", { 1.0f }).PutDoubleArray("da", { 2.0 })
                   .PutStringArray("sa", { "x", std::nullopt })
                   .Build();
    CHECK(Data::FromByteArray(all.ToByteArray()) == all && Data::FromByteArray({}) == Data());
    // Bytes that end early: the values read until then.
    std::vector<std::uint8_t> two = WorkDataOf({ { "a", 1 }, { "b", 2 } }).ToByteArray();
    two.resize(two.size() - 2);
    CHECK(Data::FromByteArray(two) == one);
    CHECK(Throws<std::runtime_error>([] { (void)Data::FromByteArray(std::vector<std::uint8_t>{ 0xAC, 0xED, 0, 5 }); }));   // Java serialization
    // At most kMaxDataBytes.
    CHECK(Throws<std::length_error>([] { (void)Data::Builder().PutString("big", std::string(Data::kMaxDataBytes, 'x')).Build(); }));
    CHECK(Throws<std::length_error>([] { (void)Data::FromByteArray(std::vector<std::uint8_t>(Data::kMaxDataBytes + 1)); }));
}

TEST(WorkInputMergersCombineInputs) {
    // ArrayCreatingInputMergerTest.
    Data intArray = Data::Builder().PutIntArray("key", { 0, 1, 2 }).Build();
    Data oneInt = Data::Builder().PutInt("key", 3).Build();
    Data oneLong = Data::Builder().PutLong("key", std::numeric_limits<std::int64_t>::max()).Build();
    CHECK(ArrayCreatingInputMerger({ oneInt }).GetIntArray("key") == std::vector<std::int32_t>({ 3 }));
    CHECK(ArrayCreatingInputMerger({ oneInt, oneInt }).GetIntArray("key") == std::vector<std::int32_t>({ 3, 3 }));
    CHECK(ArrayCreatingInputMerger({ intArray, intArray }).GetIntArray("key") == std::vector<std::int32_t>({ 0, 1, 2, 0, 1, 2 }));
    CHECK(ArrayCreatingInputMerger({ intArray, oneInt }).GetIntArray("key") == std::vector<std::int32_t>({ 0, 1, 2, 3 }));
    CHECK(Throws<std::invalid_argument>([&] { (void)ArrayCreatingInputMerger({ oneInt, oneLong }); }));
    auto str = [](std::optional<std::string> v) { return Data::Builder().PutString("a", std::move(v)).Build(); };
    auto strings = [](Data::StringArray v) { return Data::Builder().PutStringArray("a", std::move(v)).Build(); };
    CHECK(ArrayCreatingInputMerger({ str(std::nullopt), str(std::nullopt) }) == strings({ std::nullopt, std::nullopt }));
    CHECK(ArrayCreatingInputMerger({ str("b"), str(std::nullopt) }) == strings({ "b", std::nullopt }));
    CHECK(ArrayCreatingInputMerger({ str(std::nullopt), str("b") }) == strings({ std::nullopt, "b" }));
    CHECK(ArrayCreatingInputMerger({ strings({ "b", "c" }), str(std::nullopt) }) == strings({ "b", "c", std::nullopt }));
    CHECK(ArrayCreatingInputMerger({ str(std::nullopt), strings({ "b", "c" }) }) == strings({ std::nullopt, "b", "c" }));
    // OverwritingInputMerger: a later input's value wins; other keys stay.
    Data merged = OverwritingInputMerger({ WorkDataOf({ { "a", 1 }, { "b", "x" } }), WorkDataOf({ { "a", 2 } }) });
    CHECK(merged.GetInt("a", 0) == 2 && merged.GetString("b") == "x" && merged.Size() == 2);
    // A registered merger, found by name.
    RegisterInputMerger("count", [](const std::vector<Data>& in) { return WorkDataOf({ { "n", int(in.size()) } }); });
    CHECK(kiln::work::detail::MergeInputs("count", { Data(), Data() }).GetInt("n", 0) == 2);
    CHECK(Throws<std::invalid_argument>([] { (void)kiln::work::detail::MergeInputs("nobody", {}); }));
}

TEST(WorkRetriesBacksOffAndRepeats) {
    FakeScheduler sched;
    std::vector<WorkContext> runs;
    std::vector<Result> answers = { Result::Retry(), Result::Retry(), Result::Success(WorkDataOf({ { "ok", true } })) };
    RegisterWorker("flaky", [&](WorkContext c) -> rt::Task<Result> {
        runs.push_back(c);
        Result r = answers[std::min(runs.size(), answers.size()) - 1];
        co_return r;
    });
    EnqueueUniqueWork("once", ExistingWorkPolicy::Replace, { .worker = "flaky", .input = In("in"), .initialDelayMillis = 5000, .backoffDelayMillis = 20000 });
    const std::string once = IdOf("once");
    CHECK(sched.jobs.size() == 1 && sched.Delay(once) == 5000);
    WorkInfo info = Info(once);
    CHECK(info.state == State::Enqueued && info.worker == "flaky" && info.nextScheduleTimeMillis == sched.now + 5000 && info.name == "once");
    // Retry: scheduled again after the backoff, its attempt counted; the system's job is done.
    sched.now += 5000;
    sched.Start(once);
    CHECK(runs.size() == 1 && runs[0].input.GetString("v") == "in" && runs[0].runAttemptCount == 0 && runs[0].name == "once" && runs[0].id == once);
    CHECK(sched.finished.size() == 1 && sched.finished[0] == std::make_pair(JobId(once), false));
    CHECK(sched.Delay(once) == 20000 && sched.Job(once).runAttemptCount == 1 && Info(once).state == State::Enqueued);
    sched.now += 20000;
    sched.Start(once);
    CHECK(runs.size() == 2 && runs[1].runAttemptCount == 1 && sched.Delay(once) == 40000);   // exponential
    sched.now += 40000;
    sched.Start(once);
    // Success: a one-time work is done, its output kept.
    info = Info(once);
    CHECK(runs.size() == 3 && sched.jobs.empty() && sched.finished.size() == 3);
    CHECK(info.state == State::Succeeded && info.outputData.GetBoolean("ok", false) && info.runAttemptCount == 3);
    CHECK(info.nextScheduleTimeMillis == std::numeric_limits<std::int64_t>::max());

    // Periodic: each run schedules the next an interval later; Failure still repeats.
    runs.clear();
    answers = { Result::Failure() };
    EnqueueUniqueWork("hourly", ExistingWorkPolicy::Replace, { .worker = "flaky", .repeatIntervalMillis = 60 * 60 * 1000 });
    const std::string hourly = IdOf("hourly");
    CHECK(sched.Delay(hourly) == 0 && (Info(hourly).periodicityInfo == WorkInfo::PeriodicityInfo{ 60 * 60 * 1000, 60 * 60 * 1000 }));
    sched.Start(hourly);
    CHECK(runs.size() == 1 && runs[0].periodic && runs[0].periodCount == 0);
    CHECK(sched.Delay(hourly) == 60 * 60 * 1000 && sched.Job(hourly).periodCount == 1 && Info(hourly).runAttemptCount == 0);
    // A job the platform runs early waits for its time.
    sched.Start(hourly);
    CHECK(runs.size() == 1 && sched.Delay(hourly) == 60 * 60 * 1000);
    sched.now += 60 * 60 * 1000;
    sched.Start(hourly);
    CHECK(runs.size() == 2 && runs[1].periodCount == 1);
}

TEST(WorkUniquePoliciesAndStops) {
    FakeScheduler sched;
    int started = 0, cancelled = 0;
    RegisterWorker("slow", [&](WorkContext) -> rt::Task<Result> {
        struct Guard { int& n; bool done = false; ~Guard() { if (!done) ++n; } } guard{ cancelled };
        ++started;
        co_await rt::Delay(60000);
        guard.done = true;
        co_return Result::Success();
    });
    EnqueueUniqueWork("u", ExistingWorkPolicy::Replace, { .worker = "slow", .input = In("first"), .initialDelayMillis = 1000 });
    EnqueueUniqueWork("u", ExistingWorkPolicy::Keep, { .worker = "slow", .input = In("second") });
    CHECK(GetWorkInfosForUniqueWork("u").size() == 1 && sched.Job(IdOf("u")).request.input.GetString("v") == "first");
    const std::string first = IdOf("u");
    EnqueueUniqueWork("u", ExistingWorkPolicy::Replace, { .worker = "slow", .input = In("third") });
    std::string u = IdOf("u");
    CHECK(u != first && !GetWorkInfoById(first) && sched.jobs.size() == 1 && sched.Job(u).request.input.GetString("v") == "third");

    // The system stops a running job: its task is cancelled, the work enqueued again with the
    // stop reason, and the system runs it again.
    sched.Start(u);
    CHECK(started == 1 && Info(u).state == State::Running);
    CHECK(StopJob(JobId(u), kStopReasonConstraintConnectivity) && cancelled == 1);
    CHECK(Info(u).state == State::Enqueued && Info(u).stopReason == kStopReasonConstraintConnectivity && Info(u).runAttemptCount == 1);
    CHECK(!StopJob(JobId(u)));
    // Its attempt counts: it runs again after the backoff (WorkSpec.isBackedOff).
    sched.now += kDefaultBackoffDelayMillis;
    sched.Start(u);
    CHECK(started == 2 && Info(u).state == State::Running && Info(u).stopReason == kStopReasonNotStopped);
    // Replacing a running work stops it.
    EnqueueUniqueWork("u", ExistingWorkPolicy::Replace, { .worker = "slow", .input = In("next"), .initialDelayMillis = 10 });
    CHECK(cancelled == 2 && !GetWorkInfoById(u));
    u = IdOf("u");
    CHECK(sched.Job(u).request.input.GetString("v") == "next");
    // Cancelling keeps the work, cancelled; Keep then replaces it.
    CancelUniqueWork("u");
    CHECK(sched.jobs.empty() && Info(u).state == State::Cancelled);
    EnqueueUniqueWork("u", ExistingWorkPolicy::Keep, { .worker = "slow" });
    CHECK(IdOf("u") != u && GetWorkInfosForUniqueWork("u").size() == 1 && sched.jobs.size() == 1);
    // An unknown worker fails its work.
    EnqueueUniqueWork("x", ExistingWorkPolicy::Replace, { .worker = "nobody" });
    const std::string x = IdOf("x");
    sched.Start(x);
    CHECK(sched.finished.back() == std::make_pair(JobId(x), false) && Info(x).state == State::Failed && !sched.Scheduled(x));
    // Cancelling a running work reports the app's cancel.
    sched.Start(IdOf("u"));
    CancelWorkById(IdOf("u"));
    CHECK(Info(IdOf("u")).state == State::Cancelled && Info(IdOf("u")).stopReason == kStopReasonCancelledByApp && cancelled == 3);
    CHECK(Throws<std::invalid_argument>([] { EnqueueUniqueWork("p", ExistingWorkPolicy::Append, { .repeatIntervalMillis = kInterval }); }));
}

TEST(WorkChainsPassOutputsOnAndStopAtAFailure) {
    FakeScheduler sched;
    std::vector<WorkContext> seen;
    RegisterWorker("emit", [&](WorkContext c) -> rt::Task<Result> {
        seen.push_back(c);
        std::string name = c.input.GetString("name").value_or("");
        if (name == "bad") co_return Result::Failure(WorkDataOf({ { "why", "bad" } }));
        co_return Result::Success(WorkDataOf({ { "out", name } }));
    });
    auto step = [](std::string name) { return WorkRequest{ .worker = "emit", .input = WorkDataOf({ { "name", std::move(name) } }) }; };

    // Two works, then one after both: given its input and their outputs, a later one's winning.
    WorkContinuation chain = BeginWith({ step("a"), step("b") }).Then(step("c"));
    CHECK(chain.Ids().size() == 1);
    chain.Enqueue();
    std::vector<WorkInfo> infos = chain.GetWorkInfos();
    CHECK(infos.size() == 3 && infos[0].state == State::Enqueued && infos[1].state == State::Enqueued && infos[2].state == State::Blocked);
    CHECK(sched.jobs.size() == 2 && infos[2].nextScheduleTimeMillis == std::numeric_limits<std::int64_t>::max());
    const std::string a = infos[0].id, b = infos[1].id, c = infos[2].id;
    sched.Start(a);
    CHECK(Info(c).state == State::Blocked && !sched.Scheduled(c));
    sched.Start(b);
    CHECK(Info(c).state == State::Enqueued && sched.Scheduled(c) && sched.Delay(c) == 0);
    sched.Start(c);
    CHECK(seen.back().input.GetString("name") == "c" && seen.back().input.GetString("out") == "b" && Info(c).state == State::Succeeded);

    // Combine: one step after several chains, given their outputs as arrays.
    seen.clear();
    WorkContinuation x = BeginWith({ step("x") }), y = BeginWith({ step("y") });
    WorkContinuation joined = WorkContinuation::Combine({ x, y }).Then(step("z"));
    joined.Enqueue();
    sched.Start(x.Ids()[0]);
    sched.Start(y.Ids()[0]);
    infos = joined.GetWorkInfos();
    CHECK(infos.size() == 4 && infos[2].worker == "kiln.work.combine");
    sched.Start(infos[2].id);
    sched.Start(joined.Ids()[0]);
    CHECK(seen.back().input.GetNullableStringArray("out") == Data::StringArray({ "x", "y" }) && seen.back().input.GetString("name") == "z");

    // A failure fails every work after it; a cancel cancels them.
    WorkContinuation failing = BeginWith({ step("bad") }).Then(step("never")).Then(step("never2"));
    failing.Enqueue();
    infos = failing.GetWorkInfos();
    sched.Start(infos[0].id);
    infos = failing.GetWorkInfos();
    CHECK(infos[0].state == State::Failed && infos[0].outputData.GetString("why") == "bad");
    CHECK(infos[1].state == State::Failed && infos[2].state == State::Failed && !sched.Scheduled(infos[1].id));
    WorkContinuation cancelling = BeginWith({ step("p") }).Then(step("q"));
    cancelling.Enqueue();
    CancelWorkById(cancelling.GetWorkInfos()[0].id);
    infos = cancelling.GetWorkInfos();
    CHECK(infos[0].state == State::Cancelled && infos[1].state == State::Cancelled && sched.jobs.empty());
    // Chains take one-time work.
    CHECK(Throws<std::invalid_argument>([] { (void)BeginWith({ { .repeatIntervalMillis = kInterval } }); }));
    CHECK(Throws<std::invalid_argument>([] { (void)BeginWith({}); }));
}

TEST(WorkAppendsToUniqueChains) {
    FakeScheduler sched;
    RegisterWorker("answer", [](WorkContext c) -> rt::Task<Result> {
        co_return c.input.GetString("v") == "fail" ? Result::Failure() : Result::Success(WorkDataOf({ { "from", *c.input.GetString("v") } }));
    });
    // Append: after the chain's end; a new work when there is none.
    EnqueueUniqueWork("seq", ExistingWorkPolicy::Append, { .worker = "answer", .input = In("one") });
    const std::string one = IdOf("seq");
    CHECK(Info(one).state == State::Enqueued);
    EnqueueUniqueWork("seq", ExistingWorkPolicy::Append, { .worker = "answer", .input = In("two") });
    const std::string two = IdOf("seq");
    CHECK(two != one && Info(two).state == State::Blocked && GetWorkInfosForUniqueWork("seq").size() == 2);
    sched.Start(one);
    CHECK(Info(two).state == State::Enqueued);
    // After a finished chain, a new work runs at once.
    sched.Start(two);
    EnqueueUniqueWork("seq", ExistingWorkPolicy::Append, { .worker = "answer", .input = In("three") });
    CHECK(Info(IdOf("seq")).state == State::Enqueued);

    // After a failure: Append fails the new work; AppendOrReplace starts the chain anew.
    EnqueueUniqueWork("bad", ExistingWorkPolicy::Append, { .worker = "answer", .input = In("fail") });
    sched.Start(IdOf("bad"));
    EnqueueUniqueWork("bad", ExistingWorkPolicy::Append, { .worker = "answer", .input = In("after") });
    CHECK(Info(IdOf("bad")).state == State::Failed && GetWorkInfosForUniqueWork("bad").size() == 2);
    EnqueueUniqueWork("bad", ExistingWorkPolicy::AppendOrReplace, { .worker = "answer", .input = In("fresh") });
    std::vector<WorkInfo> fresh = GetWorkInfosForUniqueWork("bad");
    CHECK(fresh.size() == 1 && fresh[0].state == State::Enqueued && sched.Scheduled(fresh[0].id));
}

TEST(WorkUpdatesInPlace) {
    FakeScheduler sched;
    bool hold = false;
    RegisterWorker("tick", [&](WorkContext) -> rt::Task<Result> {
        if (hold) co_await rt::Delay(60000);
        co_return Result::Success();
    });
    EnqueueUniqueWork("p", ExistingWorkPolicy::Keep, { .worker = "tick", .tags = { "old" }, .repeatIntervalMillis = kInterval });
    const std::string p = IdOf("p");
    CHECK(UpdateWork({ .id = p, .worker = "tick", .tags = { "new" }, .repeatIntervalMillis = 2 * kInterval }) == UpdateResult::AppliedImmediately);
    WorkInfo info = Info(p);
    CHECK(info.generation == 1 && info.periodicityInfo->repeatIntervalMillis == 2 * kInterval && info.tags == std::vector<std::string>{ "new" });
    CHECK(sched.Job(p).request.repeatIntervalMillis == 2 * kInterval);
    // The Update policy updates the unique work in place.
    EnqueueUniqueWork("p", ExistingWorkPolicy::Update, { .worker = "tick", .repeatIntervalMillis = 3 * kInterval });
    CHECK(IdOf("p") == p && Info(p).generation == 2 && Info(p).periodicityInfo->repeatIntervalMillis == 3 * kInterval);
    CHECK(Throws<std::logic_error>([&] { (void)UpdateWork({ .id = p, .worker = "tick" }); }));   // to one-time
    CHECK(Throws<std::invalid_argument>([] { (void)UpdateWork({ .id = "nobody" }); }));
    // While it runs: from its next run.
    hold = true;
    sched.Start(p);
    CHECK(UpdateWork({ .id = p, .worker = "tick", .repeatIntervalMillis = kInterval }) == UpdateResult::AppliedForNextRun && Info(p).state == State::Running);
    StopJob(JobId(p));
    // Finished work: not applied.
    hold = false;
    const std::string once = Enqueue({ .worker = "tick" });
    sched.Start(once);
    CHECK(UpdateWork({ .id = once, .worker = "tick", .initialDelayMillis = 5 }) == UpdateResult::NotApplied);

    // The next schedule time override: once, then the interval.
    const std::int64_t at = sched.now + 1000;
    EnqueueUniqueWork("o", ExistingWorkPolicy::Keep, { .worker = "tick", .repeatIntervalMillis = kInterval, .nextScheduleTimeOverride = at });
    const std::string o = IdOf("o");
    CHECK(sched.Delay(o) == 1000 && Info(o).nextScheduleTimeMillis == at);
    sched.now = at;
    sched.Start(o);
    CHECK(sched.Delay(o) == kInterval && Info(o).periodCount == 1);
    // Set again by an update; cleared by another.
    UpdateWork({ .id = o, .worker = "tick", .repeatIntervalMillis = kInterval, .nextScheduleTimeOverride = sched.now + 2 * kInterval });
    CHECK(sched.Delay(o) == 2 * kInterval);
    UpdateWork({ .id = o, .worker = "tick", .repeatIntervalMillis = kInterval, .clearNextScheduleTimeOverride = true });
    CHECK(sched.Delay(o) == kInterval);
    CHECK(Throws<std::invalid_argument>([&] {
        EnqueueUniqueWork("r", ExistingWorkPolicy::Replace, { .worker = "tick", .repeatIntervalMillis = kInterval, .nextScheduleTimeOverride = 1 });
    }));
}

TEST(WorkQueriesTagsProgressAndPruning) {
    FakeScheduler sched;
    RegisterWorker("report", [](WorkContext c) -> rt::Task<Result> {
        c.SetProgress(WorkDataOf({ { "p", 50 } }));
        co_await rt::Delay(60000);
        co_return Result::Success();
    });
    const std::string one = Enqueue({ .worker = "report", .tags = { "t2", "t1", "t2" } });
    const std::string two = Enqueue({ .worker = "report", .tags = { "t2" } });
    CHECK(GetWorkInfosByTag("t1").size() == 1 && GetWorkInfosByTag("t2").size() == 2 && GetWorkInfosByTag("t3").empty());
    CHECK(Info(one).tags == std::vector<std::string>({ "t1", "t2" }) && Info(one).name.empty() && GetWorkInfosForUniqueWork("").empty());
    CHECK(GetWorkInfos({ .ids = { one, two }, .tags = { "t1" } }).size() == 1);
    CHECK(GetWorkInfos({ .states = { State::Running } }).empty() && GetWorkInfos({ .states = { State::Enqueued } }).size() == 2);
    CHECK(Throws<std::invalid_argument>([] { (void)GetWorkInfos({}); }));

    // Progress while a run lasts.
    std::vector<State> states;
    std::vector<int> progress;
    rt::Job watch = rt::Launch(rt::Dispatcher::Main(), GetWorkInfoByIdFlow(one).Collect([&](const std::optional<WorkInfo>& i) {
        if (!i) return;
        if (states.empty() || states.back() != i->state) states.push_back(i->state);
        progress.push_back(i->progress.GetInt("p", 0));
    }));
    rt::Dispatcher::Main().RunPending();
    sched.Start(one);
    rt::Dispatcher::Main().RunPending();
    CHECK(Info(one).progress.GetInt("p", 0) == 50 && progress.back() == 50);
    CancelAllWorkByTag("t2");
    rt::Dispatcher::Main().RunPending();
    CHECK(Info(one).state == State::Cancelled && Info(two).state == State::Cancelled && Info(one).progress.Empty());
    CHECK(states == std::vector<State>({ State::Enqueued, State::Running, State::Cancelled }));
    watch.Cancel();

    // Pruning forgets finished work; CancelAllWork notes its time.
    PruneWork();
    CHECK(!GetWorkInfoById(one) && !GetWorkInfoById(two));
    const std::string three = Enqueue({ .worker = "report" });
    sched.now += 5;
    CancelAllWork();
    CHECK(GetLastCancelAllTimeMillis() == sched.now && Info(three).state == State::Cancelled);
}

TEST(WorkIsKeptInADatabase) {
    const std::string path = (std::filesystem::temp_directory_path() / ("kiln_work_test_" + std::to_string(getpid()))).string();
    std::filesystem::remove(path);
    RegisterWorker("done", [](WorkContext) -> rt::Task<Result> { co_return Result::Success(WorkDataOf({ { "r", 1 } })); });
    std::string periodic, finished;
    std::int64_t start = 0;
    {
        FakeScheduler sched(path);
        start = sched.now;
        EnqueueUniqueWork("keep", ExistingWorkPolicy::Keep, { .worker = "done", .input = In("x"), .repeatIntervalMillis = kInterval });
        periodic = IdOf("keep");
        finished = Enqueue({ .worker = "done" });
        sched.Start(finished);
        // Another host forgets the works; this one's are in the file.
        SetWorkHost({});
        CHECK(!GetWorkInfoById(periodic));
        FakeScheduler again(path);
        CHECK(Info(periodic).name == "keep" && Info(periodic).state == State::Enqueued && Info(finished).outputData.GetInt("r", 0) == 1);
        // A day later, finished work is pruned when the file is read.
        again.now = start + kPruneThresholdMillis + 1;
        SetWorkHost({});
        FakeScheduler later(path);
        later.now = start + kPruneThresholdMillis + 1;
        CHECK(!GetWorkInfoById(finished) && GetWorkInfoById(periodic));
    }
    std::filesystem::remove(path);
}

TEST(WorkThatRanWhenTheProcessDiedRunsAgain) {
    const std::string path = (std::filesystem::temp_directory_path() / ("kiln_work_died_" + std::to_string(getpid()))).string();
    std::filesystem::remove(path);
    int runs = 0;
    RegisterWorker("dies", [&](WorkContext) -> rt::Task<Result> {
        if (++runs == 1) co_await rt::Delay(1'000'000'000);
        co_return Result::Success();
    });
    {
        FakeScheduler sched(path);
        EnqueueUniqueWork("once", ExistingWorkPolicy::Keep, { .worker = "dies" });
        const std::string id = IdOf("once");
        sched.Start(id);
        CHECK(Info(id).state == State::Running);
        std::filesystem::copy_file(path, path + ".then");   // as the file is when the process dies
        CancelWorkById(id);
        SetWorkHost({});
        std::filesystem::rename(path + ".then", path);
        FakeScheduler again(path);
        CHECK(Info(id).state == State::Enqueued && Info(id).runAttemptCount == 1);
        again.now += 3'600'000;                             // past its backoff
        again.Start(id);
        CHECK(runs == 2 && Info(id).state == State::Succeeded);
    }
    std::filesystem::remove(path);
}

TEST(WorkKeepsItsDatabaseThroughDirectBoot) {
    // WorkManager in Direct Boot: nothing is read, or lost, before the first unlock.
    const std::string path = (std::filesystem::temp_directory_path() / ("kiln_work_locked_" + std::to_string(getpid()))).string();
    std::filesystem::remove(path);
    RegisterWorker("done", [](WorkContext) -> rt::Task<Result> { co_return Result::Success(); });
    {
        FakeScheduler sched(path);
        const std::string kept = Enqueue({ .worker = "done" });
        bool locked = true;
        WorkHost h;
        h.schedule = [](const WorkSpec&, std::int64_t) {};
        h.cancel = [](int) {};
        h.finished = [](int, bool) {};
        h.databasePath = [path] { return path; };
        h.storageLocked = [&locked] { return locked; };
        SetWorkHost(std::move(h));
        CHECK(Throws<std::logic_error>([] { Enqueue({ .worker = "done" }); }));
        CHECK(Throws<std::logic_error>([&] { GetWorkInfoById(kept); }));
        locked = false;
        const std::string added = Enqueue({ .worker = "done" });
        CHECK(GetWorkInfoById(kept) && GetWorkInfoById(added));
        FakeScheduler again(path);
        CHECK(GetWorkInfoById(kept) && GetWorkInfoById(added));
    }
    std::filesystem::remove(path);
}

TEST(WorkWaitsForASchedulerSlot) {
    FakeScheduler sched;
    RegisterWorker("slot", [](WorkContext) -> rt::Task<Result> {
        co_await rt::Yield();   // runs past StartJob
        co_return Result::Success();
    });
    // At most kMinSchedulerLimit works are in the platform's scheduler; the rest wait, in order.
    std::vector<std::string> ids;
    for (int i = 0; i < kMinSchedulerLimit + 5; ++i) {
        ids.push_back(Enqueue(WorkRequest{ .worker = "slot" }));
        sched.now += 1;
    }
    CHECK(int(sched.jobs.size()) == kMinSchedulerLimit && sched.Scheduled(ids[kMinSchedulerLimit - 1]) && !sched.Scheduled(ids[kMinSchedulerLimit]));
    CHECK(Info(ids.back()).state == State::Enqueued);
    // A finished run frees its slot for the longest waiting.
    sched.Start(ids[0]);
    CHECK(Info(ids[0]).state == State::Succeeded && sched.Scheduled(ids[kMinSchedulerLimit]) && !sched.Scheduled(ids[kMinSchedulerLimit + 1]));
    // So does a cancelled work.
    CancelWorkById(ids[1]);
    CHECK(int(sched.jobs.size()) == kMinSchedulerLimit && sched.Scheduled(ids[kMinSchedulerLimit + 1]));
    // A running work holds its slot.
    sched.jobs.erase(JobId(ids[2]));
    StartJob(ids[2]);
    CHECK(Info(ids[2]).state == State::Running && !sched.Scheduled(ids[kMinSchedulerLimit + 2]));
    rt::Dispatcher::Main().RunPending();
    CHECK(Info(ids[2]).state == State::Succeeded && sched.Scheduled(ids[kMinSchedulerLimit + 2]));
    // Work with content URI triggers takes no slot, but there may only be so many.
    WorkRequest watch{ .worker = "slot", .constraints = { .contentUriTriggers = { { "content://media/external", true } } } };
    std::vector<std::string> watchers;
    for (int i = 0; i < kDefaultContentUriTriggerWorkersLimit; ++i) watchers.push_back(Enqueue(watch));
    CHECK(sched.Scheduled(watchers.front()) && sched.Scheduled(watchers.back()));
    CHECK(Throws<std::invalid_argument>([&] { (void)Enqueue(watch); }));
    CHECK(Throws<std::invalid_argument>([&] { BeginWith({ WorkRequest{ .worker = "slot" } }).Then(watch).Enqueue(); }));
    CancelWorkById(watchers[0]);
    CHECK(!Enqueue(watch).empty());
    // The limit: at least kMinSchedulerLimit, at most kMaxSchedulerLimit.
    CHECK(Throws<std::invalid_argument>([] { SetMaxSchedulerLimit(kMinSchedulerLimit - 1); }));
    SetMaxSchedulerLimit(1000);
    sched.Start(ids[3]);   // the next pass fills the new slots
    CHECK(sched.Scheduled(ids.back()));
    SetMaxSchedulerLimit(kMinSchedulerLimit);
}

TEST(WorkRunsInProcessWithoutAPlatform) {
    // The default host: work runs on the main dispatcher when it is due.
    auto& d = rt::Dispatcher::Main();
    bool wasVirtual = d.VirtualTime();
    d.SetVirtualTime(true);
    SetWorkHost({});
    int runs = 0;
    RegisterWorker("local", [&](WorkContext) -> rt::Task<Result> {
        ++runs;
        co_return runs < 2 ? Result::Retry() : Result::Success();
    });
    EnqueueUniqueWork("l", ExistingWorkPolicy::Replace, { .worker = "local", .initialDelayMillis = 100 });
    const std::string l = IdOf("l");
    d.RunPending();
    CHECK(runs == 0 && Info(l).state == State::Enqueued);
    d.AdvanceTimeBy(std::chrono::milliseconds(100));
    d.RunPending();
    d.RunPending();
    CHECK(runs == 1 && Info(l).state == State::Enqueued && Info(l).runAttemptCount == 1);
    d.AdvanceTimeBy(std::chrono::milliseconds(kDefaultBackoffDelayMillis));
    d.RunPending();
    d.RunPending();
    CHECK(runs == 2 && Info(l).state == State::Succeeded);
    SetWorkHost({});
    d.SetVirtualTime(wasVirtual);
}

// SystemForegroundDispatcher and Processor: a run in the foreground outlasts its job.
TEST(WorkInTheForegroundOutlastsItsJob) {
    FakeScheduler system;
    std::map<std::string, std::string> shown;
    bool allowed = true;
    SetForegroundHost({
        .show = [&](const WorkSpec& s, const ui::Notification& n, ForegroundServiceType) { if (allowed) shown[s.id] = n.title; return allowed; },
        .ended = [&](const std::string& id) { shown.erase(id); },
    });
    std::optional<WorkContext> run;
    int ran = 0;
    rt::Channel<Result> answer{ 1 };
    RegisterWorker("long", [&](WorkContext c) -> rt::Task<Result> {
        ++ran;
        run = c;
        c.SetForeground({ .id = 7, .title = "0 %" });
        co_return *co_await answer.Next();
    });
    const auto finish = [&](Result r) { answer.TrySend(std::move(r)); rt::Dispatcher::Main().RunPending(); };
    const WorkRequest request{ .worker = "long", .constraints = { .requiredNetwork = NetworkType::Unmetered } };
    std::string id = Enqueue(request);
    system.Start(id);
    CHECK(ran == 1 && shown[id] == "0 %");
    CHECK(run->SetForeground({ .id = 7, .title = "50 %" }) && shown[id] == "50 %");
    // The job's ten minutes are over: the run goes on, and the system keeps the job in case the process dies.
    CHECK(StopJob(JobId(id), kStopReasonTimeout));
    CHECK(Info(id).state == State::Running && shown.contains(id));
    // The system runs that job: it is the same run still.
    system.finished.clear();
    system.Start(id);
    CHECK(ran == 1 && system.finished.empty() && Info(id).state == State::Running);
    CHECK(StopJob(JobId(id), kStopReasonTimeout));
    finish(Result::Success());
    CHECK(Info(id).state == State::Succeeded && shown.empty() && !run->SetForeground({ .id = 7 }));

    // What it needs is gone: it waits for that, and runs again.
    id = Enqueue(request);
    system.Start(id);
    CHECK(StopJob(JobId(id), kStopReasonConstraintConnectivity));
    CHECK(Info(id).state == State::Enqueued && shown.empty());
    system.now += kMaxBackoffMillis;
    system.Start(id);
    CHECK(ran == 3 && shown.contains(id));
    system.jobs.clear();
    StopForeground(id, kStopReasonForegroundServiceTimeout);
    CHECK(Info(id).state == State::Enqueued && Info(id).stopReason == kStopReasonForegroundServiceTimeout && shown.empty() && system.Scheduled(id));
    // Cancelled.
    system.now += kMaxBackoffMillis;
    system.Start(id);
    CHECK(shown.contains(id));
    CancelWorkById(id);
    CHECK(shown.empty() && Info(id).state == State::Cancelled);

    // Not allowed: an ordinary run, which ends with its job.
    allowed = false;
    id = Enqueue(request);
    system.Start(id);
    CHECK(!run->SetForeground({ .id = 7 }) && StopJob(JobId(id), kStopReasonTimeout) && Info(id).state == State::Enqueued);
    SetForegroundHost({});
}

TEST(WorkFromTheCApi) {
    FakeScheduler sched;
    struct Seen { std::string name, input; int attempt = -1; kiln_work_run* run = nullptr; } seen;
    kiln_work_register("c", { [](void* user, kiln_work_run* run) {
        *static_cast<Seen*>(user) = { kiln_work_run_name(run), kiln_work_values_text(kiln_work_run_input(run), "input"), kiln_work_run_attempt(run), run };
    }, &seen, nullptr });
    kiln_extra input;
    kiln_extra_init(&input);
    input.name = "input";
    input.text = "from C";
    kiln_work w;
    kiln_work_init(&w);
    w.worker = "c";
    w.input = &input;
    w.input_count = 1;
    w.network = KILN_NETWORK_TYPE_UNMETERED;
    kiln_work_start(&w, "cwork", KILN_EXISTING_WORK_POLICY_KEEP);
    CHECK(kiln_work_is_scheduled("cwork"));
    const std::string id = IdOf("cwork");
    const WorkSpec& spec = sched.Job(id);
    CHECK(spec.request.constraints.requiredNetwork == NetworkType::Unmetered && spec.request.backoffDelayMillis == kDefaultBackoffDelayMillis);
    CHECK(spec.request.input.GetString("input") == "from C");
    sched.Start(id);
    CHECK(seen.name == "cwork" && seen.input == "from C" && seen.attempt == 0 && seen.run && Info(id).state == State::Running);
    // The answer arrives later (another thread may send it); the run finishes on the dispatcher.
    kiln_work_run_finish(seen.run, KILN_RESULT_KIND_RETRY, nullptr, 0);
    CHECK(Info(id).state == State::Running);
    rt::Dispatcher::Main().RunPending();
    CHECK(Info(id).state == State::Enqueued && sched.Job(id).runAttemptCount == 1);
    sched.now += kDefaultBackoffDelayMillis;
    sched.Start(id);
    int stopped = 0;
    kiln_work_run_on_stop(seen.run, { [](void* user) { ++*static_cast<int*>(user); }, &stopped, nullptr });
    kiln_work_run_finish(seen.run, KILN_RESULT_KIND_SUCCESS, nullptr, 0);
    rt::Dispatcher::Main().RunPending();
    CHECK(!kiln_work_is_scheduled("cwork") && seen.attempt == 1 && stopped == 0);   // it finished by itself
    // A run stopped before its answer: the late answer is dropped.
    kiln_work_start(&w, "cwork", KILN_EXISTING_WORK_POLICY_KEEP);
    const std::string again = IdOf("cwork");
    sched.Start(again);
    int stops = 0;
    kiln_work_run_on_stop(seen.run, { [](void* user) { ++*static_cast<int*>(user); }, &stops, nullptr });
    CHECK(StopJob(JobId(again)));
    CHECK(kiln_work_run_is_stopped(seen.run) && stops == 1);
    kiln_work_run_finish(seen.run, KILN_RESULT_KIND_SUCCESS, nullptr, 0);
    rt::Dispatcher::Main().RunPending();
    CHECK(kiln_work_is_scheduled("cwork") && Info(again).state == State::Enqueued);
    kiln_work_cancel("cwork");
    CHECK(!kiln_work_is_scheduled("cwork"));
}
