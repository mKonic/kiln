#pragma once

// What an app keeps and what it does in the background, as values and callbacks, for languages other than
// C++ (kiln_platform.h). C++ apps use datastore/, security/ and work/.

#include <kiln/Function.h>

#include "kiln/Internal.h"
#include "kiln/LongLived.h"
#include "kiln/datastore/DataStore.h"
#include "kiln/datastore/Preferences.h"
#include "kiln/foundation/platform/Launchers.h"
#include "kiln/runtime/Channel.h"
#include "kiln/runtime/Composition.h"
#include "kiln/runtime/State.h"
#include "kiln/security/SecureStore.h"
#include "kiln/security/KeyStore.h"
#include "kiln/ui/Notifications.h"
#include "kiln/work/Alarm.h"
#include "kiln/work/Work.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kiln::foundation::platform {

    // --- Settings: several values in one file -------------------------------------------------------

    // Several changes at once, from what is there now.
    class SettingsChanges {
    public:
        explicit SettingsChanges(datastore::MutablePreferences& p) : m_P(p) {}
        bool Has(const std::string& name) const { return m_P.AsMap().contains(name); }
        std::optional<std::string> Text(const std::string& name) const { return m_P.Get(datastore::StringKey(name)); }
        std::int64_t I64(const std::string& name, std::int64_t otherwise = 0) const { return m_P.Get(datastore::LongKey(name)).value_or(otherwise); }
        double F64(const std::string& name, double otherwise = 0.0) const { return m_P.Get(datastore::DoubleKey(name)).value_or(otherwise); }
        bool Bool(const std::string& name, bool otherwise = false) const { return m_P.Get(datastore::BoolKey(name)).value_or(otherwise); }
        void SetText(const std::string& name, const std::string& value) { m_P.Set(datastore::StringKey(name), value); }
        void SetI64(const std::string& name, std::int64_t value) { m_P.Set(datastore::LongKey(name), value); }
        void SetF64(const std::string& name, double value) { m_P.Set(datastore::DoubleKey(name), value); }
        void SetBool(const std::string& name, bool value) { m_P.Set(datastore::BoolKey(name), value); }
        void SetTexts(const std::string& name, const std::vector<std::string>& values);
        void SetBytes(const std::string& name, const std::vector<std::uint8_t>& value) { m_P.Set(datastore::ByteArrayKey(name), value); }
        void Remove(const std::string& name) { m_P.Remove(datastore::StringKey(name)); }
        void Clear() { m_P.Clear(); }
    private:
        datastore::MutablePreferences& m_P;
    };
    // Values by name in one file (DataStore). Content that reads one runs again when it changes. Until the
    // file is read, and for a name without a value, there is `otherwise`. What is set is
    // there a moment later, once it is written; inside Edit, at once.
    class Settings : public LongLived {
    public:
        // The file has been read: until then nothing is there.
        bool IsLoaded() const { return m_Loaded.Get(); }
        std::vector<std::string> Names() const;
        bool Has(const std::string& name) const { return m_Now.Get().AsMap().contains(name); }
        std::optional<std::string> Text(const std::string& name) const { return m_Now.Get().Get(datastore::StringKey(name)); }
        std::int64_t I64(const std::string& name, std::int64_t otherwise = 0) const { return m_Now.Get().Get(datastore::LongKey(name)).value_or(otherwise); }
        double F64(const std::string& name, double otherwise = 0.0) const { return m_Now.Get().Get(datastore::DoubleKey(name)).value_or(otherwise); }
        bool Bool(const std::string& name, bool otherwise = false) const { return m_Now.Get().Get(datastore::BoolKey(name)).value_or(otherwise); }
        // Texts of which each is there once, sorted.
        std::vector<std::string> Texts(const std::string& name) const;
        std::vector<std::uint8_t> Bytes(const std::string& name) const { return m_Now.Get().Get(datastore::ByteArrayKey(name)).value_or(std::vector<std::uint8_t>{}); }
        // One change, written in the order they were made.
        void SetText(const std::string& name, const std::string& value) { Edit([=](SettingsChanges& c) { c.SetText(name, value); }); }
        void SetI64(const std::string& name, std::int64_t value) { Edit([=](SettingsChanges& c) { c.SetI64(name, value); }); }
        void SetF64(const std::string& name, double value) { Edit([=](SettingsChanges& c) { c.SetF64(name, value); }); }
        void SetBool(const std::string& name, bool value) { Edit([=](SettingsChanges& c) { c.SetBool(name, value); }); }
        void Remove(const std::string& name) { Edit([=](SettingsChanges& c) { c.Remove(name); }); }
        void Clear() { Edit([](SettingsChanges& c) { c.Clear(); }); }
        // Several at once, from what is there now. `saved` gets whether it is on the disk.
        void Edit(kiln::Function<void(SettingsChanges& changes)> change, kiln::Function<void(bool)> saved = {});
        KILN_INTERNAL explicit Settings(const std::string& name);
    private:
        std::shared_ptr<datastore::PreferencesDataStore> m_Store;
        rt::State<datastore::Preferences> m_Now;
        rt::State<bool> m_Loaded{ false };
        rt::Job m_Follow;
    };
    // The same one for the same name.
    Settings& OpenSettings(const std::string& name);

    // --- A file of your own ---------------------------------------------------------------------------

    // One text, such as JSON, that is written whole or not at all. Content that reads it runs again when
    // it changes.
    class TextFile : public LongLived {
    public:
        // The file has been read: until then the text is the first one.
        bool IsLoaded() const { return m_Loaded.Get(); }
        std::string Content() const { return m_Now.Get(); }
        // `change` gets the text and gives the new one. One change waits for the one before it.
        void Edit(kiln::Function<std::string(const std::string& current)> change, kiln::Function<void(bool)> saved = {});
        KILN_INTERNAL TextFile(const std::string& fileName, const std::string& initial);
    private:
        std::shared_ptr<datastore::DataStore<std::string>> m_Store;
        rt::State<std::string> m_Now;
        rt::State<bool> m_Loaded{ false };
        rt::Job m_Follow;
    };
    // The same one for the same file, which is in the app's private folder.
    TextFile& OpenTextFile(const std::string& fileName, const std::string& initial = {});

    // --- Secrets and keys -----------------------------------------------------------------------------

    // Texts encrypted with a key the device's secure hardware keeps, in one file that is left out of backups.
    class SecureStore : public LongLived {
    public:
        std::optional<std::string> Text(const std::string& name) const { return m_Store->Get(name); }
        void SetText(const std::string& name, const std::string& value) { m_Store->Set(name, value); }
        void Remove(const std::string& name) { m_Store->Remove(name); }
        void Clear() { m_Store->Clear(); }
        std::vector<std::string> Names() const { return m_Store->Keys(); }
        // False where the device cannot keep them: they are then lost when the app ends.
        bool IsPersistent() const { return m_Store->Persistent(); }
        KILN_INTERNAL explicit SecureStore(const std::string& name) : m_Store(security::SecureStore::Open(name)) {}
    private:
        std::shared_ptr<security::SecureStore> m_Store;
    };
    // The same one for the same name.
    SecureStore& OpenSecureStore(const std::string& name);

    // A key that never leaves the device's secure hardware, for a CryptoObject (Android Keystore). False
    // when the device cannot make it.
    bool MakeKey(const std::string& alias, const security::KeyGenSpec& spec);
    bool DeleteKey(const std::string& alias);
    bool HasKey(const std::string& alias);
    // The public half of an EC or RSA key (X.509); empty when there is none.
    std::vector<std::uint8_t> PublicKey(const std::string& alias);

    // --- Background work --------------------------------------------------------------------------------

    struct Work {
        std::string worker;                      // the name it was registered with
        std::vector<Extra> input;
        std::vector<std::string> tags;
        work::NetworkType network = work::NetworkType::NotRequired;
        bool requiresCharging = false, requiresDeviceIdle = false, requiresBatteryNotLow = false, requiresStorageNotLow = false;
        std::vector<std::string> contentUris;    // runs when one of these, or something in them, changes
        std::vector<std::string> onlyContentUris;    // the same, for these themselves and not what is in them
        std::int64_t contentUpdateDelayMillis = -1;  // how long after the last change; -1: the system's choice
        std::int64_t contentMaxDelayMillis = -1;     // and at most how long after the first
        std::int64_t initialDelayMillis = 0;
        bool linearBackoff = false;              // each retry waits longer by the delay, not twice as long
        std::int64_t backoffDelayMillis = work::kDefaultBackoffDelayMillis;
        bool backoffWhenStopped = false;         // also waits longer after the system stopped it
        std::int64_t repeatIntervalMillis = 0;   // again and again when it is not 0: 15 minutes or more
        std::int64_t flexMillis = 0;             // runs only in the last part of the interval
        bool expedited = false;                  // starts as soon as it can, also when the app is not in front
        bool dropWhenOverQuota = false;          // an expedited one is dropped when it may not start at once
        std::optional<std::int64_t> nextTimeMillis;  // a repeated one: its next run at this time (ms since 1970) instead, once
        bool forgetNextTime = false;             // UpdateWork: without the nextTimeMillis given before
        bool collectInputs = false;              // in a chain: the same value of several becomes a list
        std::string merger;                      // or as RegisterWorkMerger's function of this name makes it
        std::int64_t keepResultsForAtLeastMillis = 0;
    };
    KILN_INTERNAL work::WorkRequest ToRequest(const Work& w);

    // Values a work is given, or gives.
    class WorkValues {
    public:
        explicit WorkValues(work::Data d) : m_D(std::move(d)) {}
        std::vector<std::string> Names() const;
        std::optional<std::string> Text(const std::string& name) const { return m_D.GetString(name); }
        std::int64_t I64(const std::string& name, std::int64_t otherwise = 0) const;
        double F64(const std::string& name, double otherwise = 0.0) const;
        bool Bool(const std::string& name, bool otherwise = false) const { return m_D.GetBoolean(name, otherwise); }
        // Lists; a single value is a list of one.
        std::vector<std::string> Texts(const std::string& name) const;
        std::vector<std::int64_t> I64s(const std::string& name) const;
        std::vector<double> F64s(const std::string& name) const;
        std::vector<std::uint8_t> Bytes(const std::string& name) const;
    private:
        work::Data m_D;
    };
    // One run of a work, valid until Finish: call that exactly once, from any thread.
    class WorkRun : public LongLived {
    public:
        std::string Id() const { return m_Context.id; }
        std::string Name() const { return m_Context.name; }
        std::vector<std::string> Tags() const { return m_Context.tags; }
        WorkValues Input() const { return WorkValues(m_Context.input); }
        // 0 the first time; one more after each retry.
        int Attempt() const { return m_Context.runAttemptCount; }
        // What changed, for one that waited for contentUris.
        std::vector<std::string> ChangedUris() const { return m_Context.triggeredContentUris; }
        std::vector<std::string> ChangedAuthorities() const { return m_Context.triggeredContentAuthorities; }
        std::string Worker() const { return m_Context.worker; }
        // How often UpdateWork changed it.
        int Generation() const { return m_Context.generation; }
        // One that repeats, and how often it did.
        bool IsRepeated() const { return m_Context.periodic; }
        int PeriodCount() const { return m_Context.periodCount; }
        // On the main thread.
        void SetProgress(const std::vector<Extra>& progress) const;
        // It may take longer than ten minutes, and shows this while it does; again to change what it shows. False
        // when the system does not allow it: it then goes on as before. On the main thread.
        bool SetForeground(const ui::Notification& notification, work::ForegroundServiceType type = work::ForegroundServiceType::DataSync) const;
        // The system took it back, or it was cancelled: stop, and Finish.
        bool IsStopped() const { return m_Stopped; }
        // Called when that happens, before Finish. On the main thread.
        void OnStop(kiln::Function<void()> stop) { m_OnStop = std::move(stop); }
        void Finish(work::Result::Kind result, const std::vector<Extra>& output = {});
        KILN_INTERNAL explicit WorkRun(work::WorkContext c) : m_Context(std::move(c)) {}
        KILN_INTERNAL work::WorkContext m_Context;
        KILN_INTERNAL std::atomic<bool> m_Stopped{ false };
        KILN_INTERNAL rt::Channel<work::Result> m_Result{ 1 };
        KILN_INTERNAL kiln::Function<void()> m_OnStop;
    };
    // As the app starts, also when it starts in the background. `run` starts on the main thread.
    void RegisterWork(const std::string& name, kiln::Function<void(WorkRun& run)> run);

    // What the works before one in a chain gave, its own input first.
    class WorkInputs {
    public:
        KILN_INTERNAL explicit WorkInputs(const std::vector<work::Data>& all) : m_All(all) {}
        int Count() const { return int(m_All.size()); }
        WorkValues At(int index) const { return WorkValues(m_All.at(std::size_t(index))); }
        // The one input that is made of them.
        void Give(const std::vector<Extra>& values);
        KILN_INTERNAL work::Data m_Given;
    private:
        const std::vector<work::Data>& m_All;
    };
    // As the app starts, like RegisterWork: `merge` calls Give, for the works whose merger is `name`.
    void RegisterWorkMerger(const std::string& name, kiln::Function<void(WorkInputs& inputs)> merge);

    class WorkList;
    // Works one after another, those of one step together.
    class WorkChain {
    public:
        explicit WorkChain(work::WorkContinuation c) : m_C(std::move(c)) {}
        // Gives the longer chain.
        WorkChain Then(const std::vector<Work>& next) const;
        // What comes after waits for both chains, and is given the outputs of both.
        WorkChain With(const WorkChain& other) const;
        // All of them, once enqueued.
        WorkList Works() const;
        // Their ids, step by step.
        std::vector<std::string> Ids() const { return m_C.Ids(); }
        void Enqueue() const { m_C.Enqueue(); }
    private:
        work::WorkContinuation m_C;
    };
    // `uniqueName`: `policy` says what happens when there is one already.
    WorkChain BeginWork(const std::vector<Work>& first, const std::string& uniqueName = {}, work::ExistingWorkPolicy policy = work::ExistingWorkPolicy::Keep);
    // Its id.
    std::string StartWork(const Work& work, const std::string& uniqueName = {}, work::ExistingWorkPolicy policy = work::ExistingWorkPolicy::Keep);
    // Changes one that is waiting, also its worker or when it runs.
    work::UpdateResult UpdateWork(const std::string& id, const Work& work);
    void CancelWorkById(const std::string& id);
    void CancelWorkByTag(const std::string& tag);
    // Of a uniqueName.
    void CancelWork(const std::string& uniqueName);
    void CancelAllWork();
    bool IsWorkScheduled(const std::string& uniqueName);
    // Forgets those that are finished.
    void PruneWork();
    // When all works were last cancelled (ms since 1970); 0: never.
    std::int64_t LastWorkCancelMillis();
    // How many works the system knows of at once, 20 to 50; the others wait.
    void SetMaxScheduledWorks(int count);
    // How many unfinished works with contentUris there may be (8).
    void SetMaxContentWorks(int count);

    // Which works: those in every list that is given.
    struct WorkFilter {
        std::vector<std::string> ids, names, tags;
        std::vector<work::WorkInfo::State> states;
        bool unfinishedOnly = false;             // instead of states
    };
    class WorkList {
    public:
        explicit WorkList(std::vector<work::WorkInfo> all) : m_All(std::move(all)) {}
        int Count() const { return int(m_All.size()); }
        std::string Id(int index) const { return At(index).id; }
        std::string Name(int index) const { return At(index).name; }
        work::WorkInfo::State State(int index) const { return At(index).state; }
        std::vector<std::string> Tags(int index) const { return At(index).tags; }
        int Attempts(int index) const { return At(index).runAttemptCount; }
        WorkValues Progress(int index) const { return WorkValues(At(index).progress); }
        WorkValues Output(int index) const { return WorkValues(At(index).outputData); }
        // ms since 1970; the largest number when it is not waiting.
        std::int64_t NextTimeMillis(int index) const { return At(index).nextScheduleTimeMillis; }
        int StopReason(int index) const { return At(index).stopReason; }      // WorkInfo.STOP_REASON_*
        std::string Worker(int index) const { return At(index).worker; }
        int Generation(int index) const { return At(index).generation; }
        int PeriodCount(int index) const { return At(index).periodCount; }
        std::int64_t InitialDelayMillis(int index) const { return At(index).initialDelayMillis; }
        // 0: once.
        std::int64_t RepeatIntervalMillis(int index) const { return At(index).periodicityInfo ? At(index).periodicityInfo->repeatIntervalMillis : 0; }
        std::int64_t FlexMillis(int index) const { return At(index).periodicityInfo ? At(index).periodicityInfo->flexIntervalMillis : 0; }
        // What it waits for: only the network and the requires* fields are set.
        Work Requirements(int index) const;
    private:
        const work::WorkInfo& At(int index) const { return m_All.at(std::size_t(index)); }
        std::vector<work::WorkInfo> m_All;
    };
    WorkList FindWork(const WorkFilter& filter = {});
    // While the content shows: now and at each change.
    void OnWork(const WorkFilter& filter, kiln::Function<void(const WorkList& works)> callback, rt::Key key = {});

    // --- Alarms -----------------------------------------------------------------------------------------

    class AlarmList {
    public:
        explicit AlarmList(std::vector<alarm::Alarm> all) : m_All(std::move(all)) {}
        int Count() const { return int(m_All.size()); }
        std::string Name(int index) const { return m_All.at(std::size_t(index)).name; }
        std::int64_t TimeMillis(int index) const { return m_All.at(std::size_t(index)).triggerAtMillis; }
        std::string Payload(int index) const { return m_All.at(std::size_t(index)).payload; }
        bool IsExact(int index) const { return alarm::IsExact(m_All.at(std::size_t(index)).kind); }
    private:
        std::vector<alarm::Alarm> m_All;
    };
    AlarmList PendingAlarms();

}
