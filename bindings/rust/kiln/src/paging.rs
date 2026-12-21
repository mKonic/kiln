//! A list that loads page by page while it is scrolled.
//!
//! ```ignore
//! let notes = paging::remember_items(Config::new().page_size(30), |load: Load<Note>| {
//!     let page = load.key().map_or(0, |k| k.parse().unwrap());
//!     fetch(page, move |notes| load.finish(notes, None, Some(&(page + 1).to_string())));
//! });
//! lazy_column(move |s| s.items(notes.count(), move |i| i, move |i| {
//!     match notes.get(i) { Some(note) => { text(&note.title); } None => { text("…"); } }
//! }));
//! ```

pub use crate::paging_api::{Config, LoadType, Status};
use crate::paging_api::{ItemsMethods, LoadMethods};
use crate::sys;
use std::marker::PhantomData;
use std::sync::Arc;

/// One page to load: give its items with [`finish`](Load::finish), now or later, on any thread.
/// Dropping it without that fails the load.
pub struct Load<T: 'static>(*mut sys::kiln_paging_load, PhantomData<T>);
// The items go to the main thread, which alone sees them after that.
unsafe impl<T: Send> Send for Load<T> {}

impl<T: 'static> Load<T> {
    /// The page: the initial key, or what a page before gave as its next or previous one. `None`
    /// is the first page.
    pub fn key(&self) -> Option<String> { self.0.key() }
    /// About how many items to give.
    pub fn size(&self) -> usize { self.0.size() as usize }
    pub fn kind(&self) -> LoadType { self.0.r#type().into() }
    /// The page's items, and the keys of the pages before and after it (`None` at an end).
    pub fn finish(self, items: impl IntoIterator<Item = T>, previous: Option<&str>, next: Option<&str>) { self.end(items, previous, next, -1, -1) }
    /// The same, with how many items there are before and after that are not loaded: the list shows
    /// placeholders for them.
    pub fn finish_counted(self, items: impl IntoIterator<Item = T>, previous: Option<&str>, next: Option<&str>, before: usize, after: usize) {
        self.end(items, previous, next, before as i32, after as i32)
    }
    pub fn fail(self, message: &str) {
        self.0.fail(message);
        std::mem::forget(self);
    }
    fn end(self, items: impl IntoIterator<Item = T>, previous: Option<&str>, next: Option<&str>, before: i32, after: i32) {
        for item in items {
            let p = Arc::into_raw(Arc::new(item)) as i64;
            self.0.get_add_with(p, move || drop(unsafe { Arc::from_raw(p as *const T) }));
        }
        self.0.finish_with(previous, next, before, after);
        std::mem::forget(self);
    }
}
impl<T: 'static> Drop for Load<T> {
    fn drop(&mut self) { self.0.fail("the load was dropped"); }
}

/// The loaded items. Content that reads them runs again when they change.
pub struct Items<T: 'static>(*mut sys::kiln_paging_items, PhantomData<T>);
impl<T> Clone for Items<T> { fn clone(&self) -> Self { *self } }
impl<T> Copy for Items<T> {}

impl<T: 'static> Items<T> {
    /// Loaded items, and placeholders for those known of but not loaded.
    pub fn count(&self) -> usize { self.0.count() as usize }
    /// The item at `index`, `None` for a placeholder. It loads more near an end: ask for the ones
    /// that show.
    pub fn get(&self, index: i32) -> Option<Arc<T>> { Self::item(self.0.get(index)) }
    /// The same without loading, for keys.
    pub fn peek(&self, index: i32) -> Option<Arc<T>> { Self::item(self.0.peek(index)) }
    pub fn status(&self, of: LoadType) -> Status { self.0.status_of(of).into() }
    /// Why it failed.
    pub fn error(&self, of: LoadType) -> String { self.0.error(of) }
    /// Loads again what failed.
    pub fn retry(&self) { self.0.retry() }
    /// Loads everything again, around the place that shows.
    pub fn refresh(&self) { self.0.refresh() }
    fn item(p: i64) -> Option<Arc<T>> {
        let p = p as *const T;
        (!p.is_null()).then(|| unsafe { Arc::increment_strong_count(p); Arc::from_raw(p) })
    }
}

/// The list `load` gives pages for, kept while the content shows.
#[track_caller]
pub fn remember_items<T: 'static>(config: Config, load: impl Fn(Load<T>) + 'static) -> Items<T> { remember_items_from(config, None, 0, load) }
/// The same from the page `initial`; it starts over when `input` changes.
#[track_caller]
pub fn remember_items_from<T: 'static>(config: Config, initial: Option<&str>, input: impl crate::ToKey, load: impl Fn(Load<T>) + 'static) -> Items<T> {
    Items(crate::paging_api::remember_items(config, move |l: *mut sys::kiln_paging_load| load(Load(l, PhantomData)), initial, input), PhantomData)
}
