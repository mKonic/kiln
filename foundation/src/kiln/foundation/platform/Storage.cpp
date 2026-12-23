#include "kiln/foundation/platform/Storage.h"

#include "kiln/Log.h"
#include "kiln/security/SecureStore.h"
#include "kiln/ui/AppDirectories.h"

#include <map>
#include <set>

namespace kiln::foundation::platform {

    namespace {
        // Those that are at work: a job that is dropped is cancelled.
        void LaunchKept(rt::Task<> task) {
            static auto* jobs = new std::vector<rt::Job>;
            std::erase_if(*jobs, [](const rt::Job& j) { return j.Done(); });
            jobs->push_back(rt::Launch(rt::Dispatcher::Main(), std::move(task)));
        }
        template<typename T, typename Make>
        T& Named(const std::string& name, Make make) {
            // One is never dropped: the app holds what it was given.
            static auto* all = new std::map<std::pair<std::uint64_t, std::string>, std::unique_ptr<T>>;
            auto& slot = (*all)[{ ui::AppDirectoriesRevision(), name }];
            if (!slot) slot = make();
            return *slot;
        }
        // Whether it worked; what went wrong is logged.
        rt::Task<> Saving(rt::Task<> work, std::string what, kiln::Function<void(bool)> saved) {
            bool ok = true;
            try {
                co_await std::move(work);
            } catch (const std::exception& e) {
                ok = false;
                log::Error("kiln", "{} was not saved: {}", what, e.what());
            }
            if (saved) saved(ok);
        }
        template<typename T, typename Store>
        rt::Task<> Follow(std::shared_ptr<Store> store, rt::State<T>* now, rt::State<bool>* loaded) {
            try {
                co_await store->Data().Collect(kiln::Function<void(const T&)>([now, loaded](const T& v) { now->Set(v); loaded->Set(true); }));
            } catch (const std::exception& e) {
                log::Error("kiln", "{} was not read: {}", store->Path(), e.what());
            }
        }
    }

    void SettingsChanges::SetTexts(const std::string& name, const std::vector<std::string>& values) {
        m_P.Set(datastore::StringSetKey(name), std::set<std::string>(values.begin(), values.end()));
    }
    Settings::Settings(const std::string& name) : m_Store(datastore::PreferencesDataStore::Open(name)), m_Now(m_Store->Current()),
        m_Follow(rt::Launch(rt::Dispatcher::Main(), Follow<datastore::Preferences>(m_Store, &m_Now, &m_Loaded))) {}
    std::vector<std::string> Settings::Names() const {
        std::vector<std::string> all;
        for (const auto& [name, value] : m_Now.Get().AsMap()) all.push_back(name);
        return all;
    }
    std::vector<std::string> Settings::Texts(const std::string& name) const {
        const auto set = m_Now.Get().Get(datastore::StringSetKey(name));
        return set ? std::vector<std::string>(set->begin(), set->end()) : std::vector<std::string>{};
    }
    void Settings::Edit(kiln::Function<void(SettingsChanges&)> change, kiln::Function<void(bool)> saved) {
        LaunchKept(Saving(m_Store->Edit([change = std::move(change)](datastore::MutablePreferences& p) {
            SettingsChanges edit(p);
            change(edit);
        }), m_Store->Path(), std::move(saved)));
    }
    Settings& OpenSettings(const std::string& name) { return Named<Settings>(name, [&] { return std::make_unique<Settings>(name); }); }

    TextFile::TextFile(const std::string& fileName, const std::string& initial)
        : m_Store(datastore::DataStoreFactory::Create(datastore::Serializer<std::string>{ initial, [](std::string_view b) { return std::string(b); }, [](const std::string& v) { return v; } },
                                                      datastore::DataStoreFile(fileName))),
          m_Now(initial), m_Follow(rt::Launch(rt::Dispatcher::Main(), Follow<std::string>(m_Store, &m_Now, &m_Loaded))) {}
    void TextFile::Edit(kiln::Function<std::string(const std::string&)> change, kiln::Function<void(bool)> saved) {
        LaunchKept(Saving([](std::shared_ptr<datastore::DataStore<std::string>> store, kiln::Function<std::string(const std::string&)> change) -> rt::Task<> {
            co_await store->UpdateData([change = std::move(change)](std::string current) { return change(current); });
        }(m_Store, std::move(change)), m_Store->Path(), std::move(saved)));
    }
    TextFile& OpenTextFile(const std::string& fileName, const std::string& initial) {
        return Named<TextFile>(fileName, [&] { return std::make_unique<TextFile>(fileName, initial); });
    }

    SecureStore& OpenSecureStore(const std::string& name) { return Named<SecureStore>(name, [&] { return std::make_unique<SecureStore>(name); }); }
    bool MakeKey(const std::string& alias, const security::KeyGenSpec& spec) { return security::GenerateKey(alias, spec); }
    bool DeleteKey(const std::string& alias) { return security::DeleteKey(alias); }
    bool HasKey(const std::string& alias) { return security::ContainsKey(alias); }
    std::vector<std::uint8_t> PublicKey(const std::string& alias) { return security::GetPublicKey(alias).value_or(std::vector<std::uint8_t>{}); }

    namespace {
        work::Data ToData(const std::vector<Extra>& values) {
            work::Data::Builder b;
            for (const auto& v : values) {
                if (v.text) b.PutString(v.name, v.text);
                else if (!v.texts.empty()) b.PutStringArray(v.name, work::Data::StringArray(v.texts.begin(), v.texts.end()));
                else if (v.boolValue) b.PutBoolean(v.name, *v.boolValue);
                else if (v.intValue) b.PutInt(v.name, *v.intValue);
                else if (v.i64) b.PutLong(v.name, *v.i64);
                else if (v.uri) b.PutString(v.name, v.uri);
                else if (!v.uris.empty()) b.PutStringArray(v.name, work::Data::StringArray(v.uris.begin(), v.uris.end()));
                else if (v.f64) b.PutDouble(v.name, *v.f64);
                else if (!v.i64s.empty()) b.PutLongArray(v.name, v.i64s);
                else if (!v.f64s.empty()) b.PutDoubleArray(v.name, v.f64s);
                else b.PutByteArray(v.name, std::vector<std::int8_t>(v.bytes.begin(), v.bytes.end()));
            }
            return b.Build();
        }
        std::vector<work::WorkRequest> ToRequests(const std::vector<Work>& all) {
            std::vector<work::WorkRequest> out;
            for (const auto& w : all) out.push_back(ToRequest(w));
            return out;
        }
        work::WorkQuery ToQuery(const WorkFilter& f) {
            using State = work::WorkInfo::State;
            return { f.ids, f.names, f.tags, f.unfinishedOnly ? std::vector<State>{ State::Enqueued, State::Running, State::Blocked } : f.states };
        }
    }
    work::WorkRequest ToRequest(const Work& w) {
        work::WorkRequest r;
        r.worker = w.worker;
        r.input = ToData(w.input);
        r.tags = w.tags;
        r.constraints.requiredNetwork = w.network;
        r.constraints.requiresCharging = w.requiresCharging;
        r.constraints.requiresDeviceIdle = w.requiresDeviceIdle;
        r.constraints.requiresBatteryNotLow = w.requiresBatteryNotLow;
        r.constraints.requiresStorageNotLow = w.requiresStorageNotLow;
        for (const auto& uri : w.contentUris) r.constraints.contentUriTriggers.push_back({ uri, true });
        for (const auto& uri : w.onlyContentUris) r.constraints.contentUriTriggers.push_back({ uri, false });
        r.constraints.contentTriggerUpdateDelayMillis = w.contentUpdateDelayMillis;
        r.constraints.contentTriggerMaxDelayMillis = w.contentMaxDelayMillis;
        r.initialDelayMillis = w.initialDelayMillis;
        r.backoffPolicy = w.linearBackoff ? work::BackoffPolicy::Linear : work::BackoffPolicy::Exponential;
        r.backoffDelayMillis = w.backoffDelayMillis;
        r.backoffForSystemInterruptions = w.backoffWhenStopped;
        r.nextScheduleTimeOverride = w.nextTimeMillis;
        r.clearNextScheduleTimeOverride = w.forgetNextTime;
        r.repeatIntervalMillis = w.repeatIntervalMillis;
        r.flexMillis = w.flexMillis;
        r.expedited = w.expedited;
        if (w.dropWhenOverQuota) r.outOfQuotaPolicy = work::OutOfQuotaPolicy::DropWorkRequest;
        if (w.collectInputs) r.inputMerger = work::kArrayCreatingInputMerger;
        if (!w.merger.empty()) r.inputMerger = w.merger;
        r.keepResultsForAtLeastMillis = w.keepResultsForAtLeastMillis;
        return r;
    }

    std::vector<std::string> WorkValues::Names() const {
        std::vector<std::string> all;
        for (const auto& [name, value] : m_D.KeyValueMap()) all.push_back(name);
        return all;
    }
    std::int64_t WorkValues::I64(const std::string& name, std::int64_t otherwise) const {
        const auto it = m_D.KeyValueMap().find(name);
        if (it == m_D.KeyValueMap().end()) return otherwise;
        if (const auto* v = std::get_if<std::int64_t>(&it->second)) return *v;
        if (const auto* v = std::get_if<std::int32_t>(&it->second)) return *v;
        if (const auto* v = std::get_if<std::int8_t>(&it->second)) return *v;
        return otherwise;
    }
    double WorkValues::F64(const std::string& name, double otherwise) const {
        const auto it = m_D.KeyValueMap().find(name);
        if (it == m_D.KeyValueMap().end()) return otherwise;
        if (const auto* v = std::get_if<double>(&it->second)) return *v;
        if (const auto* v = std::get_if<float>(&it->second)) return *v;
        return otherwise;
    }
    namespace {
        // The value of `name` as a list of T: from a list of any of From, or one of them.
        template<typename T, typename... From>
        std::vector<T> ListOf(const work::Data& d, const std::string& name) {
            std::vector<T> all;
            const auto it = d.KeyValueMap().find(name);
            if (it == d.KeyValueMap().end()) return all;
            const auto from = [&]<typename F>(std::type_identity<F>) {
                if (const auto* v = std::get_if<F>(&it->second)) all.push_back(T(*v));
                if (const auto* v = std::get_if<std::vector<F>>(&it->second)) for (const auto& one : *v) all.push_back(T(one));
            };
            (from(std::type_identity<From>{}), ...);
            return all;
        }
    }
    std::vector<std::string> WorkValues::Texts(const std::string& name) const {
        std::vector<std::string> all;
        const auto it = m_D.KeyValueMap().find(name);
        if (it == m_D.KeyValueMap().end()) return all;
        if (const auto* v = std::get_if<std::string>(&it->second)) all.push_back(*v);
        if (const auto* v = std::get_if<work::Data::StringArray>(&it->second)) for (const auto& t : *v) all.push_back(t.value_or(""));
        return all;
    }
    // Flags too, as 0 and 1.
    std::vector<std::int64_t> WorkValues::I64s(const std::string& name) const { return ListOf<std::int64_t, bool, std::int8_t, std::int32_t, std::int64_t>(m_D, name); }
    std::vector<double> WorkValues::F64s(const std::string& name) const { return ListOf<double, float, double>(m_D, name); }
    std::vector<std::uint8_t> WorkValues::Bytes(const std::string& name) const {
        const auto b = m_D.GetByteArray(name);
        return b ? std::vector<std::uint8_t>(b->begin(), b->end()) : std::vector<std::uint8_t>{};
    }

    namespace {
        // Runs are kept until Finish, also when the system stopped them before.
        std::map<WorkRun*, std::shared_ptr<WorkRun>>& Runs() {
            static auto* runs = new std::map<WorkRun*, std::shared_ptr<WorkRun>>;
            return *runs;
        }
    }
    void WorkRun::SetProgress(const std::vector<Extra>& progress) const { m_Context.SetProgress(ToData(progress)); }
    bool WorkRun::SetForeground(const ui::Notification& notification, work::ForegroundServiceType type) const { return m_Context.SetForeground(notification, type); }
    void WorkRun::Finish(work::Result::Kind kind, const std::vector<Extra>& output) {
        rt::Dispatcher::Ui().PostFromAnyThread([this, r = work::Result{ kind, ToData(output) }] {
            const auto it = Runs().find(this);
            if (it == Runs().end()) return;
            const std::shared_ptr<WorkRun> self = std::move(it->second);
            Runs().erase(it);
            self->m_Result.TrySend(r);
        });
    }
    void RegisterWork(const std::string& name, kiln::Function<void(WorkRun&)> run) {
        work::RegisterWorker(name, [run = std::move(run)](work::WorkContext c) -> rt::Task<work::Result> {
            struct Stop {
                std::shared_ptr<WorkRun> r;
                bool finished = false;
                ~Stop() {
                    r->m_Stopped = true;
                    if (auto stop = std::exchange(r->m_OnStop, {}); stop && !finished) stop();
                }
            };
            return [](kiln::Function<void(WorkRun&)> run, std::shared_ptr<WorkRun> r) -> rt::Task<work::Result> {
                Stop stop{ r };
                Runs()[r.get()] = r;
                run(*r);
                auto result = co_await r->m_Result.Next();
                stop.finished = true;
                co_return result ? *result : work::Result::Failure();
            }(run, std::make_shared<WorkRun>(std::move(c)));
        });
    }

    void WorkInputs::Give(const std::vector<Extra>& values) { m_Given = ToData(values); }
    void RegisterWorkMerger(const std::string& name, kiln::Function<void(WorkInputs&)> merge) {
        work::RegisterInputMerger(name, [merge = std::move(merge)](const std::vector<work::Data>& all) {
            WorkInputs inputs(all);
            merge(inputs);
            return std::move(inputs.m_Given);
        });
    }

    WorkChain WorkChain::With(const WorkChain& other) const { return WorkChain(work::WorkContinuation::Combine({ m_C, other.m_C })); }
    WorkList WorkChain::Works() const { return WorkList(m_C.GetWorkInfos()); }
    WorkChain WorkChain::Then(const std::vector<Work>& next) const { return WorkChain(m_C.Then(ToRequests(next))); }
    WorkChain BeginWork(const std::vector<Work>& first, const std::string& uniqueName, work::ExistingWorkPolicy policy) {
        return WorkChain(uniqueName.empty() ? work::BeginWith(ToRequests(first)) : work::BeginUniqueWork(uniqueName, policy, ToRequests(first)));
    }
    std::string StartWork(const Work& w, const std::string& uniqueName, work::ExistingWorkPolicy policy) {
        if (uniqueName.empty()) return work::Enqueue(ToRequest(w));
        if (w.repeatIntervalMillis != 0) {
            // A periodic work is never in a chain.
            work::EnqueueUniqueWork(uniqueName, policy, ToRequest(w));
            const auto infos = work::GetWorkInfosForUniqueWork(uniqueName);
            return infos.empty() ? std::string() : infos.back().id;
        }
        const auto chain = work::BeginUniqueWork(uniqueName, policy, { ToRequest(w) });
        chain.Enqueue();
        return chain.Ids().empty() ? std::string() : chain.Ids().front();
    }
    work::UpdateResult UpdateWork(const std::string& id, const Work& w) {
        auto r = ToRequest(w);
        r.id = id;
        return work::UpdateWork(std::move(r));
    }
    void CancelWorkById(const std::string& id) { work::CancelWorkById(id); }
    void CancelWorkByTag(const std::string& tag) { work::CancelAllWorkByTag(tag); }
    void CancelWork(const std::string& uniqueName) { work::CancelUniqueWork(uniqueName); }
    void CancelAllWork() { work::CancelAllWork(); }
    bool IsWorkScheduled(const std::string& uniqueName) {
        for (const work::WorkInfo& i : work::GetWorkInfosForUniqueWork(uniqueName))
            if (!work::IsFinished(i.state)) return true;
        return false;
    }
    void PruneWork() { work::PruneWork(); }
    std::int64_t LastWorkCancelMillis() { return work::GetLastCancelAllTimeMillis(); }
    void SetMaxScheduledWorks(int count) { work::SetMaxSchedulerLimit(std::max(count, work::kMinSchedulerLimit)); }
    void SetMaxContentWorks(int count) { work::SetContentUriTriggerWorkersLimit(count); }

    Work WorkList::Requirements(int index) const {
        const auto& c = At(index).constraints;
        Work w;
        w.network = c.requiredNetwork;
        w.requiresCharging = c.requiresCharging;
        w.requiresDeviceIdle = c.requiresDeviceIdle;
        w.requiresBatteryNotLow = c.requiresBatteryNotLow;
        w.requiresStorageNotLow = c.requiresStorageNotLow;
        return w;
    }

    WorkList FindWork(const WorkFilter& f) { return WorkList(work::GetWorkInfos(ToQuery(f))); }
    void OnWork(const WorkFilter& f, kiln::Function<void(const WorkList&)> callback, rt::Key key) {
        using Callback = kiln::Function<void(const WorkList&)>;
        auto& c = *rt::Composition::Current();
        auto latest = c.Remember<std::shared_ptr<Callback>>([] { return std::make_shared<Callback>(); }, {}, key);
        *latest = std::move(callback);
        std::string what;
        for (const auto* list : { &f.ids, &f.names, &f.tags }) { for (const auto& s : *list) what += s + '\n'; what += '\r'; }
        for (const auto s : f.states) what += char('0' + int(s));
        c.LaunchedEffect(rt::Keys(what, f.unfinishedOnly), [latest, query = ToQuery(f)] {
            return [](std::shared_ptr<Callback> latest, work::WorkQuery query) -> rt::Task<> {
                co_await work::GetWorkInfosFlow(std::move(query)).Collect([latest](const std::vector<work::WorkInfo>& all) { if (*latest) (*latest)(WorkList(all)); });
            }(latest, query);
        }, key);
    }

    AlarmList PendingAlarms() { return AlarmList(alarm::Pending()); }

}
