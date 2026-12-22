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
use crate::paging_api::{ItemsMethods, LoadMethods, RemoteLoadMethods};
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

/// What a list that is stored on the device asks the network for: to start over
/// (`LoadType::Refresh`), or for more before or after what is stored. Store the answer, then call
/// [`finish`](RemoteLoad::finish), now or later, on any thread. Dropping it without that fails it.
pub struct RemoteLoad<T: 'static>(*mut sys::kiln_paging_remote_load, PhantomData<T>);
unsafe impl<T: Send + Sync> Send for RemoteLoad<T> {}

impl<T: 'static> RemoteLoad<T> {
    pub fn kind(&self) -> LoadType { self.0.r#type().into() }
    /// The stored items at the ends; `None`: none is stored.
    pub fn first(&self) -> Option<Arc<T>> { Items::item(self.0.first()) }
    pub fn last(&self) -> Option<Arc<T>> { Items::item(self.0.last()) }
    /// `end_reached`: the network has no more in that direction.
    pub fn finish(self, end_reached: bool) {
        self.0.finish(end_reached);
        std::mem::forget(self);
    }
    pub fn fail(self, message: &str) {
        self.0.fail(message);
        std::mem::forget(self);
    }
}
impl<T: 'static> Drop for RemoteLoad<T> {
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
    /// What the pages are made of changed: loads them again without asking the network.
    pub fn reload(&self) { self.0.reload() }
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
/// The list for something that is stored on the device and comes from the network: `load` gives
/// pages of what is stored, and `remote` is asked when that ends; with `refresh_first` also when the
/// list opens, for what is stored may be old.
#[track_caller]
pub fn remember_remote_items<T: 'static>(config: Config, refresh_first: bool, load: impl Fn(Load<T>) + 'static, remote: impl Fn(RemoteLoad<T>) + 'static) -> Items<T> {
    remember_remote_items_from(config, refresh_first, None, 0, load, remote)
}
/// The same from the page `initial`; it starts over when `input` changes.
#[track_caller]
pub fn remember_remote_items_from<T: 'static>(config: Config, refresh_first: bool, initial: Option<&str>, input: impl crate::ToKey, load: impl Fn(Load<T>) + 'static,
                                              remote: impl Fn(RemoteLoad<T>) + 'static) -> Items<T> {
    Items(crate::paging_api::remember_remote_items(config, move |l: *mut sys::kiln_paging_load| load(Load(l, PhantomData)),
        move |l: *mut sys::kiln_paging_remote_load| remote(RemoteLoad(l, PhantomData)), refresh_first, initial, input), PhantomData)
}
