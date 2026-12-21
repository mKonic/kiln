// A database for kiln++: what kiln_db.hpp has, and the shorter ways to write statements, read rows
// and give results of any type.
//
//   auto db = kpp::db::open(kpp::db::Options().name("notes.db").version(1).on_create([](kpp::db::Connection c) {
//       c.execute("CREATE TABLE note (id INTEGER PRIMARY KEY, title TEXT NOT NULL)");
//   }));
//   db.write([](kpp::db::Connection c) { prepare(c, "INSERT INTO note (title) VALUES (?)", "Milk").step(); });
//   // In content: read again whenever a write changes the table.
//   auto titles = kpp::db::remember_query<std::vector<std::string>>(db, { "note" }, [](kpp::db::Connection c) {
//       return rows(prepare(c, "SELECT title FROM note"), [](kpp::db::Statement row) { return row.get_text(0); });
//   });
//
// Work runs on another thread: it must not touch content or states.
#pragma once

#include <kiln/kiln_db.hpp>

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

namespace kpp::db {

    inline void bind(Statement s, int32_t i, std::nullptr_t) { s.bind_null(i); }
    inline void bind(Statement s, int32_t i, const char* v) { s.bind_text(i, v); }
    inline void bind(Statement s, int32_t i, const std::string& v) { s.bind_text(i, v); }
    inline void bind(Statement s, int32_t i, const std::vector<uint8_t>& v) { s.bind_blob(i, v); }
    template<typename T, std::enable_if_t<std::is_arithmetic_v<T>, int> = 0>
    void bind(Statement s, int32_t i, T v) {
        if constexpr (std::is_floating_point_v<T>) s.bind_double(i, v);
        else s.bind_long(i, int64_t(v));
    }
    template<typename T>
    void bind(Statement s, int32_t i, const std::optional<T>& v) { v ? bind(s, i, *v) : s.bind_null(i); }

    // A statement with its `?`s given in order.
    template<typename... A>
    Statement prepare(Connection c, Words sql, const A&... values) {
        Statement s = c.prepare(std::move(sql));
        [[maybe_unused]] int32_t i = 0;
        (bind(s, ++i, values), ...);
        return s;
    }
    // What `row` makes of each row.
    template<typename F>
    auto rows(Statement s, F&& row) {
        std::vector<std::decay_t<decltype(row(s))>> out;
        while (s.step()) out.push_back(row(s));
        return out;
    }

    // What work gave, or why it failed.
    template<typename T>
    struct Result {
        std::optional<T> value;
        std::string error;
        explicit operator bool() const { return value.has_value(); }
        const T& operator*() const { return *value; }
        const T* operator->() const { return &*value; }
    };

    namespace detail {
        template<typename T>
        struct Given {
            std::mutex lock;
            std::optional<T> value;
            void Put(T v) { std::lock_guard l(lock); value = std::move(v); }
            Result<T> Take(const char* error) {
                std::lock_guard l(lock);
                Result<T> r;
                if (error && *error) r.error = error;
                else r.value = std::move(value);
                value.reset();
                return r;
            }
        };
    }

    // `work` on another thread, then `done(Result)` on this one with what it returned.
    template<typename Work, typename Done>
    void read(Database db, Work work, Done done) {
        using T = std::decay_t<decltype(work(Connection()))>;
        auto given = std::make_shared<detail::Given<T>>();
        db.read([given, work = std::move(work)](Connection c) mutable { given->Put(work(c)); },
                [given, done = std::move(done)](const char* error) mutable { done(given->Take(error)); });
    }
    // The same in a transaction: an error undoes all of it.
    template<typename Work, typename Done>
    void write(Database db, Work work, Done done) {
        using T = std::decay_t<decltype(work(Connection()))>;
        auto given = std::make_shared<detail::Given<T>>();
        db.write([given, work = std::move(work)](Connection c) mutable { given->Put(work(c)); },
                 [given, done = std::move(done)](const char* error) mutable { done(given->Take(error)); });
    }

    // A query's result as it is now. Content that reads it runs again when it changes.
    template<typename T>
    class Query {
    public:
        Query(std::shared_ptr<Result<T>> now, State<int64_t> revision) : m_Now(std::move(now)), m_Revision(revision) {}
        // Null until the first result, and when it failed.
        const T* get() const { m_Revision.get(); return m_Now->value ? &*m_Now->value : nullptr; }
        const T* operator->() const { return get(); }
        const T& operator*() const { return *get(); }
        explicit operator bool() const { return get() != nullptr; }
        std::string error() const { m_Revision.get(); return m_Now->error; }
    private:
        std::shared_ptr<Result<T>> m_Now;
        State<int64_t> m_Revision;
    };

    // In content: what `work` returns, read again whenever a write changes one of `tables`. It
    // starts again when `input` changes: give what `work` uses.
    template<typename T, typename Work>
    Query<T> remember_query(Database db, StringList tables, Work work, Key input = kpp::Key(0), Key key = {}) {
        auto now = remember<std::shared_ptr<Result<T>>>([] { return std::make_shared<Result<T>>(); }, {}, key);
        auto revision = remember_state<int64_t>(0, key);
        auto given = std::make_shared<detail::Given<T>>();
        observe(db, std::move(tables), input, [given, work = std::move(work)](Connection c) mutable { given->Put(work(c)); },
                [given, now, revision](const char* error) { *now = given->Take(error); revision.set(revision.get() + 1); }, key);
        return Query<T>(now, revision);
    }

}
