#include "kiln/sqlite/plain/Database.h"

#include "kiln/runtime/Task.h"

namespace kiln::sqlite::plain {

    void Statement::BindText(int i, const std::string& v) { m_C.Try([&] { m_S.BindText(i, v); }); }
    void Statement::BindLong(int i, std::int64_t v) { m_C.Try([&] { m_S.BindLong(i, v); }); }
    void Statement::BindDouble(int i, double v) { m_C.Try([&] { m_S.BindDouble(i, v); }); }
    void Statement::BindBlob(int i, const std::vector<std::uint8_t>& v) { m_C.Try([&] { m_S.BindBlob(i, v); }); }
    void Statement::BindNull(int i) { m_C.Try([&] { m_S.BindNull(i); }); }
    bool Statement::Step() { return m_C.Try([&] { return m_S.Step(); }); }
    std::string Statement::GetText(int i) { return m_C.Try([&] { return m_S.GetText(i); }); }
    std::int64_t Statement::GetLong(int i) { return m_C.Try([&] { return m_S.GetLong(i); }); }
    double Statement::GetDouble(int i) { return m_C.Try([&] { return m_S.GetDouble(i); }); }
    std::vector<std::uint8_t> Statement::GetBlob(int i) { return m_C.Try([&] { return m_S.GetBlob(i); }); }
    bool Statement::IsNull(int i) { return m_C.Try([&] { return m_S.IsNull(i); }); }
    int Statement::ColumnCount() { return m_C.Try([&] { return m_S.ColumnCount(); }); }
    std::string Statement::ColumnName(int i) { return m_C.Try([&] { return m_S.ColumnName(i); }); }
    DataType Statement::ColumnType(int i) { return m_C.Try([&] { return m_S.ColumnType(i); }); }
    void Statement::Reset() { m_C.Try([&] { m_S.Reset(); }); }
    void Statement::ClearBindings() { m_C.Try([&] { m_S.ClearBindings(); }); }

    bool Connection::Execute(const std::string& sql) { return Try([&] { m_C.Execute(sql); return true; }); }
    bool Connection::ExecuteScript(const std::string& sql) { return Try([&] { m_C.ExecuteScript(sql); return true; }); }
    Statement& Connection::Prepare(const std::string& sql) {
        m_Statements.push_back(std::make_unique<Statement>(*this, Try([&] { return m_C.Prepare(sql); })));
        return *m_Statements.back();
    }
    void Connection::Fail(const std::string& message) { if (!m_Error) m_Error = message; }

    namespace {
        // The work over C++'s connection: its error, thrown.
        kiln::Function<void(sqlite::Connection&)> Over(const Work& work) {
            if (!work) return {};
            return [work](sqlite::Connection& c) {
                Connection plain(c);
                work(plain);
                plain.Check();
            };
        }
        std::string What(std::exception_ptr e) {
            try { std::rethrow_exception(e); } catch (const std::exception& x) { return x.what(); } catch (...) { return "unknown error"; }
        }
        // The tasks that run: a dropped Job would cancel its task. Each on the thread that started it.
        std::vector<rt::Job>& Running() {
            thread_local std::vector<rt::Job> jobs;
            return jobs;
        }
        // Runs a task to its end, then lets go of what it holds.
        void Start(rt::Task<> task) {
            Running().push_back(rt::Launch(rt::Dispatcher::Main(), [](rt::Task<> t) -> rt::Task<> {
                co_await std::move(t);
                rt::Dispatcher::Main().Post([] { std::erase_if(Running(), [](const rt::Job& j) { return j.Done(); }); });
            }(std::move(task))));
        }
        enum class Kind { Read, Write, Clear };
        rt::Task<> Run(std::shared_ptr<sqlite::Database> db, Kind kind, kiln::Function<void(sqlite::Connection&)> work, kiln::Function<void(const std::string&)> done) {
            std::string error;
            try {
                if (kind == Kind::Read) co_await db->Read(std::move(work));
                else if (kind == Kind::Write) co_await db->Write(std::move(work));
                else co_await db->ClearAllTables();
            } catch (...) { error = What(std::current_exception()); }
            if (done) done(error);
        }
        rt::Task<> RunObserve(std::shared_ptr<sqlite::Database> db, std::vector<std::string> tables, kiln::Function<void(sqlite::Connection&)> work,
                              kiln::Function<void(const std::string&)> done) {
            std::string failed;
            try {
                // The error is a value here: one failed read does not end the flow.
                co_await db->Query(std::move(tables), [work](sqlite::Connection& c) -> std::string {
                    try { work(c); } catch (...) { return What(std::current_exception()); }
                    return {};
                }).Collect([done](const std::string& error) { if (done) done(error); });
            } catch (const std::exception& e) { failed = e.what(); }
            if (!failed.empty() && done) done(failed);
        }
    }

    void Database::Read(Work work, kiln::Function<void(const std::string&)> done) {
        Start(Run(m_Db, Kind::Read, Over(work), std::move(done)));
    }
    void Database::Write(Work work, kiln::Function<void(const std::string&)> done) {
        Start(Run(m_Db, Kind::Write, Over(work), std::move(done)));
    }
    std::optional<std::string> Database::ReadBlocking(const Work& work) {
        try { m_Db->ReadBlocking(Over(work)); } catch (...) { return What(std::current_exception()); }
        return std::nullopt;
    }
    std::optional<std::string> Database::WriteBlocking(const Work& work) {
        try { m_Db->WriteBlocking(Over(work)); } catch (...) { return What(std::current_exception()); }
        return std::nullopt;
    }
    void Database::ClearAllTables(kiln::Function<void(const std::string&)> done) {
        Start(Run(m_Db, Kind::Clear, {}, std::move(done)));
    }
    void Database::Close() {
        m_Db->Close();
        delete this;
    }

    Database& Open(const Options& o) {
        DatabaseOptions d;
        d.name = o.name;
        d.path = o.path;
        d.version = o.version;
        d.onCreate = Over(o.onCreate);
        for (const auto& m : o.migrations) d.migrations.push_back({ m.from, m.to, Over(m.migrate) });
        d.onOpen = Over(o.onOpen);
        d.fallbackToDestructiveMigration = o.destructiveMigration;
        d.fallbackToDestructiveMigrationOnDowngrade = o.destructiveMigrationOnDowngrade;
        d.fallbackToDestructiveMigrationFrom = o.destructiveMigrationFrom;
        d.onDestructiveMigration = Over(o.onDestructiveMigration);
        if (o.createFromBytes)
            d.createFromInputStream = [give = o.createFromBytes] {
                FileBytes file;
                give(file);
                return std::move(file.All());
            };
        d.onOpenPrepackagedDatabase = Over(o.onOpenPrepackaged);
        if (o.onOpenFailed)
            d.openFailureHandler = [again = o.onOpenFailed](const std::exception& e) { if (!again(e.what())) throw std::runtime_error(e.what()); };
        d.createFromAsset = o.createFromAsset;
        d.createFromFile = o.createFromFile;
        d.journalMode = o.journalMode;
        d.maxReaders = o.maxReaders;
        d.singleConnection = o.singleConnection;
        d.connectionPoolTimeoutMs = o.connectionPoolTimeoutMs;
        d.allowDataLossOnRecovery = o.allowDataLossOnRecovery;
        d.autoCloseTimeoutMs = o.autoCloseTimeoutMs;
        return *new Database(sqlite::Database::Open(std::move(d)));
    }

    void Observe(Database& database, const std::vector<std::string>& tables, rt::Key input, Work work, kiln::Function<void(const std::string&)> done, rt::Key key) {
        auto db = database.Get();
        std::string names;
        for (const auto& t : tables) names += t + '\n';
        rt::Composition::Current()->LaunchedEffect(rt::Keys(reinterpret_cast<std::uintptr_t>(db.get()), input.value, names),
            [db, tables, work = Over(work), done = std::move(done)] { return RunObserve(db, tables, work, done); }, key);
    }

}
