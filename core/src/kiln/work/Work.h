#pragma once

// Background work that runs when its constraints hold, even after the app's process has gone:
// WorkManager's model (androidx work-runtime) over JobScheduler. Each enqueued work is a record
// (WorkSpec) kept in a small database next to the app's files, the way WorkManager keeps its
// Room database; each run is one JobScheduler job (SystemJobScheduler, SystemJobInfoConverter).
// Retries and periods are scheduled again from WorkSpec's calculateNextRunTime.
//
//   // At namespace scope: workers are found by name in a process the system started for them.
//   kiln::work::WorkerRegistration sync("sync", [](kiln::work::WorkContext c) -> kiln::rt::Task<kiln::work::Result> {
//       try { co_await net::Fetch({ .url = *c.input.GetString("url") }); } catch (const net::HttpError&) { co_return kiln::work::Result::Retry(); }
//       co_return kiln::work::Result::Success();
//   });
//
//   kiln::work::EnqueueUniqueWork("sync-notes", kiln::work::ExistingWorkPolicy::Keep,
//                                 { .worker = "sync", .input = kiln::work::WorkDataOf({ { "url", url } }),
//                                   .constraints = { .requiredNetwork = kiln::work::NetworkType::Connected },
//                                   .repeatIntervalMillis = 60 * 60 * 1000 });
//
// A worker runs on the main dispatcher; it can move work off it with rt::WithContext. When the
// system stops it (a constraint no longer holds, or its time ran out) its task is cancelled and
// the job runs again later. Call these functions on the main thread.

#include "kiln/runtime/Flow.h"
#include "kiln/runtime/Task.h"
#include "kiln/work/Data.h"
#include <kiln/Function.h>

#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kiln::ui { struct Notification; }

namespace kiln::work {

    // The network a job needs (NetworkType).
    enum class NetworkType { NotRequired, Connected, Unmetered, NotRoaming, Metered, TemporarilyUnmetered };

    struct Constraints {
        // A content: URI whose changes run the work (Constraints.ContentUriTrigger; JobInfo's
        // TriggerContentUri). Work with triggers does not outlive a reboot.
        struct ContentUriTrigger {
            std::string uri;
            bool isTriggeredForDescendants = false;
            bool operator==(const ContentUriTrigger&) const = default;
        };

        NetworkType requiredNetwork = NetworkType::NotRequired;
        bool requiresCharging = false;
        bool requiresDeviceIdle = false;      // no backoff then (JobScheduler allows only one)
        bool requiresBatteryNotLow = false;
        bool requiresStorageNotLow = false;
        std::vector<ContentUriTrigger> contentUriTriggers;
        // How long after the last change the work runs, and at most how long after the first
        // (-1: the system's defaults).
        std::int64_t contentTriggerUpdateDelayMillis = -1;
        std::int64_t contentTriggerMaxDelayMillis = -1;
        bool operator==(const Constraints&) const = default;
    };

    enum class BackoffPolicy { Exponential, Linear };

    // What an expedited work does when the app is out of expedited-job quota (OutOfQuotaPolicy).
    enum class OutOfQuotaPolicy {
        RunAsNonExpeditedWorkRequest,   // runs as ordinary work
        DropWorkRequest,                // is not scheduled
    };

    // WorkRequest's limits.
    inline constexpr std::int64_t kDefaultBackoffDelayMillis = 30000;
    inline constexpr std::int64_t kMinBackoffMillis = 10000;
    inline constexpr std::int64_t kMaxBackoffMillis = 5 * 60 * 60 * 1000;
    inline constexpr std::int64_t kMinPeriodicIntervalMillis = 15 * 60 * 1000;
    inline constexpr std::int64_t kMinPeriodicFlexMillis = 5 * 60 * 1000;
    // How long finished work is kept at the least (WorkDatabase's PRUNE_THRESHOLD_MILLIS), on
    // top of WorkRequest::keepResultsForAtLeastMillis.
    inline constexpr std::int64_t kPruneThresholdMillis = 24 * 60 * 60 * 1000;

    // How many works are in the platform's scheduler at once (Configuration.maxSchedulerLimit):
    // the others wait, by enqueue time, for a slot. Works with content URI triggers take no slot.
    inline constexpr int kMinSchedulerLimit = 20;
    inline constexpr int kMaxSchedulerLimit = 50;
    // Throws std::invalid_argument below kMinSchedulerLimit; clamped to kMaxSchedulerLimit.
    void SetMaxSchedulerLimit(int limit);
    // How many unfinished works with content URI triggers there may be
    // (Configuration.contentUriTriggerWorkersLimit): enqueuing more throws std::invalid_argument.
    inline constexpr int kDefaultContentUriTriggerWorkersLimit = 8;
    void SetContentUriTriggerWorkersLimit(int limit);

    struct WorkRequest {
        // The work's id (a UUID); empty: one is made when it is enqueued, or when it joins a
        // WorkContinuation. UpdateWork finds the work to change by it.
        std::string id;
        // The registered worker that runs it, and what it is given.
        std::string worker;
        Data input;
        // Tags to find and cancel it by (addTag).
        std::vector<std::string> tags;
        Constraints constraints;
        std::int64_t initialDelayMillis = 0;
        // After Result::Retry: the delay before the next attempt, times the attempt (linear) or
        // doubled each attempt (exponential), at most kMaxBackoffMillis. Clamped to
        // [kMinBackoffMillis, kMaxBackoffMillis].
        BackoffPolicy backoffPolicy = BackoffPolicy::Exponential;
        std::int64_t backoffDelayMillis = kDefaultBackoffDelayMillis;
        // A run the system stops also backs off (setBackoffForSystemInterruptions).
        bool backoffForSystemInterruptions = false;
        // Periodic work: runs once per interval (at least kMinPeriodicIntervalMillis), within the
        // flex window at its end (at least kMinPeriodicFlexMillis; 0: the whole interval).
        std::int64_t repeatIntervalMillis = 0;
        std::int64_t flexMillis = 0;
        // Periodic work: the next run at this wall-clock time instead (once; later periods
        // follow the interval). Not before kMinPeriodicIntervalMillis after the last run.
        std::optional<std::int64_t> nextScheduleTimeOverride;
        // UpdateWork: drops an override set earlier (clearNextScheduleTimeOverride).
        bool clearNextScheduleTimeOverride = false;
        // Runs as soon as possible, ahead of other jobs (a one-time job without a delay).
        bool expedited = false;
        OutOfQuotaPolicy outOfQuotaPolicy = OutOfQuotaPolicy::RunAsNonExpeditedWorkRequest;
        // A work in a chain: how its input and its prerequisites' outputs combine (a name
        // RegisterInputMerger knows; empty: kOverwritingInputMerger).
        std::string inputMerger;
        // Finished work (succeeded, failed, cancelled) stays queryable for this long after it was
        // last enqueued, plus kPruneThresholdMillis.
        std::int64_t keepResultsForAtLeastMillis = 0;
        bool Periodic() const { return repeatIntervalMillis != 0; }
        bool operator==(const WorkRequest&) const = default;
    };

    // What happens to an existing unique work of the same name.
    enum class ExistingWorkPolicy {
        Replace,           // cancels it (stopping a run in progress) and enqueues the new one
        Keep,              // leaves it while it is enqueued or running; else replaces it
        Append,            // the new work runs after it (one-time work); a failed or cancelled
                           // one fails or cancels the new work too
        AppendOrReplace,   // appends, or replaces a chain that failed or was cancelled
        Update,            // changes it in place, as UpdateWork does (keeping its id, state and
                           // attempts); enqueues the new one when there is none, or it has
                           // finished
    };

    // The stop reasons WorkInfo::stopReason reports (WorkInfo.STOP_REASON_*; Android 12's
    // JobParameters reasons from 1 up).
    inline constexpr int kStopReasonForegroundServiceTimeout = -128;
    inline constexpr int kStopReasonNotStopped = -256;
    inline constexpr int kStopReasonUnknown = -512;
    inline constexpr int kStopReasonCancelledByApp = 1;
    inline constexpr int kStopReasonPreempt = 2;
    inline constexpr int kStopReasonTimeout = 3;
    inline constexpr int kStopReasonDeviceState = 4;
    inline constexpr int kStopReasonConstraintBatteryNotLow = 5;
    inline constexpr int kStopReasonConstraintCharging = 6;
    inline constexpr int kStopReasonConstraintConnectivity = 7;
    inline constexpr int kStopReasonConstraintDeviceIdle = 8;
    inline constexpr int kStopReasonConstraintStorageNotLow = 9;
    inline constexpr int kStopReasonQuota = 10;
    inline constexpr int kStopReasonBackgroundRestriction = 11;
    inline constexpr int kStopReasonAppStandby = 12;
    inline constexpr int kStopReasonUser = 13;
    inline constexpr int kStopReasonSystemProcessing = 14;
    inline constexpr int kStopReasonEstimatedAppLaunchTimeChanged = 15;

    // ServiceInfo.FOREGROUND_SERVICE_TYPE_*: what a long work's service is for.
    enum class ForegroundServiceType {
        DataSync = 1,               // downloads, uploads, backups (android.permission.FOREGROUND_SERVICE_DATA_SYNC)
        ShortService = 2048,        // what may not be put off, for about three minutes (Android 14)
        MediaProcessing = 8192,     // converting media (Android 15, FOREGROUND_SERVICE_MEDIA_PROCESSING)
    };

    struct WorkContext {
        std::string id;
        std::string name;        // the unique work's name (empty: not unique)
        std::string worker;
        // Its input; in a chain, merged with its prerequisites' outputs.
        Data input;
        std::vector<std::string> tags;
        int runAttemptCount = 0; // earlier attempts of this run that returned Retry or were stopped
        int generation = 0;      // how many times UpdateWork changed it
        int periodCount = 0;     // periods completed (periodic work)
        bool periodic = false;
        // The content: URIs and authorities whose changes ran it (content URI triggers).
        std::vector<std::string> triggeredContentUris;
        std::vector<std::string> triggeredContentAuthorities;
        // Progress observers see in WorkInfo::progress while this run lasts (setProgressAsync).
        void SetProgress(const Data& progress) const;
        // CoroutineWorker.setForeground: the run may take longer than the ten minutes a job has, and
        // shows this while it does. Call it again to change what is shown (how far it is). False
        // when the system does not allow it: the app is in the background (Android 12), or a
        // permission is missing. The run then goes on as an ordinary one. On the main thread.
        bool SetForeground(const ui::Notification& notification, ForegroundServiceType type = ForegroundServiceType::DataSync) const;
    };

    struct Result {
        enum class Kind { Success, Failure, Retry };
        Kind kind = Kind::Success;
        // What a finished work reports (WorkInfo::outputData), and what work that runs after it
        // in a chain is given.
        Data outputData;
        static Result Success(Data output = {}) { return { Kind::Success, std::move(output) }; }
        // Done, unsuccessfully (periodic work still runs next period); work after it fails too.
        static Result Failure(Data output = {}) { return { Kind::Failure, std::move(output) }; }
        // Run again after the backoff delay.
        static Result Retry() { return { Kind::Retry, {} }; }
        bool operator==(const Result&) const = default;
    };

    using Worker = kiln::Function<rt::Task<Result>(WorkContext)>;
    void RegisterWorker(std::string name, Worker worker);
    // Registers a worker as the library loads (a static object), so it exists in a process the
    // system started to run a job.
    struct WorkerRegistration {
        WorkerRegistration(std::string name, Worker worker) { RegisterWorker(std::move(name), std::move(worker)); }
    };

    struct WorkInfo {
        enum class State {
            Enqueued,    // waiting for its time and constraints
            Running,
            Succeeded,
            Failed,
            Blocked,     // waiting for the work before it in a chain
            Cancelled,
        };
        struct PeriodicityInfo {
            std::int64_t repeatIntervalMillis = 0;
            std::int64_t flexIntervalMillis = 0;
            bool operator==(const PeriodicityInfo&) const = default;
        };

        std::string id;
        State state = State::Enqueued;
        std::vector<std::string> tags;     // sorted
        Data outputData;                   // what it finished with
        Data progress;                     // what its run reported last (while running)
        int runAttemptCount = 0;
        int generation = 0;
        Constraints constraints;
        std::int64_t initialDelayMillis = 0;
        std::optional<PeriodicityInfo> periodicityInfo;
        // When it runs next (wall-clock milliseconds), while enqueued; else the largest value.
        std::int64_t nextScheduleTimeMillis = std::numeric_limits<std::int64_t>::max();
        int stopReason = kStopReasonNotStopped;
        std::string worker;
        // kiln's: the unique work's name (empty: none), and the periods completed.
        std::string name;
        int periodCount = 0;
        bool operator==(const WorkInfo&) const = default;
    };
    constexpr bool IsFinished(WorkInfo::State s) {
        return s == WorkInfo::State::Succeeded || s == WorkInfo::State::Failed || s == WorkInfo::State::Cancelled;
    }

    // The works to report: those matching every non-empty list (WorkQuery). At least one list
    // must be non-empty.
    struct WorkQuery {
        std::vector<std::string> ids;
        std::vector<std::string> uniqueWorkNames;
        std::vector<std::string> tags;
        std::vector<WorkInfo::State> states;
    };

    // Enqueues a work; returns its id.
    std::string Enqueue(WorkRequest request);
    std::vector<std::string> Enqueue(std::vector<WorkRequest> requests);
    // A unique work: one chain of works under a name, which the policy says what to do with.
    // Throws std::invalid_argument for a periodic request with Append or AppendOrReplace.
    void EnqueueUniqueWork(std::string uniqueName, ExistingWorkPolicy policy, WorkRequest request);
    void EnqueueUniqueWork(std::string uniqueName, ExistingWorkPolicy policy, std::vector<WorkRequest> requests);

    // A chain of one-time works: each step runs once all of the step before it succeeded, given
    // their outputs merged into its input (WorkContinuation).
    //
    //   kiln::work::BeginWith({ download1, download2 }).Then(unzip).Then(index).Enqueue();
    class WorkContinuation {
    public:
        // Throws std::invalid_argument for periodic requests.
        WorkContinuation Then(WorkRequest request) const;
        WorkContinuation Then(std::vector<WorkRequest> requests) const;
        // A step after all of these chains, given their outputs merged into arrays.
        static WorkContinuation Combine(std::vector<WorkContinuation> continuations);
        // Enqueues the chain (the steps not enqueued yet). Throws std::logic_error for a cycle.
        void Enqueue() const;
        // The chain's works, every step.
        std::vector<WorkInfo> GetWorkInfos() const;
        rt::Flow<std::vector<WorkInfo>> GetWorkInfosFlow() const;
        // This step's works' ids.
        const std::vector<std::string>& Ids() const;

        struct Node;   // opaque: Work.cpp's

    private:
        friend WorkContinuation BeginWith(std::vector<WorkRequest>);
        friend WorkContinuation BeginUniqueWork(std::string, ExistingWorkPolicy, std::vector<WorkRequest>);
        explicit WorkContinuation(std::shared_ptr<Node> node) : m_Node(std::move(node)) {}
        std::shared_ptr<Node> m_Node;
    };
    WorkContinuation BeginWith(std::vector<WorkRequest> requests);
    WorkContinuation BeginUniqueWork(std::string uniqueName, ExistingWorkPolicy policy, std::vector<WorkRequest> requests);

    enum class UpdateResult {
        NotApplied,           // the work had finished
        AppliedImmediately,   // it was not running: the change holds now
        AppliedForNextRun,    // it is running: the change holds from its next run
    };
    // Changes an enqueued, blocked or running work in place (found by request.id), keeping its
    // state, attempts, periods and enqueue time; its generation goes up. Throws
    // std::invalid_argument when there is no such work, std::logic_error when the request
    // changes one-time work to periodic or back.
    UpdateResult UpdateWork(WorkRequest request);

    // Cancelling a work cancels the work after it in its chain too; a running one is stopped.
    void CancelWorkById(const std::string& id);
    void CancelAllWorkByTag(const std::string& tag);
    void CancelUniqueWork(const std::string& uniqueName);
    void CancelAllWork();
    // When CancelAllWork last ran (wall-clock milliseconds; 0: never).
    std::int64_t GetLastCancelAllTimeMillis();
    // Forgets finished work that no unfinished work waits for, however recent.
    void PruneWork();

    std::optional<WorkInfo> GetWorkInfoById(const std::string& id);
    std::vector<WorkInfo> GetWorkInfosByTag(const std::string& tag);
    std::vector<WorkInfo> GetWorkInfosForUniqueWork(const std::string& uniqueName);
    // Throws std::invalid_argument for an empty query.
    std::vector<WorkInfo> GetWorkInfos(const WorkQuery& query);
    // The same, as they change (the current answer first).
    rt::Flow<std::optional<WorkInfo>> GetWorkInfoByIdFlow(std::string id);
    rt::Flow<std::vector<WorkInfo>> GetWorkInfosByTagFlow(std::string tag);
    rt::Flow<std::vector<WorkInfo>> GetWorkInfosForUniqueWorkFlow(std::string uniqueName);
    rt::Flow<std::vector<WorkInfo>> GetWorkInfosFlow(WorkQuery query);

    // --- what the platform's scheduler sees --------------------------------------------------

    // One enqueued work: its request and where it is in its chain, retries and periods (WorkSpec).
    struct WorkSpec {
        std::string id;
        std::string name;                        // the unique work's name (empty: not unique)
        WorkRequest request;
        WorkInfo::State state = WorkInfo::State::Enqueued;
        std::vector<std::string> prerequisites;  // the works it runs after
        Data output;
        int runAttemptCount = 0;
        int periodCount = 0;
        int generation = 0;
        std::int64_t lastEnqueueTime = -1;       // wall-clock milliseconds; -1: not enqueued yet
        // A periodic work's next run override (the largest value: none), and how many times it
        // was set (an override set again during a run is kept when the run ends).
        std::int64_t nextScheduleTimeOverride = std::numeric_limits<std::int64_t>::max();
        int overrideGeneration = 0;
        int stopReason = kStopReasonNotStopped;
        // Handed to the platform's scheduler (WorkSpec.scheduleRequestedAt set).
        bool scheduleRequested = false;
        bool Periodic() const { return request.Periodic(); }
        // Enqueued and retrying.
        bool BackedOff() const { return state == WorkInfo::State::Enqueued && runAttemptCount > 0; }
        bool operator==(const WorkSpec&) const = default;
    };
    // WorkSpec.calculateNextRunTime: when the run is due (wall-clock milliseconds).
    std::int64_t NextRunTime(const WorkSpec& spec);
    // The request with WorkRequest's and PeriodicWorkRequest's clamps applied.
    WorkRequest Clamped(WorkRequest request);
    // The JobScheduler job id of a work: stable across processes, from its id.
    int JobId(std::string_view workId);
    std::vector<std::uint8_t> Encode(const WorkSpec& spec);
    // Throws when the bytes are not a WorkSpec.
    WorkSpec Decode(const std::vector<std::uint8_t>& bytes);

    struct WorkHost {
        // Schedules the run after delayMillis, replacing a job of the same JobId.
        kiln::Function<void(const WorkSpec&, std::int64_t delayMillis)> schedule;
        kiln::Function<void(int jobId)> cancel;
        // A started job is done (reschedule: the system runs it again with its own backoff).
        kiln::Function<void(int jobId, bool reschedule)> finished;
        // Wall-clock milliseconds.
        kiln::Function<std::int64_t()> now;
        // The file the works are kept in (read on first use); empty or unset: in memory.
        kiln::Function<std::string()> databasePath;
        // Direct Boot: the file can't be read before the user first unlocks the phone.
        kiln::Function<bool()> storageLocked;
    };
    // The platform's scheduler (Android: JobScheduler). The default runs work in this process on
    // the main dispatcher, ignoring constraints, and keeps it in memory (the desktop, tests); an
    // empty host restores it. Setting a host forgets the works the previous one kept.
    void SetWorkHost(WorkHost host);

    // The platform's service for long work (Android: a foreground service). The default shows the
    // notification; an empty host restores it.
    struct ForegroundHost {
        kiln::Function<bool(const WorkSpec&, const ui::Notification&, ForegroundServiceType)> show;
        kiln::Function<void(const std::string& workId)> ended;
    };
    void SetForegroundHost(ForegroundHost host);
    // The host: the service may not go on, or what the work needs is gone (a stop reason). The
    // work waits for its constraints and runs again.
    void StopForeground(const std::string& workId, int stopReason);

    // What the system says about a job it starts (JobParameters).
    struct JobStart {
        std::vector<std::string> triggeredContentUris;
        std::vector<std::string> triggeredContentAuthorities;
    };
    // The host: a scheduled job starts (main thread). Runs its work's worker; when it finishes,
    // schedules what comes next and calls host.finished.
    void StartJob(const std::string& workId, const JobStart& start = {});
    // The host: the system stops a job early (a stop reason). Cancels its worker; returns
    // whether the system should run it again.
    bool StopJob(int jobId, int stopReason = kStopReasonUnknown);

    namespace detail {
        // The spec of a run in progress, which then counts as long work: `ended` is called when it
        // ends, however. Null when it has ended.
        const WorkSpec* RunInForeground(const std::string& workId, kiln::Function<void()> ended);
    }

}
