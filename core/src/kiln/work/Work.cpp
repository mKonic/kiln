#include "kiln/work/Work.h"
#include "kiln/PlatformPart.h"

#include "kiln/Log.h"
#include "kiln/datastore/DataStore.h"
#include "kiln/jvm/Codec.h"

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <stdexcept>

namespace kiln::work {

    namespace {
        using State = WorkInfo::State;
        constexpr std::int64_t kNoOverride = std::numeric_limits<std::int64_t>::max();
        constexpr std::string_view kCombineWorker = "kiln.work.combine";

        std::mutex& RegistryMutex() {
            static std::mutex m;
            return m;
        }
        std::map<std::string, Worker, std::less<>>& Registry() {
            static std::map<std::string, Worker, std::less<>> r;
            return r;
        }

        // Runs in progress, by job id (main thread; WorkManager's Processor).
        struct Running {
            std::string id;
            int overrideGeneration = 0;   // the spec's when the run started
            bool jobStopped = false;      // the system stopped its job, and has it to run again
            rt::Job job;
            kiln::Function<void()> foregroundEnded;   // set: a long work, which the job's end does not stop
            ~Running() { if (foregroundEnded) foregroundEnded(); }
        };
        std::map<int, std::unique_ptr<Running>>& Runs() {
            static std::map<int, std::unique_ptr<Running>> r;
            return r;
        }

        std::int64_t SystemNow() {
            return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        }

        // The default host: the work runs in this process when it is due.
        struct InProcess {
            std::map<int, std::pair<std::uint64_t, rt::Job>> timers;   // by job id: its generation, its wait
            std::uint64_t generation = 0;
        };
        InProcess& Local() {
            static InProcess p;
            return p;
        }
        rt::Task<> RunLater(std::string id, std::int64_t delay, std::uint64_t generation) {
            co_await rt::Delay(delay);
            int jobId = JobId(id);
            // Dropped after this resume, unless the run scheduled the next one meanwhile.
            rt::Dispatcher::Main().Post([jobId, generation] {
                auto it = Local().timers.find(jobId);
                if (it != Local().timers.end() && it->second.first == generation) Local().timers.erase(it);
            });
            StartJob(id);
        }
        WorkHost InProcessHost() {
            WorkHost h;
            h.schedule = [](const WorkSpec& spec, std::int64_t delay) {
                std::uint64_t generation = ++Local().generation;
                Local().timers[JobId(spec.id)] = { generation, rt::Launch(rt::Dispatcher::Main(), RunLater(spec.id, delay, generation)) };
            };
            h.cancel = [](int jobId) { Local().timers.erase(jobId); };
            h.finished = [](int, bool) {};
            // The wall clock, plus how far tests moved the main dispatcher's clock: its timers
            // and the work's due times agree under virtual time.
            h.now = [] {
                const rt::Dispatcher& d = rt::Dispatcher::Main();
                auto advanced = d.Now() - (d.VirtualTime() ? rt::Dispatcher::Clock::time_point{} : rt::Dispatcher::Clock::now());
                return SystemNow() + std::chrono::duration_cast<std::chrono::milliseconds>(advanced).count();
            };
            return h;
        }
        WorkHost& Host() {
            KILN_PLATFORM_PART_AT_START(work);
            static WorkHost h = InProcessHost();
            return h;
        }
        std::int64_t Now() { return Host().now ? Host().now() : SystemNow(); }

        // --- the works (WorkManager's WorkDatabase) ---------------------------------------------

        struct Database {
            bool loaded = false;
            std::string path;
            std::vector<WorkSpec> specs;   // in the order they were enqueued
            std::int64_t lastCancelAllTime = 0;
        };
        Database& RawDb() {
            static Database d;
            return d;
        }
        // Progress of running works (WorkProgress), not kept.
        std::map<std::string, Data>& Progress() {
            static std::map<std::string, Data> p;
            return p;
        }
        // Bumped on every change, for the flows.
        rt::MutableStateFlow<std::uint64_t>& Changes() {
            static rt::MutableStateFlow<std::uint64_t> c(0);
            return c;
        }
        void Changed() { Changes().Update([](std::uint64_t v) { return v + 1; }); }

        constexpr std::int32_t kDatabaseVersion = 1;

        WorkSpec* FindIn(Database& db, std::string_view id) {
            for (WorkSpec& s : db.specs)
                if (s.id == id) return &s;
            return nullptr;
        }
        bool HasUnfinishedDependents(const Database& db, const std::string& id) {
            for (const WorkSpec& s : db.specs)
                if (!IsFinished(s.state) && std::find(s.prerequisites.begin(), s.prerequisites.end(), id) != s.prerequisites.end()) return true;
            return false;
        }

        // CleanupCallback.onOpen: finished work kept long enough, that no unfinished work waits for.
        void PruneOnOpen(Database& db) {
            std::int64_t pruneDate = Now() - kPruneThresholdMillis;
            std::vector<std::string> gone;
            for (const WorkSpec& s : db.specs)
                if (IsFinished(s.state) && s.lastEnqueueTime + s.request.keepResultsForAtLeastMillis < pruneDate && !HasUnfinishedDependents(db, s.id))
                    gone.push_back(s.id);
            std::erase_if(db.specs, [&](const WorkSpec& s) { return std::find(gone.begin(), gone.end(), s.id) != gone.end(); });
        }

        Database& Db() {
            Database& db = RawDb();
            if (db.loaded) return db;
            // Read now, the file would look missing, and the next save would replace it.
            if (Host().storageLocked && Host().storageLocked())
                throw std::logic_error("work: the kept works can't be read before the user first unlocks the phone (Direct Boot)");
            db.loaded = true;
            db.path = Host().databasePath ? Host().databasePath() : std::string();
            if (db.path.empty()) return db;
            try {
                std::optional<std::string> bytes = datastore::detail::ReadFile(db.path);
                if (bytes) {
                    jvm::Reader rd({ reinterpret_cast<const std::uint8_t*>(bytes->data()), bytes->size() });
                    if (rd.I32() != kDatabaseVersion) throw jvm::CodecError("an unknown version");
                    db.lastCancelAllTime = rd.I64();
                    for (std::size_t i = 0, n = rd.Count(); i < n; ++i) db.specs.push_back(Decode(rd.Bytes()));
                }
            } catch (const std::exception& e) {
                log::Error("kiln", "work: the works in {} cannot be read ({}); starting empty", db.path, e.what());
                db.specs.clear();
            }
            // ForceStopRunnable.cleanUp: what ran when the process died runs again. Its job is kept
            // until its run ends, so the platform has it still, or KilnWork schedules it again.
            for (WorkSpec& s : db.specs)
                if (s.state == State::Running) {
                    s.state = State::Enqueued;
                    s.stopReason = kStopReasonUnknown;
                }
            PruneOnOpen(db);
            return db;
        }

        void Save() {
            Database& db = Db();
            if (!db.path.empty()) {
                jvm::Writer w;
                w.I32(kDatabaseVersion);
                w.I64(db.lastCancelAllTime);
                w.I32(std::int32_t(db.specs.size()));
                for (const WorkSpec& s : db.specs) w.Bytes(Encode(s));
                std::vector<std::uint8_t> bytes = w.Take();
                try {
                    datastore::detail::WriteFileAtomically(db.path, std::string(bytes.begin(), bytes.end()));
                } catch (const std::exception& e) {
                    log::Error("kiln", "work: the works cannot be written to {}: {}", db.path, e.what());
                }
            }
            Changed();
        }

        WorkSpec* Find(std::string_view id) { return FindIn(Db(), id); }

        std::vector<std::string> IdsForName(const std::string& name) {
            std::vector<std::string> out;
            for (const WorkSpec& s : Db().specs)
                if (s.name == name) out.push_back(s.id);
            return out;
        }
        std::vector<std::string> DirectDependents(const std::string& id) {
            std::vector<std::string> out;
            for (const WorkSpec& s : Db().specs)
                if (std::find(s.prerequisites.begin(), s.prerequisites.end(), id) != s.prerequisites.end()) out.push_back(s.id);
            return out;
        }
        bool HasDependents(const std::string& id) { return !DirectDependents(id).empty(); }
        // DependencyDao.getAllDependentWork: every work after it, however far down its chains.
        std::vector<std::string> AllDependents(const std::string& id) {
            std::vector<std::string> out, todo = DirectDependents(id);
            std::set<std::string> seen;
            while (!todo.empty()) {
                std::string d = std::move(todo.back());
                todo.pop_back();
                if (!seen.insert(d).second) continue;
                out.push_back(d);
                for (std::string& next : DirectDependents(d)) todo.push_back(std::move(next));
            }
            return out;
        }
        // DependencyDao.hasCompletedAllPrerequisites (a pruned prerequisite counts as done).
        bool HasCompletedAllPrerequisites(const WorkSpec& s) {
            for (const std::string& p : s.prerequisites)
                if (const WorkSpec* q = Find(p); q && q->state != State::Succeeded) return false;
            return true;
        }

        std::string NewId() {
            static std::mt19937_64 rng(std::random_device{}() ^ std::uint64_t(SystemNow()));
            std::uint64_t a = rng(), b = rng();
            a = (a & ~0xF000ull) | 0x4000ull;                              // version 4
            b = (b & ~(0xC0ull << 56)) | (0x80ull << 56);                  // the IETF variant
            char out[37];
            std::snprintf(out, sizeof out, "%08" PRIx32 "-%04" PRIx32 "-%04" PRIx32 "-%04" PRIx32 "-%012" PRIx64, std::uint32_t(a >> 32),
                          std::uint32_t((a >> 16) & 0xFFFF), std::uint32_t(a & 0xFFFF), std::uint32_t(b >> 48), std::uint64_t(b & 0xFFFFFFFFFFFFull));
            return out;
        }

        void Schedule(const WorkSpec& spec) {
            std::int64_t delay = std::max<std::int64_t>(NextRunTime(spec) - Now(), 0);
            Host().schedule(spec, delay);
        }

        int& SchedulerLimit() {
            static int limit = kMinSchedulerLimit;
            return limit;
        }
        int& ContentUriTriggerWorkersLimit() {
            static int limit = kDefaultContentUriTriggerWorkersLimit;
            return limit;
        }
        bool HasContentUriTriggers(const WorkSpec& s) { return !s.request.constraints.contentUriTriggers.empty(); }

        // Schedulers.schedule: hands enqueued works not scheduled yet to the platform, those with
        // content URI triggers all, the others while slots are free, longest enqueued first.
        void SchedulePending() {
            Database& db = Db();
            int used = 0;
            for (const WorkSpec& s : db.specs)
                if (s.scheduleRequested && !HasContentUriTriggers(s) && !IsFinished(s.state)) ++used;
            int slots = std::max(SchedulerLimit() - used, 0);
            std::vector<WorkSpec*> eligible;
            for (WorkSpec& s : db.specs)
                if (s.state == State::Enqueued && !s.scheduleRequested) eligible.push_back(&s);
            std::stable_sort(eligible.begin(), eligible.end(), [](const WorkSpec* a, const WorkSpec* b) { return a->lastEnqueueTime < b->lastEnqueueTime; });
            std::vector<WorkSpec> toSchedule;
            for (WorkSpec* s : eligible) {
                if (!HasContentUriTriggers(*s)) {
                    if (slots == 0) continue;
                    --slots;
                }
                s->scheduleRequested = true;
                toSchedule.push_back(*s);
            }
            if (toSchedule.empty()) return;
            Save();
            for (const WorkSpec& s : toSchedule) Schedule(s);
        }

        WorkInfo ToInfo(const WorkSpec& s) {
            WorkInfo i;
            i.id = s.id;
            i.state = s.state;
            i.tags = s.request.tags;
            std::sort(i.tags.begin(), i.tags.end());
            i.tags.erase(std::unique(i.tags.begin(), i.tags.end()), i.tags.end());
            i.outputData = s.output;
            if (auto it = Progress().find(s.id); it != Progress().end()) i.progress = it->second;
            i.runAttemptCount = s.runAttemptCount;
            i.generation = s.generation;
            i.constraints = s.request.constraints;
            i.initialDelayMillis = s.request.initialDelayMillis;
            if (s.Periodic()) i.periodicityInfo = WorkInfo::PeriodicityInfo{ s.request.repeatIntervalMillis, s.request.flexMillis };
            if (s.state == State::Enqueued) i.nextScheduleTimeMillis = NextRunTime(s);
            i.stopReason = s.stopReason;
            i.worker = s.request.worker;
            i.name = s.name;
            i.periodCount = s.periodCount;
            return i;
        }

        void StopRun(int jobId) {
            auto it = Runs().find(jobId);
            if (it == Runs().end()) return;
            Progress().erase(it->second->id);
            Runs().erase(it);   // cancels the worker's task
        }

        // CancelWorkRunnable.cancel: the work and every unfinished work after it.
        void CancelOne(const std::string& id) {
            std::vector<std::string> toCancel{ id };
            for (std::string& d : AllDependents(id)) toCancel.push_back(std::move(d));
            for (const std::string& c : toCancel) {
                WorkSpec* s = Find(c);
                if (!s || IsFinished(s->state)) continue;
                s->stopReason = s->state == State::Running ? kStopReasonCancelledByApp : kStopReasonNotStopped;
                s->state = State::Cancelled;
            }
            StopRun(JobId(id));
            Host().cancel(JobId(id));
        }

        // EnqueueRunnable.enqueueWorkWithPrerequisites.
        void EnqueueWork(const std::vector<WorkRequest>& work, std::vector<std::string> prerequisites, const std::string& name,
                         ExistingWorkPolicy policy) {
            Database& db = Db();
            const std::int64_t now = Now();
            bool hasPrerequisite = !prerequisites.empty(), completedAll = true, failed = false, cancelled = false;
            auto note = [&](State s) {
                completedAll = completedAll && s == State::Succeeded;
                if (s == State::Failed) failed = true;
                else if (s == State::Cancelled) cancelled = true;
            };
            for (const std::string& p : prerequisites) {
                const WorkSpec* s = Find(p);
                if (!s) {
                    // A unique chain wiped out meanwhile.
                    log::Error("kiln", "work: prerequisite {} does not exist; not enqueuing", p);
                    return;
                }
                note(s->state);
            }
            // Existing work policies apply to the start of a unique chain only.
            if (!name.empty() && !hasPrerequisite) {
                std::vector<std::string> existing = IdsForName(name);
                if (!existing.empty()) {
                    if (policy == ExistingWorkPolicy::Append || policy == ExistingWorkPolicy::AppendOrReplace) {
                        // After the chain's ends.
                        std::vector<std::string> ends;
                        for (const std::string& id : existing) {
                            if (HasDependents(id)) continue;
                            note(Find(id)->state);
                            ends.push_back(id);
                        }
                        if (policy == ExistingWorkPolicy::AppendOrReplace && (cancelled || failed)) {
                            // A new chain.
                            std::erase_if(db.specs, [&](const WorkSpec& s) { return s.name == name; });
                            ends.clear();
                            cancelled = failed = false;
                        }
                        prerequisites = std::move(ends);
                        hasPrerequisite = !prerequisites.empty();
                    } else {
                        if (policy == ExistingWorkPolicy::Keep) {
                            for (const std::string& id : existing) {
                                State s = Find(id)->state;
                                if (s == State::Enqueued || s == State::Running) return;
                            }
                        }
                        for (const std::string& id : existing)
                            if (const WorkSpec* s = Find(id); s && !IsFinished(s->state)) CancelOne(id);
                        std::erase_if(db.specs, [&](const WorkSpec& s) { return s.name == name; });
                    }
                }
            }
            std::vector<std::string> enqueued;
            for (const WorkRequest& r : work) {
                WorkSpec s;
                s.id = r.id;
                s.name = name;
                s.request = Clamped(r);
                if (hasPrerequisite) s.prerequisites = prerequisites;
                if (r.nextScheduleTimeOverride) {
                    s.nextScheduleTimeOverride = *r.nextScheduleTimeOverride;
                    s.overrideGeneration = 1;
                }
                if (hasPrerequisite && !completedAll) {
                    s.state = failed ? State::Failed : cancelled ? State::Cancelled : State::Blocked;
                } else {
                    // Dependent work gets its enqueue time when it is unblocked.
                    s.lastEnqueueTime = now;
                }
                if (s.state == State::Enqueued) enqueued.push_back(s.id);
                std::erase_if(db.specs, [&](const WorkSpec& o) { return o.id == s.id; });
                db.specs.push_back(std::move(s));
            }
            Save();
            SchedulePending();
        }

        // WorkerUpdater.updateWorkImpl.
        UpdateResult UpdateImpl(WorkRequest request) {
            WorkSpec* old = Find(request.id);
            if (!old) throw std::invalid_argument("work: no work with id " + request.id);
            if (IsFinished(old->state)) return UpdateResult::NotApplied;
            WorkRequest r = Clamped(std::move(request));
            if (old->Periodic() != r.Periodic())
                throw std::logic_error(std::string("work: can't update ") + (old->Periodic() ? "periodic" : "one-time") + " work to " +
                                       (r.Periodic() ? "periodic" : "one-time") + " work");
            const int jobId = JobId(old->id);
            const bool running = Runs().count(jobId) != 0;
            if (!running) Host().cancel(jobId);
            // State, attempts, enqueue time, periods and the override stay; the request changes.
            const bool overrides = r.nextScheduleTimeOverride.has_value() || r.clearNextScheduleTimeOverride;
            const std::int64_t override = r.nextScheduleTimeOverride.value_or(kNoOverride);
            old->request = std::move(r);
            ++old->generation;
            if (!running) old->scheduleRequested = false;
            if (overrides) {
                old->nextScheduleTimeOverride = override;
                ++old->overrideGeneration;
            }
            if (!running) Progress().erase(old->id);
            Save();
            SchedulePending();
            return running ? UpdateResult::AppliedForNextRun : UpdateResult::AppliedImmediately;
        }

        // enqueueUniquelyNamedPeriodic, for either kind of work.
        void EnqueueUpdating(const std::string& name, WorkRequest request) {
            std::vector<std::string> ids = IdsForName(name);
            if (ids.size() > 1) throw std::logic_error("work: can't apply the Update policy to a chain of work");
            if (request.id.empty()) request.id = NewId();
            if (ids.empty()) {
                EnqueueWork({ request }, {}, name, ExistingWorkPolicy::Keep);
                return;
            }
            const WorkSpec* current = Find(ids[0]);
            if (current->Periodic() != Clamped(request).Periodic())
                throw std::logic_error("work: can't update a unique work to another kind (periodic or one-time)");
            if (IsFinished(current->state)) {
                std::erase_if(Db().specs, [&](const WorkSpec& s) { return s.id == ids[0]; });
                EnqueueWork({ request }, {}, name, ExistingWorkPolicy::Keep);
                return;
            }
            request.id = current->id;
            (void)UpdateImpl(std::move(request));
        }

        // WorkerWrapper: what follows a finished run.
        void ResetOverride(WorkSpec& s, int startGeneration) {
            if (s.overrideGeneration == startGeneration) s.nextScheduleTimeOverride = kNoOverride;
        }
        void Reschedule(WorkSpec& s, int stopReason, int startGeneration) {
            s.state = State::Enqueued;
            s.lastEnqueueTime = Now();
            ResetOverride(s, startGeneration);
            s.stopReason = stopReason;
            s.scheduleRequested = false;
        }
        void ResetPeriodic(WorkSpec& s, int startGeneration) {
            s.lastEnqueueTime = Now();
            s.state = State::Enqueued;
            s.runAttemptCount = 0;
            ResetOverride(s, startGeneration);
            ++s.periodCount;
            s.scheduleRequested = false;
        }
        // iterativelyFailWorkAndDependents.
        void FailWithDependents(const std::string& id) {
            std::vector<std::string> ids{ id };
            for (std::string& d : AllDependents(id)) ids.push_back(std::move(d));
            for (const std::string& f : ids)
                if (WorkSpec* s = Find(f); s && s->state != State::Cancelled) s->state = State::Failed;
        }
        // setSucceeded: unblocks the work after it whose prerequisites have all succeeded.
        void Succeed(WorkSpec& s, Data output) {
            s.state = State::Succeeded;
            s.output = std::move(output);
            const std::string id = s.id;
            const std::int64_t now = Now();
            for (const std::string& d : DirectDependents(id)) {
                WorkSpec* dep = Find(d);
                if (dep && dep->state == State::Blocked && HasCompletedAllPrerequisites(*dep)) {
                    dep->state = State::Enqueued;
                    dep->lastEnqueueTime = now;
                }
            }
        }

        void Finish(int jobId, const std::string& id, Result result) {
            auto it = Runs().find(jobId);
            if (it == Runs().end() || it->second->id != id) return;   // stopped or replaced meanwhile
            const int startGeneration = it->second->overrideGeneration;
            // The system may have it to run again, from when it stopped the job of a long work.
            const bool rescheduled = std::exchange(it->second->jobStopped, false);
            if (auto ended = std::move(it->second->foregroundEnded)) { it->second->foregroundEnded = {}; ended(); }
            // The job's task has ended: drop it after this resume returns.
            rt::Dispatcher::Main().Post([run = std::shared_ptr<Running>(std::move(it->second))] {});
            Runs().erase(it);
            Progress().erase(id);
            if (WorkSpec* s = Find(id)) {
                if (s->state == State::Running) {
                    if (result.kind == Result::Kind::Retry) {
                        Reschedule(*s, kStopReasonNotStopped, startGeneration);
                    } else if (s->Periodic()) {
                        ResetPeriodic(*s, startGeneration);
                    } else if (result.kind == Result::Kind::Success) {
                        Succeed(*s, std::move(result.outputData));
                    } else {
                        FailWithDependents(id);
                        if (WorkSpec* f = Find(id)) {
                            ResetOverride(*f, startGeneration);
                            f->output = std::move(result.outputData);
                        }
                    }
                } else if (!IsFinished(s->state)) {
                    // Counted as stopped for an unknown reason.
                    Reschedule(*s, kStopReasonUnknown, startGeneration);
                }
            }
            // Otherwise the work was replaced (deleted) while it ran.
            Save();
            if (rescheduled) Host().cancel(jobId);
            Host().finished(jobId, false);
            // The next run, unblocked work, and work waiting for its slot.
            SchedulePending();
        }

        rt::Task<> Run(int jobId, std::string id, Worker worker, WorkContext context) {
            Result result = Result::Failure();
            const std::string name = context.worker;
            try {
                result = co_await worker(std::move(context));
            } catch (const std::exception& e) {
                log::Error("kiln", "work: worker {} failed: {}", name, e.what());
                result = Result::Failure();
            }
            Finish(jobId, id, std::move(result));
        }

        // A step after several chains: passes its merged input on (CombineContinuationsWorker).
        WorkerRegistration g_Combine(std::string(kCombineWorker), [](WorkContext c) -> rt::Task<Result> { co_return Result::Success(c.input); });

        std::vector<WorkInfo> Query(const WorkQuery& q) {
            auto has = [](const auto& list, const auto& v) { return std::find(list.begin(), list.end(), v) != list.end(); };
            std::vector<WorkInfo> out;
            for (const WorkSpec& s : Db().specs) {
                if (!q.states.empty() && !has(q.states, s.state)) continue;
                if (!q.ids.empty() && !has(q.ids, s.id)) continue;
                if (!q.tags.empty() && std::none_of(s.request.tags.begin(), s.request.tags.end(), [&](const std::string& t) { return has(q.tags, t); }))
                    continue;
                if (!q.uniqueWorkNames.empty() && (s.name.empty() || !has(q.uniqueWorkNames, s.name))) continue;
                out.push_back(ToInfo(s));
            }
            return out;
        }
        void CheckQuery(const WorkQuery& q) {
            if (q.ids.empty() && q.uniqueWorkNames.empty() && q.tags.empty() && q.states.empty())
                throw std::invalid_argument("work: a WorkQuery needs ids, unique work names, tags or states");
        }
    }

    // --- Data's neighbours ----------------------------------------------------------------------

    void WorkContext::SetProgress(const Data& progress) const {
        auto it = Runs().find(JobId(id));
        if (it == Runs().end() || it->second->id != id) {
            log::Warn("kiln", "work: progress for {} after its run ended is dropped", id);
            return;
        }
        Progress()[id] = progress;
        Changed();
    }

    void RegisterWorker(std::string name, Worker worker) {
        std::lock_guard lock(RegistryMutex());
        Registry()[std::move(name)] = std::move(worker);
    }

    WorkRequest Clamped(WorkRequest r) {
        r.backoffDelayMillis = std::clamp(r.backoffDelayMillis, kMinBackoffMillis, kMaxBackoffMillis);
        r.initialDelayMillis = std::max<std::int64_t>(r.initialDelayMillis, 0);
        r.keepResultsForAtLeastMillis = std::max<std::int64_t>(r.keepResultsForAtLeastMillis, 0);
        if (r.repeatIntervalMillis != 0) {
            // PeriodicWorkRequest / WorkSpec.setPeriodic.
            r.repeatIntervalMillis = std::max(r.repeatIntervalMillis, kMinPeriodicIntervalMillis);
            std::int64_t flex = r.flexMillis == 0 ? r.repeatIntervalMillis : r.flexMillis;
            r.flexMillis = std::clamp(flex, kMinPeriodicFlexMillis, r.repeatIntervalMillis);
            r.expedited = false;   // expedited work is one-time
        } else {
            r.flexMillis = 0;
            r.nextScheduleTimeOverride.reset();   // periodic work only
            r.clearNextScheduleTimeOverride = false;
        }
        if (r.initialDelayMillis > 0) r.expedited = false;
        return r;
    }

    std::int64_t NextRunTime(const WorkSpec& s) {
        const WorkRequest& r = s.request;
        // An override comes first (periodic work only).
        if (s.nextScheduleTimeOverride != kNoOverride && s.Periodic())
            return s.periodCount == 0 ? s.nextScheduleTimeOverride : std::max(s.nextScheduleTimeOverride, s.lastEnqueueTime + kMinPeriodicIntervalMillis);
        if (s.BackedOff()) {
            std::int64_t delay = r.backoffPolicy == BackoffPolicy::Linear
                ? r.backoffDelayMillis * s.runAttemptCount
                : std::int64_t(std::scalbn(float(r.backoffDelayMillis), s.runAttemptCount - 1));
            return s.lastEnqueueTime + std::min(delay, kMaxBackoffMillis);
        }
        if (s.Periodic()) {
            // The first run is not delayed by the interval, only by the initial delay; with a flex
            // shorter than the interval it waits for the flex window.
            std::int64_t schedule = s.periodCount == 0 ? s.lastEnqueueTime + r.initialDelayMillis
                                                       : s.lastEnqueueTime + r.repeatIntervalMillis;
            if (r.flexMillis != r.repeatIntervalMillis && s.periodCount == 0) schedule += r.repeatIntervalMillis - r.flexMillis;
            return schedule;
        }
        if (s.lastEnqueueTime == -1) return kNoOverride;   // never enqueued: not scheduled
        return s.lastEnqueueTime + r.initialDelayMillis;
    }

    int JobId(std::string_view id) {
        // FNV-1a, in [0x40000000, 0x7FFFFFFF]: away from the small ids apps pick by hand.
        std::uint32_t h = 2166136261u;
        for (char c : id) {
            h ^= std::uint8_t(c);
            h *= 16777619u;
        }
        return int((h & 0x3FFFFFFFu) | 0x40000000u);
    }

    namespace {
        constexpr std::int32_t kSpecFormat = 2;
        void WriteStrings(jvm::Writer& w, const std::vector<std::string>& v) {
            w.I32(std::int32_t(v.size()));
            for (const std::string& s : v) w.Str(s);
        }
        std::vector<std::string> ReadStrings(jvm::Reader& rd) {
            std::vector<std::string> v(rd.Count());
            for (std::string& s : v) s = rd.Str();
            return v;
        }
        template<typename E>
        E ReadEnum(jvm::Reader& rd, E last) {
            std::int32_t v = rd.I32();
            if (v < 0 || v > int(last)) throw jvm::CodecError("work: an unknown enum value in a WorkSpec");
            return E(v);
        }
    }

    std::vector<std::uint8_t> Encode(const WorkSpec& s) {
        jvm::Writer w;
        w.I32(kSpecFormat);
        w.Str(s.id);
        w.Str(s.name);
        const WorkRequest& r = s.request;
        w.Str(r.worker);
        w.Bytes(r.input.ToByteArray());
        WriteStrings(w, r.tags);
        const Constraints& c = r.constraints;
        w.I32(int(c.requiredNetwork));
        w.Bool(c.requiresCharging);
        w.Bool(c.requiresDeviceIdle);
        w.Bool(c.requiresBatteryNotLow);
        w.Bool(c.requiresStorageNotLow);
        w.I32(std::int32_t(c.contentUriTriggers.size()));
        for (const auto& t : c.contentUriTriggers) {
            w.Str(t.uri);
            w.Bool(t.isTriggeredForDescendants);
        }
        w.I64(c.contentTriggerUpdateDelayMillis);
        w.I64(c.contentTriggerMaxDelayMillis);
        w.I64(r.initialDelayMillis);
        w.I32(int(r.backoffPolicy));
        w.I64(r.backoffDelayMillis);
        w.Bool(r.backoffForSystemInterruptions);
        w.I64(r.repeatIntervalMillis);
        w.I64(r.flexMillis);
        w.Bool(r.nextScheduleTimeOverride.has_value());
        w.I64(r.nextScheduleTimeOverride.value_or(0));
        w.Bool(r.clearNextScheduleTimeOverride);
        w.Bool(r.expedited);
        w.I32(int(r.outOfQuotaPolicy));
        w.Str(r.inputMerger);
        w.I64(r.keepResultsForAtLeastMillis);
        w.I32(int(s.state));
        WriteStrings(w, s.prerequisites);
        w.Bytes(s.output.ToByteArray());
        w.I32(s.runAttemptCount);
        w.I32(s.periodCount);
        w.I32(s.generation);
        w.I64(s.lastEnqueueTime);
        w.I64(s.nextScheduleTimeOverride);
        w.I32(s.overrideGeneration);
        w.I32(s.stopReason);
        w.Bool(s.scheduleRequested);
        return w.Take();
    }

    WorkSpec Decode(const std::vector<std::uint8_t>& bytes) {
        jvm::Reader rd(bytes);
        if (rd.I32() != kSpecFormat) throw jvm::CodecError("work: an unknown WorkSpec format");
        WorkSpec s;
        s.id = rd.Str();
        s.name = rd.Str();
        WorkRequest& r = s.request;
        r.id = s.id;
        r.worker = rd.Str();
        r.input = Data::FromByteArray(rd.Bytes());
        r.tags = ReadStrings(rd);
        Constraints& c = r.constraints;
        c.requiredNetwork = ReadEnum(rd, NetworkType::TemporarilyUnmetered);
        c.requiresCharging = rd.Bool();
        c.requiresDeviceIdle = rd.Bool();
        c.requiresBatteryNotLow = rd.Bool();
        c.requiresStorageNotLow = rd.Bool();
        c.contentUriTriggers.resize(rd.Count());
        for (auto& t : c.contentUriTriggers) {
            t.uri = rd.Str();
            t.isTriggeredForDescendants = rd.Bool();
        }
        c.contentTriggerUpdateDelayMillis = rd.I64();
        c.contentTriggerMaxDelayMillis = rd.I64();
        r.initialDelayMillis = rd.I64();
        r.backoffPolicy = ReadEnum(rd, BackoffPolicy::Linear);
        r.backoffDelayMillis = rd.I64();
        r.backoffForSystemInterruptions = rd.Bool();
        r.repeatIntervalMillis = rd.I64();
        r.flexMillis = rd.I64();
        bool hasOverride = rd.Bool();
        std::int64_t override = rd.I64();
        if (hasOverride) r.nextScheduleTimeOverride = override;
        r.clearNextScheduleTimeOverride = rd.Bool();
        r.expedited = rd.Bool();
        r.outOfQuotaPolicy = ReadEnum(rd, OutOfQuotaPolicy::DropWorkRequest);
        r.inputMerger = rd.Str();
        r.keepResultsForAtLeastMillis = rd.I64();
        s.state = ReadEnum(rd, State::Cancelled);
        s.prerequisites = ReadStrings(rd);
        s.output = Data::FromByteArray(rd.Bytes());
        s.runAttemptCount = rd.I32();
        s.periodCount = rd.I32();
        s.generation = rd.I32();
        s.lastEnqueueTime = rd.I64();
        s.nextScheduleTimeOverride = rd.I64();
        s.overrideGeneration = rd.I32();
        s.stopReason = rd.I32();
        s.scheduleRequested = rd.Bool();
        if (rd.Remaining() != 0) throw jvm::CodecError("work: bytes left after the WorkSpec");
        return s;
    }

    // --- enqueueing ---------------------------------------------------------------------------

    struct WorkContinuation::Node {
        std::string name;
        ExistingWorkPolicy policy = ExistingWorkPolicy::Keep;
        std::vector<WorkRequest> work;
        std::vector<std::shared_ptr<Node>> parents;
        std::vector<std::string> ids, allIds;
        bool enqueued = false;
    };

    namespace {
        using NodePtr = std::shared_ptr<WorkContinuation::Node>;
        void CheckOneTime(const std::vector<WorkRequest>& work) {
            for (const WorkRequest& r : work)
                if (r.Periodic()) throw std::invalid_argument("work: a chain takes one-time work only");
        }
        // WorkContinuationImpl's constructor.
        NodePtr MakeNode(std::string name, ExistingWorkPolicy policy, std::vector<WorkRequest> work, std::vector<NodePtr> parents) {
            auto n = std::make_shared<WorkContinuation::Node>();
            n->name = std::move(name);
            n->policy = policy;
            n->parents = std::move(parents);
            for (const NodePtr& p : n->parents) n->allIds.insert(n->allIds.end(), p->allIds.begin(), p->allIds.end());
            for (WorkRequest& r : work) {
                if (policy == ExistingWorkPolicy::Replace && r.nextScheduleTimeOverride)
                    throw std::invalid_argument("work: a next schedule time override needs the Update (or Keep) policy");
                if (r.id.empty()) r.id = NewId();
                n->ids.push_back(r.id);
                n->allIds.push_back(r.id);
            }
            n->work = std::move(work);
            return n;
        }
        std::vector<std::string> PrerequisitesFor(const NodePtr& n) {
            std::vector<std::string> out;
            for (const NodePtr& p : n->parents)
                for (const std::string& id : p->ids)
                    if (std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
            return out;
        }
        bool HasCycles(const NodePtr& n, std::set<std::string>& visited) {
            visited.insert(n->ids.begin(), n->ids.end());
            for (const std::string& p : PrerequisitesFor(n))
                if (visited.count(p)) return true;
            for (const NodePtr& parent : n->parents)
                if (HasCycles(parent, visited)) return true;
            for (const std::string& id : n->ids) visited.erase(id);
            return false;
        }
        // checkContentUriTriggerWorkerLimits.
        void CheckContentUriTriggerLimit(const NodePtr& root) {
            int added = 0;
            std::vector<const WorkContinuation::Node*> stack{ root.get() };
            while (!stack.empty()) {
                const WorkContinuation::Node* n = stack.back();
                stack.pop_back();
                for (const WorkRequest& r : n->work) added += r.constraints.contentUriTriggers.empty() ? 0 : 1;
                for (const NodePtr& p : n->parents) stack.push_back(p.get());
            }
            if (added == 0) return;
            int enqueued = 0;
            for (const WorkSpec& s : Db().specs) enqueued += HasContentUriTriggers(s) && !IsFinished(s.state) ? 1 : 0;
            if (enqueued + added > ContentUriTriggerWorkersLimit())
                throw std::invalid_argument("work: too many works with content URI triggers: the limit is " +
                                            std::to_string(ContentUriTriggerWorkersLimit()) + ", " + std::to_string(enqueued) +
                                            " are enqueued and " + std::to_string(added) + " more were given (SetContentUriTriggerWorkersLimit)");
        }
        // EnqueueRunnable.processContinuation.
        void Process(const NodePtr& n) {
            for (const NodePtr& parent : n->parents) {
                // A chain may continue from steps enqueued before.
                if (!parent->enqueued) Process(parent);
            }
            EnqueueWork(n->work, PrerequisitesFor(n), n->name, n->policy);
            n->enqueued = true;
        }
    }

    WorkContinuation WorkContinuation::Then(WorkRequest request) const {
        std::vector<WorkRequest> v;
        v.push_back(std::move(request));
        return Then(std::move(v));
    }

    WorkContinuation WorkContinuation::Then(std::vector<WorkRequest> requests) const {
        if (requests.empty()) return *this;
        CheckOneTime(requests);
        return WorkContinuation(MakeNode(m_Node->name, ExistingWorkPolicy::Keep, std::move(requests), { m_Node }));
    }

    WorkContinuation WorkContinuation::Combine(std::vector<WorkContinuation> continuations) {
        if (continuations.empty()) throw std::invalid_argument("work: Combine needs at least one WorkContinuation");
        WorkRequest combined;
        combined.worker = std::string(kCombineWorker);
        combined.inputMerger = std::string(kArrayCreatingInputMerger);
        std::vector<NodePtr> parents;
        for (WorkContinuation& c : continuations) parents.push_back(std::move(c.m_Node));
        return WorkContinuation(MakeNode({}, ExistingWorkPolicy::Keep, { std::move(combined) }, std::move(parents)));
    }

    void WorkContinuation::Enqueue() const {
        std::set<std::string> visited;
        if (HasCycles(m_Node, visited)) throw std::logic_error("work: the WorkContinuation has cycles");
        CheckContentUriTriggerLimit(m_Node);
        Process(m_Node);
    }

    std::vector<WorkInfo> WorkContinuation::GetWorkInfos() const { return work::GetWorkInfos({ .ids = m_Node->allIds }); }
    rt::Flow<std::vector<WorkInfo>> WorkContinuation::GetWorkInfosFlow() const { return work::GetWorkInfosFlow({ .ids = m_Node->allIds }); }
    const std::vector<std::string>& WorkContinuation::Ids() const { return m_Node->ids; }

    WorkContinuation BeginWith(std::vector<WorkRequest> requests) {
        if (requests.empty()) throw std::invalid_argument("work: BeginWith needs at least one request");
        CheckOneTime(requests);
        return WorkContinuation(MakeNode({}, ExistingWorkPolicy::Keep, std::move(requests), {}));
    }

    WorkContinuation BeginUniqueWork(std::string name, ExistingWorkPolicy policy, std::vector<WorkRequest> requests) {
        if (requests.empty()) throw std::invalid_argument("work: BeginUniqueWork needs at least one request");
        if (policy == ExistingWorkPolicy::Update) throw std::invalid_argument("work: a chain can't use the Update policy");
        CheckOneTime(requests);
        return WorkContinuation(MakeNode(std::move(name), policy, std::move(requests), {}));
    }

    std::string Enqueue(WorkRequest request) {
        std::vector<WorkRequest> v;
        v.push_back(std::move(request));
        return Enqueue(std::move(v)).front();
    }

    std::vector<std::string> Enqueue(std::vector<WorkRequest> requests) {
        if (requests.empty()) return {};
        auto n = MakeNode({}, ExistingWorkPolicy::Keep, std::move(requests), {});
        CheckContentUriTriggerLimit(n);
        Process(n);
        return n->ids;
    }

    void EnqueueUniqueWork(std::string name, ExistingWorkPolicy policy, WorkRequest request) {
        std::vector<WorkRequest> v;
        v.push_back(std::move(request));
        EnqueueUniqueWork(std::move(name), policy, std::move(v));
    }

    void EnqueueUniqueWork(std::string name, ExistingWorkPolicy policy, std::vector<WorkRequest> requests) {
        if (requests.empty()) return;
        bool periodic = std::any_of(requests.begin(), requests.end(), [](const WorkRequest& r) { return r.Periodic(); });
        if (periodic && (policy == ExistingWorkPolicy::Append || policy == ExistingWorkPolicy::AppendOrReplace))
            throw std::invalid_argument("work: periodic work can't be appended to a chain");
        if (policy == ExistingWorkPolicy::Update) {
            if (requests.size() != 1) throw std::invalid_argument("work: the Update policy takes one request");
            EnqueueUpdating(name, std::move(requests.front()));
            return;
        }
        auto n = MakeNode(std::move(name), policy, std::move(requests), {});
        CheckContentUriTriggerLimit(n);
        Process(n);
    }

    UpdateResult UpdateWork(WorkRequest request) { return UpdateImpl(std::move(request)); }

    // --- cancelling and pruning -----------------------------------------------------------------

    namespace {
        template<typename P>
        void CancelWhere(P pred) {
            std::vector<std::string> ids;
            for (const WorkSpec& s : Db().specs)
                if (!IsFinished(s.state) && pred(s)) ids.push_back(s.id);
            for (const std::string& id : ids) CancelOne(id);
        }
    }

    void CancelWorkById(const std::string& id) {
        if (!Find(id)) return;
        CancelOne(id);
        Save();
        SchedulePending();   // slots freed
    }

    void CancelAllWorkByTag(const std::string& tag) {
        CancelWhere([&](const WorkSpec& s) { return std::find(s.request.tags.begin(), s.request.tags.end(), tag) != s.request.tags.end(); });
        Save();
        SchedulePending();   // slots freed
    }

    void CancelUniqueWork(const std::string& name) {
        CancelWhere([&](const WorkSpec& s) { return !name.empty() && s.name == name; });
        Save();
        SchedulePending();   // slots freed
    }

    void CancelAllWork() {
        CancelWhere([](const WorkSpec&) { return true; });
        Db().lastCancelAllTime = Now();
        Save();
        SchedulePending();   // slots freed
    }

    std::int64_t GetLastCancelAllTimeMillis() { return Db().lastCancelAllTime; }

    void PruneWork() {
        Database& db = Db();
        std::vector<std::string> gone;
        for (const WorkSpec& s : db.specs)
            if (IsFinished(s.state) && !HasUnfinishedDependents(db, s.id)) gone.push_back(s.id);
        std::erase_if(db.specs, [&](const WorkSpec& s) { return std::find(gone.begin(), gone.end(), s.id) != gone.end(); });
        Save();
    }

    // --- queries --------------------------------------------------------------------------------

    std::optional<WorkInfo> GetWorkInfoById(const std::string& id) {
        if (const WorkSpec* s = Find(id)) return ToInfo(*s);
        return std::nullopt;
    }
    std::vector<WorkInfo> GetWorkInfosByTag(const std::string& tag) { return Query({ .tags = { tag } }); }
    std::vector<WorkInfo> GetWorkInfosForUniqueWork(const std::string& name) { return Query({ .uniqueWorkNames = { name } }); }
    std::vector<WorkInfo> GetWorkInfos(const WorkQuery& query) {
        CheckQuery(query);
        return Query(query);
    }

    rt::Flow<std::optional<WorkInfo>> GetWorkInfoByIdFlow(std::string id) {
        return rt::DistinctUntilChanged(rt::Map(Changes().AsFlow(), [id = std::move(id)](const std::uint64_t&) { return GetWorkInfoById(id); }));
    }
    rt::Flow<std::vector<WorkInfo>> GetWorkInfosByTagFlow(std::string tag) { return GetWorkInfosFlow({ .tags = { std::move(tag) } }); }
    rt::Flow<std::vector<WorkInfo>> GetWorkInfosForUniqueWorkFlow(std::string name) { return GetWorkInfosFlow({ .uniqueWorkNames = { std::move(name) } }); }
    rt::Flow<std::vector<WorkInfo>> GetWorkInfosFlow(WorkQuery query) {
        CheckQuery(query);
        return rt::DistinctUntilChanged(rt::Map(Changes().AsFlow(), [query = std::move(query)](const std::uint64_t&) { return Query(query); }));
    }

    // --- the host -------------------------------------------------------------------------------

    void SetMaxSchedulerLimit(int limit) {
        if (limit < kMinSchedulerLimit) throw std::invalid_argument("work: the scheduler needs at least 20 slots");
        SchedulerLimit() = std::min(limit, kMaxSchedulerLimit);
    }
    void SetContentUriTriggerWorkersLimit(int limit) { ContentUriTriggerWorkersLimit() = std::max(limit, 0); }

    void SetWorkHost(WorkHost host) {
        if (!host.schedule) host = InProcessHost();
        if (!host.now) host.now = SystemNow;
        Host() = std::move(host);
        // The new host's works are read when next used.
        RawDb() = Database{};
        Progress().clear();
        Changed();
    }

    void StartJob(const std::string& id, const JobStart& start) {
        const int jobId = JobId(id);
        WorkSpec* s = Find(id);
        if (s && s->state == State::Running) {
            // A long work whose job the system stopped and runs again: the same run goes on, in this job.
            const auto it = Runs().find(jobId);
            if (it != Runs().end() && it->second->foregroundEnded) {
                it->second->jobStopped = false;
                return;
            }
        }
        if (!s || s->state != State::Enqueued) {
            // Cancelled, finished, blocked or forgotten since the job was scheduled.
            Host().finished(jobId, false);
            return;
        }
        if ((s->Periodic() || s->BackedOff()) && Now() < NextRunTime(*s)) {
            // Run before its time (the platform may run a job early): scheduled again.
            WorkSpec early = *s;
            Host().finished(jobId, false);
            Schedule(early);
            return;
        }
        Worker worker;
        {
            std::lock_guard lock(RegistryMutex());
            auto it = Registry().find(s->request.worker);
            if (it != Registry().end()) worker = it->second;
        }
        Data input = s->request.input;
        std::string failure;
        if (!worker) {
            failure = "no worker named " + s->request.worker + " (register it with a static work::WorkerRegistration)";
        } else if (!s->Periodic()) {
            // Its input and its prerequisites' outputs.
            std::vector<Data> inputs{ s->request.input };
            for (const std::string& p : s->prerequisites)
                if (const WorkSpec* q = Find(p)) inputs.push_back(q->output);
            try {
                input = detail::MergeInputs(s->request.inputMerger, inputs);
            } catch (const std::exception& e) {
                failure = std::string("its input cannot be merged: ") + e.what();
            }
        }
        StopRun(jobId);
        if (!failure.empty()) {
            log::Error("kiln", "work: {} fails: {}", id, failure);
            FailWithDependents(id);
            Save();
            Host().finished(jobId, false);
            SchedulePending();
            return;
        }
        // trySetRunning.
        WorkContext context{ s->id, s->name, s->request.worker, std::move(input), s->request.tags, s->runAttemptCount, s->generation,
                             s->periodCount, s->Periodic(), start.triggeredContentUris, start.triggeredContentAuthorities };
        s->state = State::Running;
        ++s->runAttemptCount;
        s->stopReason = kStopReasonNotStopped;
        auto run = std::make_unique<Running>();
        run->id = s->id;
        run->overrideGeneration = s->overrideGeneration;
        Running* r = run.get();
        Runs()[jobId] = std::move(run);
        Save();
        // Launched after it is recorded: a worker that finishes at once finds its run.
        r->job = rt::Launch(rt::Dispatcher::Main(), Run(jobId, id, std::move(worker), std::move(context)));
    }

    bool StopJob(int jobId, int stopReason) {
        auto it = Runs().find(jobId);
        if (it == Runs().end()) return false;
        // Processor.stopWork: the job's time is over, but not the service's. The system keeps the job,
        // so that the work runs again if this process dies.
        const bool lost = (stopReason >= kStopReasonConstraintBatteryNotLow && stopReason <= kStopReasonConstraintStorageNotLow) ||
            stopReason == kStopReasonCancelledByApp || stopReason == kStopReasonUser || stopReason == kStopReasonBackgroundRestriction;
        if (it->second->foregroundEnded && !lost) {
            it->second->jobStopped = true;
            return true;
        }
        const std::string id = it->second->id;
        const int startGeneration = it->second->overrideGeneration;
        StopRun(jobId);
        WorkSpec* s = Find(id);
        if (!s || IsFinished(s->state)) {
            Save();
            return false;
        }
        // resetWorkerStatus: enqueued again, keeping its enqueue time unless it backs off.
        if (s->request.backoffForSystemInterruptions) {
            Reschedule(*s, stopReason, startGeneration);
            s->scheduleRequested = true;   // the platform runs the job again itself
        } else {
            s->state = State::Enqueued;
            s->stopReason = stopReason;
        }
        Save();
        return true;
    }

    void StopForeground(const std::string& id, int stopReason) {
        const int jobId = JobId(id);
        const auto it = Runs().find(jobId);
        if (it == Runs().end() || it->second->id != id) return;
        const int startGeneration = it->second->overrideGeneration;
        StopRun(jobId);
        if (WorkSpec* s = Find(id); s && !IsFinished(s->state)) {
            if (s->request.backoffForSystemInterruptions) {
                Reschedule(*s, stopReason, startGeneration);
            } else {
                s->state = State::Enqueued;
                s->stopReason = stopReason;
                s->scheduleRequested = false;
            }
        }
        Save();
        Host().finished(jobId, false);
        SchedulePending();
    }

    const WorkSpec* detail::RunInForeground(const std::string& id, kiln::Function<void()> ended) {
        const auto it = Runs().find(JobId(id));
        const WorkSpec* s = it == Runs().end() || it->second->id != id ? nullptr : Find(id);
        if (s && !it->second->foregroundEnded) it->second->foregroundEnded = std::move(ended);
        return s;
    }

}
