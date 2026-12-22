//! A database: SQLite, with its file, versions and threads looked after.
//!
//! ```ignore
//! let db = Database::open(Options::new().name("notes.db").version(1).on_create(|c| {
//!     c.execute("CREATE TABLE note (id INTEGER PRIMARY KEY, title TEXT NOT NULL)", &[])
//! }));
//! db.write(|c| c.execute("INSERT INTO note (title) VALUES (?)", &[&"Milk"]), |_| {});
//! // In content: runs again whenever a write changes the table.
//! let titles = remember_query(&db, &["note"], |c| c.query("SELECT title FROM note", &[], |row| row.get::<String>(0)));
//! ```

pub use crate::db_api::{DataType, JournalMode};
use crate::db_api::{self as api, ConnectionMethods, FileBytesMethods, DatabaseMethods, StatementMethods};
use crate::sys;
use std::cell::RefCell;
use std::rc::Rc;
use std::sync::{Arc, Mutex};

/// What SQLite said is wrong.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Error(pub String);
impl std::fmt::Display for Error { fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result { f.write_str(&self.0) } }
impl std::error::Error for Error {}
/// The standard `Result` too, when both types are given: `use kiln::db::*` hides nothing.
pub type Result<T, E = Error> = std::result::Result<T, E>;

/// A value for a statement's `?`.
pub trait ToSql { fn bind(&self, s: *mut sys::kiln_db_statement, index: i32); }
macro_rules! to_sql {
    ($($t:ty),* => |$s:ident, $i:ident, $v:ident| $e:expr) => { $(impl ToSql for $t { fn bind(&self, $s: *mut sys::kiln_db_statement, $i: i32) { let $v = self; $e } })* };
}
to_sql!(i8, i16, i32, i64, u8, u16, u32, bool => |s, i, v| s.bind_i64(i, *v as i64));
to_sql!(f32, f64 => |s, i, v| s.bind_f64(i, *v as f64));
to_sql!(str, String => |s, i, v| s.bind_text(i, v));
to_sql!([u8], Vec<u8> => |s, i, v| s.bind_bytes(i, v));
impl<T: ToSql + ?Sized> ToSql for &T { fn bind(&self, s: *mut sys::kiln_db_statement, i: i32) { (**self).bind(s, i) } }
impl<T: ToSql> ToSql for Option<T> {
    fn bind(&self, s: *mut sys::kiln_db_statement, i: i32) { match self { Some(v) => v.bind(s, i), None => s.bind_null(i) } }
}

/// A column's value.
pub trait FromSql { fn from(row: &Row, column: i32) -> Self; }
macro_rules! from_sql {
    ($($t:ty),* => |$s:ident, $i:ident| $e:expr) => { $(impl FromSql for $t { fn from(row: &Row, $i: i32) -> Self { let $s = row.0; $e as $t } })* };
}
from_sql!(i8, i16, i32, i64, u8, u16, u32 => |s, i| s.i64(i));
from_sql!(f32, f64 => |s, i| s.f64(i));
impl FromSql for bool { fn from(row: &Row, i: i32) -> Self { row.0.i64(i) != 0 } }
impl FromSql for String { fn from(row: &Row, i: i32) -> Self { row.0.text(i) } }
impl FromSql for Vec<u8> {
    fn from(row: &Row, i: i32) -> Self {
        let n = unsafe { sys::kiln_db_statement_bytes(row.0, i, std::ptr::null_mut(), 0) };
        let mut out = vec![0; n];
        unsafe { sys::kiln_db_statement_bytes(row.0, i, out.as_mut_ptr(), n) };
        out
    }
}
impl<T: FromSql> FromSql for Option<T> { fn from(row: &Row, i: i32) -> Self { (!row.0.get_is_null(i)).then(|| T::from(row, i)) } }

/// A row of a query's result.
pub struct Row(*mut sys::kiln_db_statement);
impl Row {
    /// The value of a column, the first is 0.
    pub fn get<T: FromSql>(&self, column: i32) -> T { T::from(self, column) }
    pub fn column_count(&self) -> i32 { self.0.column_count() }
    pub fn column_name(&self, column: i32) -> String { self.0.column_name(column) }
    pub fn column_type(&self, column: i32) -> DataType { self.0.column_type(column).into() }
}

/// What work on the database is done with. After an error the calls do nothing and give it again,
/// and a write is rolled back.
pub struct Connection(*mut sys::kiln_db_connection);
impl Connection {
    /// Runs one statement, its `?`s given in order.
    pub fn execute(&self, sql: &str, values: &[&dyn ToSql]) -> Result<()> { self.prepare(sql, values).step(); self.check() }
    /// Runs every statement of a script.
    pub fn execute_script(&self, sql: &str) -> Result<()> { self.0.execute_script(sql); self.check() }
    /// Each row of a query as `row` makes it.
    pub fn query<T>(&self, sql: &str, values: &[&dyn ToSql], mut row: impl FnMut(&Row) -> T) -> Result<Vec<T>> {
        let s = self.prepare(sql, values);
        let mut out = Vec::new();
        while s.step() { out.push(row(&Row(s))); }
        self.check().map(|_| out)
    }
    /// The first row, if there is one.
    pub fn query_one<T>(&self, sql: &str, values: &[&dyn ToSql], row: impl FnOnce(&Row) -> T) -> Result<Option<T>> {
        let s = self.prepare(sql, values);
        let out = s.step().then(|| row(&Row(s)));
        self.check().map(|_| out)
    }
    pub fn last_insert_row_id(&self) -> i64 { self.0.last_insert_row_id() }
    /// Rows the last insert, update or delete changed.
    pub fn changes(&self) -> i32 { self.0.changes() }
    fn prepare(&self, sql: &str, values: &[&dyn ToSql]) -> *mut sys::kiln_db_statement {
        let s = self.0.prepare(sql);
        for (i, v) in values.iter().enumerate() { v.bind(s, i as i32 + 1); }
        s
    }
    fn check(&self) -> Result<()> { self.0.error().map_or(Ok(()), |e| Err(Error(e))) }
}
// The work's own error, for the write to roll back.
fn note<T>(c: *mut sys::kiln_db_connection, r: Result<T>) -> Option<T> { r.map_err(|e| c.fail(&e.0)).ok() }

/// How to open a database.
pub struct Options(api::Options, Vec<api::Migration>);
impl Default for Options { fn default() -> Self { Self::new() } }
impl Options {
    pub fn new() -> Self { Options(api::Options::new(), Vec::new()) }
    /// The file, in the app's databases folder. Without one it is in memory.
    pub fn name(self, name: &str) -> Self { Options(self.0.name(name), self.1) }
    /// A file elsewhere.
    pub fn path(self, path: &str) -> Self { Options(self.0.path(path), self.1) }
    /// The version of its tables, from 1.
    pub fn version(self, version: i32) -> Self { Options(self.0.version(version), self.1) }
    /// Makes the tables of a new database.
    pub fn on_create(self, work: impl Fn(&Connection) -> Result<()> + Send + 'static) -> Self {
        Options(self.0.on_create(move |c: *mut sys::kiln_db_connection| { note(c, work(&Connection(c))); }), self.1)
    }
    /// Brings the tables of version `from` to version `to`.
    pub fn migration(mut self, from: i32, to: i32, work: impl Fn(&Connection) -> Result<()> + Send + 'static) -> Self {
        self.1.push(api::Migration::new().from(from).to(to).migrate(move |c: *mut sys::kiln_db_connection| { note(c, work(&Connection(c))); }));
        self
    }
    pub fn on_open(self, work: impl Fn(&Connection) -> Result<()> + Send + 'static) -> Self {
        Options(self.0.on_open(move |c: *mut sys::kiln_db_connection| { note(c, work(&Connection(c))); }), self.1)
    }
    /// Starts empty when there is no migration, instead of failing.
    pub fn destructive_migration(self, on: bool) -> Self { Options(self.0.destructive_migration(on), self.1) }
    pub fn destructive_migration_on_downgrade(self, on: bool) -> Self { Options(self.0.destructive_migration_on_downgrade(on), self.1) }
    /// Starts empty from these versions only.
    pub fn destructive_migration_from(self, versions: &[i32]) -> Self { Options(self.0.destructive_migration_from(versions), self.1) }
    /// After the tables were dropped.
    pub fn on_destructive_migration(self, work: impl Fn(&Connection) -> Result<()> + Send + 'static) -> Self {
        Options(self.0.on_destructive_migration(move |c: *mut sys::kiln_db_connection| { note(c, work(&Connection(c))); }), self.1)
    }
    /// The bytes of a database to start from, asked for when there is no file yet.
    pub fn create_from_bytes(self, bytes: impl Fn() -> Vec<u8> + Send + 'static) -> Self {
        Options(self.0.create_from_bytes(move |f: *mut sys::kiln_db_file_bytes| f.append(&bytes())), self.1)
    }
    /// The copy of the database to start from, before it is put in place.
    pub fn on_open_prepackaged(self, work: impl Fn(&Connection) -> Result<()> + Send + 'static) -> Self {
        Options(self.0.on_open_prepackaged(move |c: *mut sys::kiln_db_connection| { note(c, work(&Connection(c))); }), self.1)
    }
    /// It could not be opened: put things right and give true to try once more. On a background thread.
    pub fn on_open_failed(self, again: impl Fn(&str) -> bool + Send + 'static) -> Self { Options(self.0.on_open_failed(move |e: crate::TextArg| again(&e)), self.1) }
    /// A database to start from, in the app's assets, or a file.
    pub fn create_from_asset(self, asset: &str) -> Self { Options(self.0.create_from_asset(asset), self.1) }
    pub fn create_from_file(self, path: &str) -> Self { Options(self.0.create_from_file(path), self.1) }
    pub fn journal_mode(self, mode: JournalMode) -> Self { Options(self.0.journal_mode(mode), self.1) }
    pub fn max_readers(self, n: i32) -> Self { Options(self.0.max_readers(n), self.1) }
    pub fn single_connection(self, on: bool) -> Self { Options(self.0.single_connection(on), self.1) }
    pub fn connection_pool_timeout_ms(self, ms: i32) -> Self { Options(self.0.connection_pool_timeout_ms(ms), self.1) }
    /// Starts empty when the file is broken.
    pub fn allow_data_loss_on_recovery(self, on: bool) -> Self { Options(self.0.allow_data_loss_on_recovery(on), self.1) }
    /// Closes the file when it is unused this long.
    pub fn auto_close_timeout_ms(self, ms: i32) -> Self { Options(self.0.auto_close_timeout_ms(ms), self.1) }
}

struct Inner(*mut sys::kiln_db_database);
impl Drop for Inner { fn drop(&mut self) { self.0.close(); } }

/// A database; it closes when the last clone is gone. It is used from the main thread, and its
/// work runs on others.
#[derive(Clone)]
pub struct Database(Rc<Inner>);
impl Database {
    /// Opens it; the file is made by the first work.
    pub fn open(options: Options) -> Self { Database(Rc::new(Inner(api::open(options.0.migrations(options.1))))) }
    /// `work` on another thread, then `done` on this one with what it gave.
    pub fn read<T: Send + 'static>(&self, work: impl FnOnce(&Connection) -> Result<T> + Send + 'static, done: impl FnOnce(Result<T>) + 'static) {
        let kept = self.clone();        // open until it is done
        let (work, done) = once(work, move |r| { done(r); drop(kept); });
        self.0 .0.get_read_with(work, done)
    }
    /// The same in a transaction: an error undoes all of it.
    pub fn write<T: Send + 'static>(&self, work: impl FnOnce(&Connection) -> Result<T> + Send + 'static, done: impl FnOnce(Result<T>) + 'static) {
        let kept = self.clone();        // open until it is done
        let (work, done) = once(work, move |r| { done(r); drop(kept); });
        self.0 .0.get_write_with(work, done)
    }
    /// Empties every table.
    pub fn clear_all_tables(&self, done: impl FnOnce(Result<()>) + 'static) {
        let kept = self.clone();
        let mut done = Some(move |r| { done(r); drop(kept); });
        self.0 .0.clear_all_tables_with(move |e: &str| if let Some(d) = done.take() { d(result(e, Some(()))) })
    }
}
fn result<T>(error: &str, value: Option<T>) -> Result<T> {
    if !error.is_empty() { return Err(Error(error.into())); }
    value.ok_or_else(|| Error("the work did not run".into()))
}
#[allow(clippy::type_complexity)]
fn once<T: Send + 'static>(work: impl FnOnce(&Connection) -> Result<T> + Send + 'static, done: impl FnOnce(Result<T>) + 'static)
    -> (impl FnMut(*mut sys::kiln_db_connection) + 'static, impl FnMut(&str) + 'static) {
    let given = Arc::new(Mutex::new(None));
    let (put, mut work, mut done) = (given.clone(), Some(work), Some(done));
    (move |c: *mut sys::kiln_db_connection| if let Some(w) = work.take() { *put.lock().unwrap() = note(c, w(&Connection(c))); },
     move |e: &str| if let Some(d) = done.take() { d(result(e, given.lock().unwrap().take())) })
}

/// A query's result as it is now.
pub struct Query<T: 'static> { value: Rc<RefCell<Option<Result<Rc<T>>>>>, revision: crate::State<i64> }
impl<T> Clone for Query<T> { fn clone(&self) -> Self { Query { value: self.value.clone(), revision: self.revision } } }
impl<T: 'static> Query<T> {
    /// What it gave last; `None` until the first time, and when it failed.
    pub fn get(&self) -> Option<Rc<T>> { self.revision.get(); self.value.borrow().as_ref().and_then(|r| r.as_ref().ok().cloned()) }
    pub fn error(&self) -> Option<Error> { self.revision.get(); self.value.borrow().as_ref().and_then(|r| r.as_ref().err().cloned()) }
}

/// In content: what `query` gives, read again on another thread whenever a write changes one of
/// `tables`. Content that reads the result runs again then.
#[track_caller]
pub fn remember_query<T: Send + 'static>(db: &Database, tables: &[&str], query: impl Fn(&Connection) -> Result<T> + Send + 'static) -> Query<T> {
    remember_query_for(db, tables, 0, query)
}
/// The same for a `query` that uses `input`: it starts again when that changes.
#[track_caller]
pub fn remember_query_for<T: Send + 'static>(db: &Database, tables: &[&str], input: impl crate::ToKey, query: impl Fn(&Connection) -> Result<T> + Send + 'static) -> Query<T> {
    let q = Query { value: crate::remember(|| Rc::new(RefCell::new(None))).clone(), revision: crate::remember_state(0i64) };
    let given = Arc::new(Mutex::new(None));
    let (put, show) = (given.clone(), q.clone());
    api::observe(db.0 .0, tables, input, move |c: *mut sys::kiln_db_connection| *put.lock().unwrap() = note(c, query(&Connection(c))), move |e: &str| {
        *show.value.borrow_mut() = Some(result(e, given.lock().unwrap().take()).map(Rc::new));
        show.revision.set(show.revision.get() + 1);
    });
    q
}
