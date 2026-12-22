#pragma once

// The database as callbacks, for languages other than C++ (kiln_db.h, kpp::db, kiln::db): what
// Database.h does, with work given as functions over a connection. A call on a connection or a
// statement that fails notes its error instead of throwing, and the ones after it do nothing;
// a write with an error is rolled back. C++ apps use Database.h.

#include "kiln/LongLived.h"
#include "kiln/sqlite/Database.h"

#include "kiln/runtime/Composition.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kiln::sqlite::plain {

    class Connection;

    // One SQL statement. Its connection frees it when the work is done.
    class Statement : public LongLived {
    public:
        Statement(Connection& c, sqlite::Statement s) : m_C(c), m_S(std::move(s)) {}
        Statement(const Statement&) = delete;
        // Values for the statement's ?s, the first is 1.
        void BindText(int index, const std::string& value);
        void BindLong(int index, std::int64_t value);
        void BindDouble(int index, double value);
        void BindBlob(int index, const std::vector<std::uint8_t>& value);
        void BindNull(int index);
        // To the next row: false when there is none, or something failed.
        bool Step();
        // The row's columns, the first is 0.
        std::string GetText(int index);
        std::int64_t GetLong(int index);
        double GetDouble(int index);
        std::vector<std::uint8_t> GetBlob(int index);
        bool IsNull(int index);
        int ColumnCount();
        std::string ColumnName(int index);
        DataType ColumnType(int index);
        // To run again: the bound values stay.
        void Reset();
        void ClearBindings();
    private:
        Connection& m_C;
        sqlite::Statement m_S;
    };

    class Connection {
    public:
        explicit Connection(sqlite::Connection& c) : m_C(c) {}
        Connection(const Connection&) = delete;
        // Runs one statement that takes no values; false when it failed.
        bool Execute(const std::string& sql);
        // Runs every statement of a script.
        bool ExecuteScript(const std::string& sql);
        Statement& Prepare(const std::string& sql);
        std::int64_t LastInsertRowId() const { return m_C.LastInsertRowId(); }
        // Rows the last INSERT, UPDATE or DELETE changed.
        int Changes() const { return m_C.Changes(); }
        // Notes an error of the work's own: the write is rolled back, and `done` gets it.
        void Fail(const std::string& message);
        // The first error, if there was one.
        std::optional<std::string> Error() const { return m_Error; }
        // internal: runs f unless there is an error, and notes the one it throws.
        template<typename F> auto Try(F&& f) -> decltype(f()) {
            using R = decltype(f());
            if (!m_Error) {
                try { return f(); } catch (const std::exception& e) { m_Error = e.what(); }
            }
            if constexpr (!std::is_void_v<R>) return R{};
        }
        // internal: throws the noted error.
        void Check() const { if (m_Error) throw std::runtime_error(*m_Error); }
    private:
        sqlite::Connection& m_C;
        std::vector<std::unique_ptr<Statement>> m_Statements;
        std::optional<std::string> m_Error;
    };

    using Work = kiln::Function<void(Connection&)>;

    // The bytes of a file, given in one piece or several.
    class FileBytes {
    public:
        FileBytes() = default;
        FileBytes(const FileBytes&) = delete;
        void Append(const std::vector<std::uint8_t>& bytes) { m_All.insert(m_All.end(), bytes.begin(), bytes.end()); }
        // internal
        std::vector<std::uint8_t>& All() { return m_All; }
    private:
        std::vector<std::uint8_t> m_All;
    };

    struct Migration {
        int from = 0, to = 0;
        Work migrate;
    };
    struct Options {
        std::string name;            // the file, in the app's databases folder; empty: in memory
        std::string path;            // or a file elsewhere
        int version = 1;             // the schema's
        Work onCreate;               // makes the tables of a new database
        std::vector<Migration> migrations;
        Work onOpen;
        bool destructiveMigration = false;            // no migration: start empty instead of failing
        bool destructiveMigrationOnDowngrade = false;
        std::vector<int> destructiveMigrationFrom;    // only from these versions
        Work onDestructiveMigration;                  // after its tables were dropped
        std::string createFromAsset; // a database to start from, in the app's assets
        std::string createFromFile;
        kiln::Function<void(FileBytes& file)> createFromBytes;    // or its bytes, asked for when there is no file yet
        Work onOpenPrepackaged;                       // that copy, before it is put in place
        JournalMode journalMode = JournalMode::WriteAheadLogging;
        int maxReaders = 4;
        bool singleConnection = false;
        int connectionPoolTimeoutMs = 30'000;
        bool allowDataLossOnRecovery = false;         // a file that is broken: start empty
        int autoCloseTimeoutMs = 0;                   // closes when unused this long; 0: never
        // It could not be opened: put things right and give true to try once more. On a background thread.
        kiln::Function<bool(const std::string& error)> onOpenFailed;
    };

    class Database : public LongLived {
    public:
        explicit Database(std::shared_ptr<sqlite::Database> db) : m_Db(std::move(db)) {}
        // `work` on a background thread, then `done` on the main one with the error, empty when
        // it worked. A write is one transaction.
        void Read(Work work, kiln::Function<void(const std::string& error)> done = {});
        void Write(Work work, kiln::Function<void(const std::string& error)> done = {});
        // The same at once, for threads other than the main one; the error, if there was one.
        std::optional<std::string> ReadBlocking(const Work& work);
        std::optional<std::string> WriteBlocking(const Work& work);
        void ClearAllTables(kiln::Function<void(const std::string& error)> done = {});
        // Closes it, and frees this.
        void Close();
        // internal
        const std::shared_ptr<sqlite::Database>& Get() const { return m_Db; }
    private:
        std::shared_ptr<sqlite::Database> m_Db;
    };

    // On the main thread; the file is opened by the first work.
    Database& Open(const Options& options);

    // In content: runs `work` (a read) on a background thread now, and after each write that
    // changes one of `tables`, each time followed by `done` on the main thread. It starts again
    // when `input` changes, and stops when the content leaves.
    void Observe(Database& database, const std::vector<std::string>& tables, rt::Key input, Work work, kiln::Function<void(const std::string& error)> done,
                 rt::Key key = {});

}
