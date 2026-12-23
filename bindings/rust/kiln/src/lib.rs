//! kiln for Rust: composable functions over the kiln C ABI.
//!
//! Composable calls take their identity from the call site (`#[track_caller]`), like Compose's
//! positional memoisation; in loops, wrap each item in [`key`]. Content closures run again on
//! their own when a state they read changes, so they are `'static` and move what they use
//! (states and handles are `Copy`).
//!
//! ```ignore
//! # use kiln::*;
//! #[no_mangle]
//! pub extern "C" fn kiln_main(app: *mut kiln::sys::kiln_app) {
//!     kiln::set_content(app, || {
//!         let count = remember_state(0i64);
//!         column().padding(16).gap(8).content(move || {
//!             text(format!("Count {}", count.get())).font_size(24).bold();
//!             text("Add").padding(12).on_click(move || count.set(count.get() + 1))
//!         });
//!     });
//! }
//! ```

pub use kiln_sys as sys;

#[macro_use]
pub mod bridge;
pub mod elements;
pub use elements::*;
/// The rest of the base layer: popups, dialogs, grids, gestures, transitions, brushes (generated from kiln_base.h).
pub mod base_api;
pub use base_api::*;
pub mod icons;
mod handles;
pub use handles::{Kept, sides, spring, tween, tween_with, AnimSpec, AnnotatedString, Easing, Handle, ImageBitmap, ImageVector, Insets, RoundedPolygon, WindowInsets};
mod text;
pub use text::{annotated_text, bool_resource, int_array_resource, int_resource, string_array_resource, AnnotatedText, TextBuilder, TextLayout};
mod scrolling;
pub use scrolling::{horizontal_pager, remember_interaction_source, remember_lazy_grid_state, remember_lazy_grid_state_at, remember_lazy_list_state,
                    remember_lazy_list_state_at, remember_staggered_grid_state, remember_staggered_grid_state_at,
                    remember_nested_scroll_interop_connection, remember_pager_state, remember_pager_state_at, vertical_pager, HorizontalPager, InteractionSource, LazyGridState,
                    LazyListState, StaggeredGridState, NestedScrollConnection, PagerState, ScrollIndicator, Scrollable, VerticalPager};
mod frame;
pub use frame::{abi_version, App, Frame, Paragraph};
pub mod m3;
pub mod material3;
#[cfg(feature = "glass")]
pub mod glass;
#[cfg(feature = "glass")]
pub mod glass_api;
/// All of the player: whole items with their details and licences, tracks, what happens while it
/// plays, subtitles, the device's volume and the session's requests. See [`Player`].
pub mod player_api;
pub use player_api::*;
/// All of the camera: every option, what a camera can do, pictures and recordings with everything
/// they say, effects, frames to look at, and two cameras at once. See [`Camera`].
pub mod camera_api;
pub use camera_api::*;
/// Layouts that follow the window: a navigation bar or rail, lists beside their details, and
/// screens over a back stack.
pub mod adaptive { pub use crate::adaptive_api::*; }
#[doc(hidden)]
pub mod adaptive_api;
/// Screens and the way between them: a host shows the destination a controller is at.
#[cfg(feature = "navigation")]
pub mod nav { pub use crate::nav_api::*; }
#[cfg(feature = "navigation")]
#[doc(hidden)]
pub mod nav_api;
#[cfg(feature = "database")]
pub mod db;
#[cfg(feature = "database")]
#[doc(hidden)]
pub mod db_api;
#[cfg(feature = "paging")]
pub mod paging;
#[cfg(feature = "paging")]
#[doc(hidden)]
pub mod paging_api;
/// Constraint and motion layouts: elements placed by lines between them.
#[cfg(feature = "constraint")]
pub mod constraint { pub use crate::constraint_api::*; }
#[cfg(feature = "constraint")]
#[doc(hidden)]
pub mod constraint_api;
/// Other apps and what Android does for this one: launchers, pickers, permissions, sharing,
/// notifications, shortcuts, browser tabs, signing in, location, vibration, documents.
pub mod platform_api;
pub use platform_api::*;
/// Home screen widgets: their elements, colours, stored state and taps.
pub mod widget;
#[doc(hidden)]
pub mod widget_api;
#[cfg(feature = "test")]
pub mod test;
mod view_model;
pub use view_model::view_model;
// `use kiln::*` brings the methods of what each part makes, and the settings glass adds.
pub use {adaptive_api::methods::*, material3::methods::*};
#[cfg(feature = "navigation")]
pub use nav_api::methods::*;
#[cfg(feature = "constraint")]
pub use constraint_api::methods::*;
#[cfg(feature = "glass")]
pub use glass::{Glass as _, Glassy as _};

use std::ffi::{c_void, CStr, CString};
use std::panic::Location;

// --- Callbacks ------------------------------------------------------------------------------

/// A closure as one of the C callback structs (`kiln_fn`, `kiln_fn_bool`, ...). kiln owns it
/// from the call that takes it and drops it when done.
pub trait IntoCallback<C> {
    fn into_callback(self) -> C;
}

fn guard<R>(f: impl FnOnce() -> R) -> R {
    match std::panic::catch_unwind(std::panic::AssertUnwindSafe(f)) {
        Ok(r) => r,
        Err(_) => {
            eprintln!("kiln: a callback panicked; aborting (panics cannot cross into C)");
            std::process::abort()
        }
    }
}

#[macro_export]
#[doc(hidden)]
macro_rules! __kiln_callback {
    // `$t` may be a reference where C has a pointer that is never NULL: the same to the caller.
    // Returning nothing: the closure may end with an element, which shows as it is dropped.
    ($c:ty, ($($a:ident: $t:ty),*) -> ()) => {
        impl<F: FnMut($($t),*) -> R + 'static, R: $crate::elements::Shown> $crate::IntoCallback<$c> for F {
            fn into_callback(self) -> $c {
                unsafe extern "C" fn call<F: FnMut($($t),*) -> R, R>(u: *mut ::std::ffi::c_void, $($a: $t),*) {
                    $crate::__guard(|| drop(unsafe { (*(u as *mut F))($($a),*) }))
                }
                unsafe extern "C" fn drop_it<F>(u: *mut ::std::ffi::c_void) {
                    drop(unsafe { Box::from_raw(u as *mut F) })
                }
                let mut c: $c = Default::default();
                c.call = Some(unsafe { ::std::mem::transmute(call::<F, R> as unsafe extern "C" fn(*mut ::std::ffi::c_void, $($t),*)) });
                c.user = Box::into_raw(Box::new(self)) as *mut ::std::ffi::c_void;
                c.drop = Some(drop_it::<F>);
                c
            }
        }
        $crate::__kiln_callback!(@release $c);
    };
    (@release $c:ty) => {
        impl $crate::elements::CCallback for $c {
            fn release(&mut self) {
                if let Some(d) = self.drop.take() { unsafe { d(self.user) } }
                self.call = None;
            }
        }
    };
    // Returning what kiln takes a pointer to: the closure may give its owner, which stays until the next call.
    ($c:ty, ($($a:ident: $t:ty),*) -> kept $r:ty) => {
        impl<F: FnMut($($t),*) -> R + 'static, R: $crate::elements::Answer<$r>> $crate::IntoCallback<$c> for F {
            fn into_callback(self) -> $c {
                unsafe extern "C" fn call<F: FnMut($($t),*) -> R, R: $crate::elements::Answer<$r>>(u: *mut ::std::ffi::c_void, $($a: $t),*) -> $r {
                    $crate::__guard(|| {
                        let (f, last) = unsafe { &mut *(u as *mut (F, Option<R::Kept>)) };
                        let (c, kept) = f($($a),*).__answer();
                        *last = Some(kept);
                        c
                    })
                }
                $crate::__kiln_callback!(@make $c, self, call::<F, R> as unsafe extern "C" fn(*mut ::std::ffi::c_void, $($t),*) -> $r, (F, Option<R::Kept>))
            }
        }
        $crate::__kiln_callback!(@release $c);
    };
    // Returning a struct: the closure gives it with its settings.
    ($c:ty, ($($a:ident: $t:ty),*) -> built $s:ty, $r:ty) => {
        impl<F: FnMut($($t),*) -> R + 'static, R: Into<$r>> $crate::IntoCallback<$c> for F {
            fn into_callback(self) -> $c {
                unsafe extern "C" fn call<F: FnMut($($t),*) -> R, R: Into<$r>>(u: *mut ::std::ffi::c_void, $($a: $t,)* out: *mut $s) {
                    $crate::__guard(|| {
                        let (f, last) = unsafe { &mut *(u as *mut (F, Option<$crate::elements::Keep>)) };
                        let (c, kept) = $crate::elements::Built::parts(f($($a),*).into());
                        unsafe { out.write(c) };
                        *last = Some(kept);
                    })
                }
                $crate::__kiln_callback!(@make $c, self, call::<F, R> as unsafe extern "C" fn(*mut ::std::ffi::c_void, $($t,)* *mut $s), (F, Option<$crate::elements::Keep>))
            }
        }
        $crate::__kiln_callback!(@release $c);
    };
    // Setting the fields of a struct: the closure does, or gives it with its settings.
    ($c:ty, ($a:ident: $t:ty) -> filled $s:ty) => {
        impl<F: FnMut($t) -> R + 'static, R: $crate::elements::Filled<$s>> $crate::IntoCallback<$c> for F {
            fn into_callback(self) -> $c {
                unsafe extern "C" fn call<F: FnMut(&mut $s) -> R, R: $crate::elements::Filled<$s>>(u: *mut ::std::ffi::c_void, a: *mut $s) {
                    $crate::__guard(|| {
                        let (f, last) = unsafe { &mut *(u as *mut (F, Option<R::Kept>)) };
                        let a = unsafe { &mut *a };
                        *last = Some(f(a).__fill(a));
                    })
                }
                $crate::__kiln_callback!(@make $c, self, call::<F, R> as unsafe extern "C" fn(*mut ::std::ffi::c_void, *mut $s), (F, Option<R::Kept>))
            }
        }
        $crate::__kiln_callback!(@release $c);
    };
    // Returning a key: anything that makes one.
    ($c:ty, ($($a:ident: $t:ty),*) -> keyed) => {
        impl<F: FnMut($($t),*) -> R + 'static, R: $crate::ToKey> $crate::IntoCallback<$c> for F {
            fn into_callback(self) -> $c {
                unsafe extern "C" fn call<F: FnMut($($t),*) -> R, R: $crate::ToKey>(u: *mut ::std::ffi::c_void, $($a: $t),*) -> $crate::sys::kiln_key {
                    $crate::__guard(|| unsafe { (*(u as *mut (F, Option<()>))).0($($a),*).to_key() })
                }
                $crate::__kiln_callback!(@make $c, self, call::<F, R> as unsafe extern "C" fn(*mut ::std::ffi::c_void, $($t),*) -> $crate::sys::kiln_key, (F, Option<()>))
            }
        }
        $crate::__kiln_callback!(@release $c);
    };
    (@make $c:ty, $f:expr, $call:expr, $state:ty) => { {
        unsafe extern "C" fn drop_it<S>(u: *mut ::std::ffi::c_void) {
            drop(unsafe { Box::from_raw(u as *mut S) })
        }
        let mut c: $c = Default::default();
        let state: $state = ($f, None);
        c.call = Some(unsafe { ::std::mem::transmute($call) });
        c.user = Box::into_raw(Box::new(state)) as *mut ::std::ffi::c_void;
        c.drop = Some(drop_it::<$state>);
        c
    } };
    ($c:ty, ($($a:ident: $t:ty),*) -> $r:ty) => {
        impl<F: FnMut($($t),*) -> $r + 'static> $crate::IntoCallback<$c> for F {
            fn into_callback(self) -> $c {
                unsafe extern "C" fn call<F: FnMut($($t),*) -> $r>(u: *mut ::std::ffi::c_void, $($a: $t),*) -> $r {
                    $crate::__guard(|| unsafe { (*(u as *mut F))($($a),*) })
                }
                unsafe extern "C" fn drop_it<F>(u: *mut ::std::ffi::c_void) {
                    drop(unsafe { Box::from_raw(u as *mut F) })
                }
                let mut c: $c = Default::default();
                c.call = Some(unsafe { ::std::mem::transmute(call::<F> as unsafe extern "C" fn(*mut ::std::ffi::c_void, $($t),*) -> $r) });
                c.user = Box::into_raw(Box::new(self)) as *mut ::std::ffi::c_void;
                c.drop = Some(drop_it::<F>);
                c
            }
        }
        $crate::__kiln_callback!(@release $c);
    };
}
#[doc(hidden)]
pub fn __guard<R>(f: impl FnOnce() -> R) -> R { guard(f) }

__kiln_callback!(sys::kiln_fn, () -> ());
__kiln_callback!(sys::kiln_fn_bool, (v: bool) -> ());
__kiln_callback!(sys::kiln_fn_alarm, (name: *const std::ffi::c_char, payload: *const std::ffi::c_char, trigger_at_ms: i64) -> ());
__kiln_callback!(sys::kiln_fn_int, (v: i32) -> ());
__kiln_callback!(sys::kiln_fn_int_text, (v: i32, text: crate::TextArg<'_>) -> ());
__kiln_callback!(sys::kiln_fn_text_bool, (text: crate::TextArg<'_>, v: bool) -> ());
__kiln_callback!(sys::kiln_fn_page_size, (available: i32, spacing: i32) -> i32);
__kiln_callback!(sys::kiln_fn_arrange, (total: i32, sizes: *const i32, count: i32, rtl: bool, positions: *mut i32) -> ());
// Texts come as `&str`.
impl<F: FnMut(&str) -> R + 'static, R: elements::Shown> IntoCallback<sys::kiln_fn_text> for F {
    fn into_callback(self) -> sys::kiln_fn_text {
        unsafe extern "C" fn call<F: FnMut(&str) -> R, R>(u: *mut std::ffi::c_void, s: *const std::ffi::c_char) {
            __guard(|| {
                let s = if s.is_null() { Default::default() } else { unsafe { CStr::from_ptr(s) }.to_string_lossy() };
                drop(unsafe { (*(u as *mut F))(&s) })
            })
        }
        unsafe extern "C" fn drop_it<F>(u: *mut std::ffi::c_void) { drop(unsafe { Box::from_raw(u as *mut F) }) }
        let mut c = sys::kiln_fn_text::default();
        c.call = Some(call::<F, R>);
        c.user = Box::into_raw(Box::new(self)) as *mut std::ffi::c_void;
        c.drop = Some(drop_it::<F>);
        c
    }
}
__kiln_callback!(@release sys::kiln_fn_text);
__kiln_callback!(sys::kiln_fn_float, (v: f32) -> ());
__kiln_callback!(sys::kiln_fn_text_layout, (l: *const sys::kiln_text_layout_result) -> ());
__kiln_callback!(sys::kiln_fn_lazy, (s: *mut sys::kiln_lazy) -> ());
__kiln_callback!(sys::kiln_fn_item_key, (i: i32) -> sys::kiln_key);
__kiln_callback!(sys::kiln_fn_layout_coordinates, (c: *const sys::kiln_layout_coordinates) -> ());
__kiln_callback!(sys::kiln_fn_size, (s: sys::kiln_int_size) -> ());
__kiln_callback!(sys::kiln_fn_draw, (d: crate::Draw) -> ());
__kiln_callback!(sys::kiln_fn_shape_path, (path: *mut sys::kiln_path, size: sys::kiln_size, rtl: bool) -> ());
__kiln_callback!(sys::kiln_fn_place, (s: *mut sys::kiln_placement) -> ());
__kiln_callback!(sys::kiln_fn_measure, (s: *mut sys::kiln_measure, m: *const *mut sys::kiln_measurable, n: usize, c: sys::kiln_int_constraints) -> *mut sys::kiln_measure_result);
__kiln_callback!(sys::kiln_fn_layout_modifier, (s: *mut sys::kiln_measure, m: *mut sys::kiln_measurable, c: sys::kiln_int_constraints) -> *mut sys::kiln_measure_result);
__kiln_callback!(sys::kiln_fn_intent, (i: *const sys::kiln_intent) -> ());
__kiln_callback!(sys::kiln_fn_lazy_grid, (s: *mut sys::kiln_lazy_grid) -> ());
__kiln_callback!(sys::kiln_fn_staggered_grid, (s: *mut sys::kiln_staggered_grid) -> ());
__kiln_callback!(sys::kiln_fn_item_full_line, (i: i32) -> bool);
__kiln_callback!(sys::kiln_fn_grid_span, (i: i32, max_current_line_span: i32, max_line_span: i32) -> i32);
__kiln_callback!(sys::kiln_fn_count, () -> i32);
__kiln_callback!(sys::kiln_fn_effect, () -> sys::kiln_fn);
__kiln_callback!(sys::kiln_fn_volition_state, (f: *mut sys::kiln_volition_fields) -> ());
__kiln_callback!(sys::kiln_fn_volition_lines, (l: *mut sys::kiln_volition_lines) -> ());
__kiln_callback!(sys::kiln_fn_volition_go, (n: *const ::std::ffi::c_char, a: *const ::std::ffi::c_char) -> *const ::std::ffi::c_char);
__kiln_callback!(sys::kiln_fn_task, (t: crate::Task) -> ());
__kiln_callback!(sys::kiln_fn_task_frame, (t: crate::Task, time: i64) -> ());
__kiln_callback!(sys::kiln_fn_constraints, (c: *const sys::kiln_constraints) -> ());
__kiln_callback!(sys::kiln_fn_view_factory, (env: *mut ::std::ffi::c_void, context: *mut ::std::ffi::c_void) -> *mut ::std::ffi::c_void);
__kiln_callback!(sys::kiln_fn_view, (env: *mut ::std::ffi::c_void, view: *mut ::std::ffi::c_void) -> ());

/// A callback that kiln made, as `m3::text_field_decorator` gives: for a setting that takes such a
/// callback, or to call. It goes with this, or with what it was given to.
pub struct GivenCallback<C: elements::CCallback>(pub(crate) C);
impl<C: elements::CCallback> IntoCallback<C> for GivenCallback<C> {
    fn into_callback(self) -> C { std::mem::ManuallyDrop::new(self).0 }
}
impl<C: elements::CCallback> Drop for GivenCallback<C> {
    fn drop(&mut self) { self.0.release() }
}
impl GivenCallback<sys::kiln_fn_fn> {
    /// Shows it, with `content` inside: the content that a `decorator` closure is given, or your own.
    pub fn show(&self, content: impl IntoCallback<sys::kiln_fn>) {
        let content = content.into_callback();
        match self.0.call {
            Some(call) => unsafe { call(self.0.user, content) },
            None => drop(GivenCallback(content)),
        }
    }
}
macro_rules! given_of {
    ($($c:ident($($a:ident: $t:ty),*) -> $r:ty;)*) => { $(
        impl GivenCallback<sys::$c> {
            /// What it answers for these.
            pub fn of(&self, $($a: $t),*) -> $r { self.0.call.map_or_else(Default::default, |call| unsafe { call(self.0.user, $($a),*) }) }
        }
    )* };
}
given_of! {
    kiln_fn_float_to_float(x: f32) -> f32;
    kiln_m3_fn_float_to_dp(x: f32) -> f32;
    kiln_m3_fn_float_to_color(x: f32) -> sys::kiln_color;
    kiln_m3_fn_int_int_to_int(a: i32, b: i32) -> i32;
}
/// What a `decorator` closure is given can be handed on.
impl IntoCallback<sys::kiln_fn> for sys::kiln_fn {
    fn into_callback(self) -> sys::kiln_fn { self }
}

/// In place of a callback: none, so what it is for goes by its default.
/// `slide_in_horizontally_with(NoCallback, tween(300))`
#[derive(Clone, Copy, Debug, Default)]
pub struct NoCallback;
impl<C: Default> IntoCallback<C> for NoCallback {
    fn into_callback(self) -> C { C::default() }
}

/// No callback.
pub fn none<C: Default>() -> C { C::default() }

// --- Values ---------------------------------------------------------------------------------

/// A colour from 0xAARRGGBB.
pub const fn argb(v: u32) -> sys::kiln_color { 0x1_0000_0000 | v as u64 }
pub const UNSPECIFIED: sys::kiln_color = 0;

/// A text in a struct that a callback is given: `change.from.to_str()`; empty when there is none.
pub trait CText { fn to_str(&self) -> &str; }
impl CText for *const std::ffi::c_char {
    fn to_str(&self) -> &str { if self.is_null() { "" } else { unsafe { std::ffi::CStr::from_ptr(*self) }.to_str().unwrap_or("") } }
}

pub(crate) struct CStrBuf(CString);
impl CStrBuf {
    pub(crate) fn new(s: &str) -> Self { CStrBuf(CString::new(s.replace('\0', "")).unwrap()) }
    pub(crate) fn ptr(&self) -> *const std::ffi::c_char { self.0.as_ptr() }
}
/// A text kiln gives a closure, good during the call: used as a `&str`.
#[repr(transparent)]
#[derive(Clone, Copy)]
pub struct TextArg<'a>(*const std::ffi::c_char, std::marker::PhantomData<&'a str>);
impl std::ops::Deref for TextArg<'_> {
    type Target = str;
    fn deref(&self) -> &str { if self.0.is_null() { "" } else { unsafe { CStr::from_ptr(self.0) }.to_str().unwrap_or("") } }
}
impl std::fmt::Display for TextArg<'_> { fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result { f.write_str(self) } }
impl std::fmt::Debug for TextArg<'_> { fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result { std::fmt::Debug::fmt(&**self, f) } }
impl PartialEq<&str> for TextArg<'_> { fn eq(&self, other: &&str) -> bool { **self == **other } }

pub(crate) fn from_c(s: *const std::ffi::c_char) -> String {
    if s.is_null() { String::new() } else { unsafe { CStr::from_ptr(s) }.to_string_lossy().into_owned() }
}

pub(crate) fn from_c_opt(s: *const std::ffi::c_char) -> Option<String> { (!s.is_null()).then(|| from_c(s)) }

// --- Keys -----------------------------------------------------------------------------------

fn fnv(s: &str) -> u64 {
    let mut h: u64 = 0xcbf29ce484222325;
    for b in s.bytes() {
        h ^= b as u64;
        h = h.wrapping_mul(0x100000001b3);
    }
    h
}

/// The key of the calling code's location (what KILN_HERE gives in C).
#[track_caller]
pub fn here() -> sys::kiln_key {
    let l = Location::caller();
    sys::kiln_key { value: (fnv(l.file()) ^ ((l.line() as u64) << 20) ^ ((l.column() as u64) << 1)) | 1, explicit_key: false }
}
pub fn key_i64(v: i64) -> sys::kiln_key { sys::kiln_key { value: (v as u64).wrapping_mul(0x9E3779B97F4A7C15).wrapping_add(1), explicit_key: true } }
pub fn key_text(s: &str) -> sys::kiln_key { sys::kiln_key { value: fnv(s) | 1, explicit_key: true } }

/// The number a [`key_i64`] key was made of.
pub fn key_to_i64(k: sys::kiln_key) -> i64 { k.value.wrapping_sub(1).wrapping_mul(0xF1DE83E19937733D) as i64 }

/// What says which content is meant: a number, a string, or a key.
pub trait ToKey { fn to_key(self) -> sys::kiln_key; }
impl ToKey for sys::kiln_key { fn to_key(self) -> sys::kiln_key { self } }
impl ToKey for i64 { fn to_key(self) -> sys::kiln_key { key_i64(self) } }
impl ToKey for i32 { fn to_key(self) -> sys::kiln_key { key_i64(self as i64) } }
impl ToKey for usize { fn to_key(self) -> sys::kiln_key { key_i64(self as i64) } }
impl ToKey for bool { fn to_key(self) -> sys::kiln_key { key_i64(self as i64) } }
impl ToKey for &str { fn to_key(self) -> sys::kiln_key { key_text(self) } }

impl ToKey for () { fn to_key(self) -> sys::kiln_key { key_i64(0) } }      // nothing to tell apart

/// `key(k) { content }`: content with its own identity (items in a loop).
pub fn key(k: impl ToKey, content: impl IntoCallback<sys::kiln_fn>) {
    unsafe { sys::kiln_group(k.to_key(), content.into_callback()) }
}

// --- App ------------------------------------------------------------------------------------

/// The app's content (call from `kiln_main`).
pub fn set_content(app: *mut sys::kiln_app, content: impl IntoCallback<sys::kiln_fn>) {
    unsafe { sys::kiln_app_set_content(app, content.into_callback()) }
}

// --- Modifiers ------------------------------------------------------------------------------

/// Settings kept apart from an element, to give to one with [`Chain::modifier`]. Good for the
/// content that made them and all content inside it.
#[derive(Clone, Copy)]
pub struct Modifier(*mut sys::kiln_modifier);

impl Default for Modifier { fn default() -> Self { Modifier::new() } }

impl Modifier {
    pub fn new() -> Self { Modifier(std::ptr::null_mut()) }
    pub(crate) fn of(raw: *const sys::kiln_modifier) -> Self { Modifier(raw.cast_mut()) }
    pub fn raw(self) -> *const sys::kiln_modifier { self.0 }
}

/// An alignment line (a baseline, a component's line). Static, compared by identity.
#[derive(Clone, Copy)]
pub struct AlignmentLine(pub *const sys::kiln_alignment_line);
impl AlignmentLine {
    pub fn first_baseline() -> Self { AlignmentLine(unsafe { sys::kiln_first_baseline() }) }
    pub fn last_baseline() -> Self { AlignmentLine(unsafe { sys::kiln_last_baseline() }) }
    /// A line of your own at a height in the element, the same one for the same name. A layout around several
    /// that have it takes the last, or the first.
    pub fn horizontal(name: &str, last: bool) -> Self { let n = CStrBuf::new(name); AlignmentLine(unsafe { sys::kiln_alignment_line_named(n.ptr(), true, last) }) }
    /// One at a distance from its left.
    pub fn vertical(name: &str, last: bool) -> Self { let n = CStrBuf::new(name); AlignmentLine(unsafe { sys::kiln_alignment_line_named(n.ptr(), false, last) }) }
}

// --- Values that are shared ---------------------------------------------------------------------

/// What C makes is lent until the callback that is running returns. This gives it back when `f` returns: for
/// a thread of your own that uses the raw calls, and for long loops of them. The crate's own types do it themselves.
pub fn pool<R>(f: impl FnOnce() -> R) -> R {
    struct Pool;
    impl Drop for Pool { fn drop(&mut self) { unsafe { sys::kiln_pool_end() } } }
    unsafe { sys::kiln_pool_begin() };
    let _pool = Pool;
    f()
}
/// One that C made, kept.
macro_rules! lent { ($keep:ident, $make:expr) => { $crate::pool(|| unsafe { sys::$keep($make) }) }; }
pub(crate) use lent;

/// A shape. Cloning one is cheap: the clones share it.
pub struct Shape(*mut sys::kiln_shape);
impl Shape {
    pub fn rectangle() -> Self { Shape(lent!(kiln_shape_keep, sys::kiln_shape_rectangle())) }
    pub fn circle() -> Self { Shape(lent!(kiln_shape_keep, sys::kiln_shape_circle())) }
    pub fn rounded(dp: f32) -> Self { Shape(lent!(kiln_shape_keep, sys::kiln_shape_rounded(dp))) }
    pub fn rounded_percent(p: f32) -> Self { Shape(lent!(kiln_shape_keep, sys::kiln_shape_rounded_percent(p))) }
    pub fn cut(dp: f32) -> Self { Shape(lent!(kiln_shape_keep, sys::kiln_shape_cut(dp))) }
    /// The corners from the top start clockwise, dp.
    pub fn rounded_corners(top_start: impl Num, top_end: impl Num, bottom_end: impl Num, bottom_start: impl Num) -> Self {
        Shape(lent!(kiln_shape_keep, sys::kiln_shape_rounded_corners(top_start.num(), top_end.num(), bottom_end.num(), bottom_start.num())))
    }
    pub fn cut_corners(top_start: impl Num, top_end: impl Num, bottom_end: impl Num, bottom_start: impl Num) -> Self {
        Shape(lent!(kiln_shape_keep, sys::kiln_shape_cut_corners(top_start.num(), top_end.num(), bottom_end.num(), bottom_start.num())))
    }
    /// The corners from the top left clockwise, dp: the same whichever way the text runs.
    pub fn rounded_absolute(top_left: impl Num, top_right: impl Num, bottom_right: impl Num, bottom_left: impl Num) -> Self {
        Shape(lent!(kiln_shape_keep, sys::kiln_shape_rounded_absolute(top_left.num(), top_right.num(), bottom_right.num(), bottom_left.num())))
    }
    pub fn cut_absolute(top_left: impl Num, top_right: impl Num, bottom_right: impl Num, bottom_left: impl Num) -> Self {
        Shape(lent!(kiln_shape_keep, sys::kiln_shape_cut_absolute(top_left.num(), top_right.num(), bottom_right.num(), bottom_left.num())))
    }
    /// A shape of your own: `build(path, size, rtl)` adds its outline, for an element of this size (px).
    pub fn path(mut build: impl FnMut(&mut Path, sys::kiln_size, bool) + 'static) -> Self {
        let on: sys::kiln_fn_shape_path = (move |out: *mut sys::kiln_path, size: sys::kiln_size, rtl: bool| {
            let mut p = Path::new();
            build(&mut p, size, rtl);
            unsafe { sys::kiln_path_assign(out, p.0) }
        }).into_callback();
        Shape(lent!(kiln_shape_keep, sys::kiln_shape_path(on)))
    }
    pub fn from_raw(shape: *const sys::kiln_shape) -> Self { Shape(unsafe { sys::kiln_shape_keep(shape) }) }
    pub fn raw(&self) -> *const sys::kiln_shape { self.0 }
}
impl Clone for Shape { fn clone(&self) -> Self { Shape(unsafe { sys::kiln_shape_keep(self.0) }) } }
impl Drop for Shape { fn drop(&mut self) { unsafe { sys::kiln_shape_free(self.0) } } }

/// What a C optional holds.
macro_rules! given { ($e:expr) => {{ let v = $e; if v.set { Some(v.value) } else { None } }}; }
pub(crate) use given;
/// What a function writes to an array of its caller's.
#[allow(dead_code)]
pub(crate) fn listed<T: Copy>(mut write: impl FnMut(*mut T, usize) -> usize) -> Vec<T> {
    let mut all = Vec::with_capacity(write(std::ptr::null_mut(), 0));
    let n = write(all.as_mut_ptr(), all.capacity());
    unsafe { all.set_len(n.min(all.capacity())) };
    all
}
#[allow(dead_code)]
pub(crate) fn listed_texts(write: impl FnMut(*mut *const std::ffi::c_char, usize) -> usize) -> Vec<String> {
    listed(write).into_iter().map(from_c).collect()
}

// --- State ----------------------------------------------------------------------------------

/// Values a [`State`] can hold: numbers, `bool`, `String`, and what is a [`Value`].
pub trait StateValue: Sized {
    type Handle;
    fn new(initial: Self) -> *mut Self::Handle;
    /// # Safety
    /// Nothing may use the handle afterwards, and it was made with `new`.
    unsafe fn free(h: *mut Self::Handle);
    fn with<R>(h: *mut Self::Handle, read: impl FnOnce(&Self) -> R) -> R { read(&Self::get(h)) }
    fn update(h: *mut Self::Handle, change: impl FnOnce(&mut Self)) { let mut v = Self::get(h); change(&mut v); Self::set(h, v); }
    fn remember(key: sys::kiln_key, initial: Self, saveable: bool) -> *mut Self::Handle;
    fn get(h: *mut Self::Handle) -> Self;
    fn set(h: *mut Self::Handle, v: Self);
}
impl StateValue for i64 {
    type Handle = sys::kiln_state_i64;
    fn new(v: i64) -> *mut Self::Handle { unsafe { sys::kiln_state_i64_new(v) } }
    unsafe fn free(h: *mut Self::Handle) { unsafe { sys::kiln_state_i64_free(h) } }
    fn remember(k: sys::kiln_key, v: i64, s: bool) -> *mut Self::Handle {
        unsafe { if s { sys::kiln_remember_saveable_i64(k, v) } else { sys::kiln_remember_state_i64(k, v) } }
    }
    fn get(h: *mut Self::Handle) -> i64 { unsafe { sys::kiln_state_i64_value(h) } }
    fn set(h: *mut Self::Handle, v: i64) { unsafe { sys::kiln_state_i64_set(h, v) } }
}
impl StateValue for bool {
    type Handle = sys::kiln_state_i64;
    fn new(v: bool) -> *mut Self::Handle { i64::new(v as i64) }
    unsafe fn free(h: *mut Self::Handle) { unsafe { i64::free(h) } }
    fn remember(k: sys::kiln_key, v: bool, s: bool) -> *mut Self::Handle { i64::remember(k, v as i64, s) }
    fn get(h: *mut Self::Handle) -> bool { i64::get(h) != 0 }
    fn set(h: *mut Self::Handle, v: bool) { i64::set(h, v as i64) }
}
impl StateValue for f64 {
    type Handle = sys::kiln_state_f64;
    fn new(v: f64) -> *mut Self::Handle { unsafe { sys::kiln_state_f64_new(v) } }
    unsafe fn free(h: *mut Self::Handle) { unsafe { sys::kiln_state_f64_free(h) } }
    fn remember(k: sys::kiln_key, v: f64, s: bool) -> *mut Self::Handle {
        unsafe { if s { sys::kiln_remember_saveable_f64(k, v) } else { sys::kiln_remember_state_f64(k, v) } }
    }
    fn get(h: *mut Self::Handle) -> f64 { unsafe { sys::kiln_state_f64_value(h) } }
    fn set(h: *mut Self::Handle, v: f64) { unsafe { sys::kiln_state_f64_set(h, v) } }
}
macro_rules! whole_number_states { ($($t:ty),*) => { $(impl StateValue for $t {
    type Handle = sys::kiln_state_i64;
    fn new(v: $t) -> *mut Self::Handle { i64::new(v as i64) }
    unsafe fn free(h: *mut Self::Handle) { unsafe { i64::free(h) } }
    fn remember(k: sys::kiln_key, v: $t, s: bool) -> *mut Self::Handle { i64::remember(k, v as i64, s) }
    fn get(h: *mut Self::Handle) -> $t { i64::get(h) as $t }
    fn set(h: *mut Self::Handle, v: $t) { i64::set(h, v as i64) }
})* } }
whole_number_states!(i32, u32, u64, usize);
impl StateValue for f32 {
    type Handle = sys::kiln_state_f64;
    fn new(v: f32) -> *mut Self::Handle { f64::new(v as f64) }
    unsafe fn free(h: *mut Self::Handle) { unsafe { f64::free(h) } }
    fn remember(k: sys::kiln_key, v: f32, s: bool) -> *mut Self::Handle { f64::remember(k, v as f64, s) }
    fn get(h: *mut Self::Handle) -> f32 { f64::get(h) as f32 }
    fn set(h: *mut Self::Handle, v: f32) { f64::set(h, v as f64) }
}
impl StateValue for String {
    type Handle = sys::kiln_state_text;
    fn new(v: String) -> *mut Self::Handle { let c = CStrBuf::new(&v); unsafe { sys::kiln_state_text_new(c.ptr()) } }
    unsafe fn free(h: *mut Self::Handle) { unsafe { sys::kiln_state_text_free(h) } }
    fn remember(k: sys::kiln_key, v: String, s: bool) -> *mut Self::Handle {
        let c = CStrBuf::new(&v);
        unsafe { if s { sys::kiln_remember_saveable_text(k, c.ptr()) } else { sys::kiln_remember_state_text(k, c.ptr()) } }
    }
    fn get(h: *mut Self::Handle) -> String { from_c(unsafe { sys::kiln_state_text_value(h) }) }
    fn set(h: *mut Self::Handle, v: String) {
        let c = CStrBuf::new(&v);
        unsafe { sys::kiln_state_text_set(h, c.ptr()) }
    }
}

/// A type of your own that a [`State`] can hold: `impl kiln::Value for Note {}`. Lists, maps and options
/// of such values are values too.
pub trait Value: Clone + PartialEq + 'static {}
impl Value for &'static str {}
impl<T: Clone + PartialEq + 'static> Value for Vec<T> {}
impl<T: Clone + PartialEq + 'static> Value for Option<T> {}
impl<T: Clone + PartialEq + 'static> Value for std::rc::Rc<T> {}
impl<T: Clone + PartialEq + 'static> Value for std::sync::Arc<T> {}
impl<K: Clone + Eq + std::hash::Hash + 'static, V: Clone + PartialEq + 'static> Value for std::collections::HashMap<K, V> {}
impl<K: Clone + Ord + 'static, V: Clone + PartialEq + 'static> Value for std::collections::BTreeMap<K, V> {}
impl<T: Clone + Eq + std::hash::Hash + 'static> Value for std::collections::HashSet<T> {}
impl<T: Clone + Ord + 'static> Value for std::collections::BTreeSet<T> {}
impl<A: Clone + PartialEq + 'static, B: Clone + PartialEq + 'static> Value for (A, B) {}
impl<A: Clone + PartialEq + 'static, B: Clone + PartialEq + 'static, C: Clone + PartialEq + 'static> Value for (A, B, C) {}

/// A [`Value`], and the number that tells kiln that it changed.
#[doc(hidden)]
pub struct Shared<T> { value: std::cell::RefCell<T>, changes: std::cell::Cell<i64>, version: *mut sys::kiln_state_i64 }
impl<T> Shared<T> {
    fn make(value: T) -> Self { Shared { value: value.into(), changes: 0.into(), version: unsafe { sys::kiln_state_i64_new(0) } } }
    fn read(&self) -> std::cell::Ref<'_, T> { i64::get(self.version); self.value.borrow() }
    fn changed(&self) { self.changes.set(self.changes.get() + 1); i64::set(self.version, self.changes.get()); }
}
impl<T> Drop for Shared<T> { fn drop(&mut self) { unsafe { sys::kiln_state_i64_free(self.version) } } }
impl<T: Value> StateValue for T {
    type Handle = Shared<T>;
    fn new(v: T) -> *mut Shared<T> { Box::into_raw(Box::new(Shared::make(v))) }
    unsafe fn free(h: *mut Self::Handle) { drop(unsafe { Box::from_raw(h) }) }
    fn remember(k: sys::kiln_key, v: T, _: bool) -> *mut Shared<T> { remember_at(k, || Shared::make(v)) }
    fn get(h: *mut Shared<T>) -> T { unsafe { &*h }.read().clone() }
    fn set(h: *mut Shared<T>, v: T) {
        let s = unsafe { &*h };
        if *s.value.borrow() == v { return; }
        // The old value is dropped after the borrow: dropping it may read states.
        let _old = s.value.replace(v);
        s.changed();
    }
    fn with<R>(h: *mut Shared<T>, read: impl FnOnce(&T) -> R) -> R { read(&unsafe { &*h }.read()) }
    fn update(h: *mut Shared<T>, change: impl FnOnce(&mut T)) {
        let s = unsafe { &*h };
        change(&mut s.value.borrow_mut());
        s.changed();
    }
}

/// Values that come back after the system ended the app (see [`remember_saveable`]).
pub trait Saveable: StateValue {}
macro_rules! saveable { ($($t:ty),*) => { $(impl Saveable for $t {})* } }
saveable!(i64, bool, f64, i32, u32, u64, usize, f32, String);

/// An observable value remembered at its call. Reading it in content subscribes that content.
pub struct State<T: StateValue>(*mut T::Handle);
impl<T: StateValue> Clone for State<T> { fn clone(&self) -> Self { *self } }
impl<T: StateValue> Copy for State<T> {}
impl<T: StateValue> State<T> {
    pub fn get(&self) -> T { T::get(self.0) }
    pub fn set(&self, v: T) { T::set(self.0, v) }
    /// Reads it without a copy.
    pub fn with<R>(&self, read: impl FnOnce(&T) -> R) -> R { T::with(self.0, read) }
    /// Changes it in place: `list.update(|l| l.push(1))`.
    pub fn update(&self, change: impl FnOnce(&mut T)) { T::update(self.0, change) }
    /// One outside content, kept for as long as the app runs.
    pub fn for_app(initial: T) -> Self { State(T::new(initial)) }
    /// Frees one made with [`State::for_app`], as for something that is closed.
    /// # Safety
    /// No content shows it any more, and no copy of it is used again.
    pub unsafe fn free(self) { unsafe { T::free(self.0) } }
}

/// `remember { mutableStateOf(initial) }`
#[track_caller]
pub fn remember_state<T: StateValue>(initial: T) -> State<T> { State(T::remember(here(), initial, false)) }
/// `rememberSaveable { mutableStateOf(initial) }`
#[track_caller]
pub fn remember_saveable<T: Saveable>(initial: T) -> State<T> { State(T::remember(here(), initial, true)) }

/// `remember { init() }`: a value of any type kept while the call stays. The reference is valid
/// for the current composition of this call.
#[track_caller]
pub fn remember<T: 'static, I: FnOnce() -> T>(init: I) -> &'static mut T { unsafe { &mut *remember_at(here(), init) } }
fn remember_at<T: 'static, I: FnOnce() -> T>(key: sys::kiln_key, init: I) -> *mut T {
    struct Ctx<I>(Option<I>);
    unsafe extern "C" fn make<T, I: FnOnce() -> T>(u: *mut c_void) -> *mut c_void {
        let ctx = unsafe { &mut *(u as *mut Ctx<I>) };
        Box::into_raw(Box::new((ctx.0.take().unwrap())())) as *mut c_void
    }
    unsafe extern "C" fn drop_value<T>(v: *mut c_void) { drop(unsafe { Box::from_raw(v as *mut T) }) }
    let mut ctx = Ctx(Some(init));
    let ri = sys::kiln_remember_init {
        call: Some(make::<T, I>),
        user: &mut ctx as *mut _ as *mut c_void,
        drop_value: Some(drop_value::<T>),
    };
    unsafe { sys::kiln_remember(key, std::ptr::null(), 0, ri) as *mut T }
}

/// [`remember_saveable`] for a value of your own: `save` gives a text, and `restore` makes the value of it
/// again (`None`: `initial`).
#[track_caller]
pub fn remember_saveable_as<T: Value>(initial: T, save: impl Fn(&T) -> String + 'static, restore: impl FnOnce(&str) -> Option<T>) -> State<T> {
    type Slot<T> = std::rc::Rc<std::cell::Cell<*const Shared<T>>>;
    let key = here();
    let slot: Slot<T> = unsafe { &*remember_at(key, || Slot::<T>::new(std::ptr::null::<Shared<T>>().into())) }.clone();
    let kept = slot.clone();
    let save = move || save(&unsafe { &*kept.get() }.value.borrow());
    let saved = from_c_opt(unsafe { sys::kiln_remember_saved_text(key, save.into_callback()) });
    let state = remember_at(key, || Shared::make(saved.and_then(|s| restore(&s)).unwrap_or(initial)));
    slot.set(state);
    State(state)
}

/// A value made from states (`derivedStateOf`).
pub struct Derived<T: 'static>(*mut sys::kiln_derived_i64, &'static std::cell::RefCell<(Option<T>, i64)>);
impl<T> Clone for Derived<T> { fn clone(&self) -> Self { *self } }
impl<T> Copy for Derived<T> {}
impl<T: Clone> Derived<T> {
    pub fn get(&self) -> T { self.with(T::clone) }
}
impl<T> Derived<T> {
    pub fn with<R>(&self, read: impl FnOnce(&T) -> R) -> R {
        unsafe { sys::kiln_derived_i64_value(self.0) };
        read(self.1.borrow().0.as_ref().unwrap())
    }
}
/// Content that reads it runs again when the value is another, not whenever the states `compute` reads
/// change. The first `compute` is kept: give it states, not their values.
#[track_caller]
pub fn remember_derived<T: PartialEq + 'static>(compute: impl FnMut() -> T + 'static) -> Derived<T> { remember_derived_with(0, compute) }
/// The first `compute` is kept until `input` changes.
#[track_caller]
pub fn remember_derived_with<T: PartialEq + 'static>(input: impl ToKey, mut compute: impl FnMut() -> T + 'static) -> Derived<T> {
    type Made<T> = std::rc::Rc<std::cell::RefCell<(Option<T>, i64)>>;
    let key = here();
    let made: &'static Made<T> = unsafe { &*remember_at(key, || Made::<T>::new((None, 0).into())) };
    let kept = made.clone();
    let count = move || -> i64 { changes_of(&kept, compute()) };
    Derived(unsafe { sys::kiln_remember_derived_i64(key, input.to_key(), count.into_callback()) }, made)
}
/// How often a value has been another, kept with it.
fn changes_of<T: PartialEq>(last: &std::cell::RefCell<(Option<T>, i64)>, next: T) -> i64 {
    let mut last = last.borrow_mut();
    if last.0.as_ref() != Some(&next) { *last = (Some(next), last.1 + 1); }
    last.1
}

/// `changed` runs with what `read` gives, now and when a state it read makes it another, without the
/// content running again (`snapshotFlow`). The first of each are kept.
#[track_caller]
pub fn on_change<T: PartialEq + 'static>(read: impl FnMut() -> T + 'static, changed: impl FnMut(&T) + 'static) { on_change_with(0, read, changed) }
/// The first of each are kept until `input` changes.
#[track_caller]
pub fn on_change_with<T: PartialEq + 'static>(input: impl ToKey, mut read: impl FnMut() -> T + 'static, mut changed: impl FnMut(&T) + 'static) {
    let last = std::rc::Rc::new(std::cell::RefCell::new((None, 0)));
    let kept = last.clone();
    let count = move || -> i64 { changes_of(&kept, read()) };
    let call = move |_: i64| changed(last.borrow().0.as_ref().unwrap());
    unsafe { sys::kiln_on_i64_change(here(), input.to_key(), count.into_callback(), call.into_callback()) }
}

/// A value of your own for all the content inside, such as the app's theme (a `CompositionLocal`):
/// `static THEME: Local<Theme> = Local::new(Theme::light);`
pub struct Local<T> { otherwise: fn() -> T, handle: std::sync::OnceLock<usize> }
impl<T: Clone + PartialEq + 'static> Local<T> {
    /// `otherwise` gives the value where none is provided.
    pub const fn new(otherwise: fn() -> T) -> Self { Local { otherwise, handle: std::sync::OnceLock::new() } }
    fn raw(&self) -> *mut sys::kiln_local { *self.handle.get_or_init(|| unsafe { sys::kiln_local_new() } as usize) as *mut _ }
    /// Content that asks runs again when it is another.
    pub fn current(&self) -> T {
        unsafe { (sys::kiln_local_current(self.raw()) as *const T).as_ref() }.map_or_else(self.otherwise, T::clone)
    }
    #[track_caller]
    pub fn provide(&self, value: T, content: impl IntoCallback<sys::kiln_fn>) {
        unsafe extern "C" fn equals<T: PartialEq>(a: *const c_void, b: *const c_void) -> bool { guard(|| unsafe { *(a as *const T) == *(b as *const T) }) }
        unsafe extern "C" fn drop_value<T>(v: *mut c_void) { drop(unsafe { Box::from_raw(v as *mut T) }) }
        let value = sys::kiln_local_value { value: Box::into_raw(Box::new(value)) as *mut c_void, equals: Some(equals::<T>), drop: Some(drop_value::<T>) };
        unsafe { sys::kiln_with_local(here(), self.raw(), value, content.into_callback()) }
    }
}

// --- Effects --------------------------------------------------------------------------------

#[track_caller]
pub fn side_effect(effect: impl FnMut() + 'static) { unsafe { sys::kiln_side_effect(here(), effect.into_callback()) } }

/// `on_back` runs for the back gesture, button or key while `enabled`, instead of what is outside
/// this call. The last composed enabled handler wins.
#[track_caller]
pub fn back_handler(enabled: bool, on_back: impl FnMut() + 'static) { unsafe { sys::kiln_back_handler(here(), enabled, on_back.into_callback()) } }

/// Whether the app shows in dark colours now; content that asks runs again when it changes.
pub fn system_is_in_dark_theme() -> bool { unsafe { sys::kiln_system_is_in_dark_theme() } }

/// `DisposableEffect(keys)`: `effect` returns the closure run when the call leaves.
#[track_caller]
pub fn disposable_effect<D: FnMut() + 'static>(keys: &[u64], mut effect: impl FnMut() -> D + 'static) {
    let wrapped = move || -> sys::kiln_fn { effect().into_callback() };
    unsafe { sys::kiln_disposable_effect(here(), keys.as_ptr(), keys.len(), wrapped.into_callback()) }
}

/// A launched effect's handle, valid during the step it is given to.
#[derive(Clone, Copy)]
#[repr(transparent)]
pub struct Task(*mut sys::kiln_task);
impl Task {
    /// `next` runs after `ms`, unless the effect is cancelled before.
    pub fn delay(&self, ms: i64, next: impl FnOnce(&Task) + 'static) {
        let mut next = Some(next);
        let c = move |t: Task| if let Some(next) = next.take() { next(&t) };
        unsafe { sys::kiln_task_delay(self.0, ms, c.into_callback()) }
    }
    /// `next(task, time)` runs before the next frame, with its time in nanoseconds.
    pub fn next_frame(&self, next: impl FnOnce(&Task, i64) + 'static) {
        let mut next = Some(next);
        let c = move |t: Task, time: i64| if let Some(next) = next.take() { next(&t, time) };
        unsafe { sys::kiln_task_next_frame(self.0, c.into_callback()) }
    }
    /// In a scroll of your own: moves so many px and gives how many it could.
    pub fn scroll_by(&self, pixels: f32) -> f32 { unsafe { sys::kiln_task_scroll_by(self.0, pixels) } }
    /// In a drag of your own.
    pub fn drag_by(&self, pixels: f32) { unsafe { sys::kiln_task_drag_by(self.0, pixels) } }
}
/// `LaunchedEffect(keys)`: a task tied to the call, cancelled when the call leaves or the keys
/// change. It goes on as long as each step asks for a next one.
#[track_caller]
pub fn launched_effect(keys: &[u64], mut start: impl FnMut(&Task) + 'static) {
    let c = move |t: Task| start(&t);
    unsafe { sys::kiln_launched_effect(here(), keys.as_ptr(), keys.len(), c.into_callback()) }
}

// --- Text fields ----------------------------------------------------------------------------

/// A remembered text field state.
#[derive(Clone, Copy)]
pub struct TextFieldState(pub(crate) *mut sys::kiln_text_field_state);
impl TextFieldState {
    pub fn text(&self) -> String { from_c(unsafe { sys::kiln_text_field_state_text(self.0) }) }
    pub fn set_text(&self, t: &str) {
        let c = CStrBuf::new(t);
        unsafe { sys::kiln_text_field_state_set_text(self.0, c.ptr()) }
    }
    pub fn raw(&self) -> *mut sys::kiln_text_field_state { self.0 }
}
#[track_caller]
pub fn remember_text_field_state(initial: &str) -> TextFieldState {
    let c = CStrBuf::new(initial);
    TextFieldState(unsafe { sys::kiln_remember_text_field_state(here(), c.ptr()) })
}

// --- Scrolling and lazy lists ---------------------------------------------------------------

#[derive(Clone, Copy)]
pub struct ScrollState(*mut sys::kiln_scroll_state);
impl ScrollState {
    pub fn value(&self) -> i32 { unsafe { sys::kiln_scroll_state_value(self.0) } }
    pub fn max_value(&self) -> i32 { unsafe { sys::kiln_scroll_state_max_value(self.0) } }
    pub fn animate_to(&self, v: i32) { unsafe { sys::kiln_scroll_state_animate_to(self.0, v, none()) } }
    /// What a scrollbar draws of it (material3::non_interactive_scrollbar).
    pub fn scroll_indicator(&self) -> *const sys::kiln_scroll_indicator_state {
        unsafe { sys::kiln_scrollable_state_scroll_indicator(sys::kiln_scroll_state_scrollable(self.0)) }
    }
}
#[track_caller]
pub fn remember_scroll_state() -> ScrollState { ScrollState(unsafe { sys::kiln_remember_scroll_state(here(), 0) }) }

// --- Animation ------------------------------------------------------------------------------

/// `target`, or on the way to it since it changed.
#[track_caller]
pub fn animate_float(target: f32) -> f32 { unsafe { sys::kiln_animate_float(here(), target, std::ptr::null()) } }
#[track_caller]
pub fn animate_float_with(target: f32, spec: impl Handle<sys::kiln_anim_spec>) -> f32 {
    let mut keep = Keep::default();
    unsafe { sys::kiln_animate_float(here(), target, spec.hold(&mut keep)) }
}
/// dp.
#[track_caller]
pub fn animate_dp(target: f32) -> f32 { unsafe { sys::kiln_animate_dp(here(), target, std::ptr::null()) } }
#[track_caller]
pub fn animate_dp_with(target: f32, spec: impl Handle<sys::kiln_anim_spec>) -> f32 {
    let mut keep = Keep::default();
    unsafe { sys::kiln_animate_dp(here(), target, spec.hold(&mut keep)) }
}
#[track_caller]
pub fn animate_color(target: sys::kiln_color) -> sys::kiln_color { unsafe { sys::kiln_animate_color(here(), target, std::ptr::null()) } }
#[track_caller]
pub fn animate_color_with(target: sys::kiln_color, spec: impl Handle<sys::kiln_anim_spec>) -> sys::kiln_color {
    let mut keep = Keep::default();
    unsafe { sys::kiln_animate_color(here(), target, spec.hold(&mut keep)) }
}
/// A measure pass (px); only valid inside the measure callback.
#[derive(Clone, Copy)]
#[repr(transparent)]
pub struct Measure(*mut sys::kiln_measure);
/// What a measure callback returns.
#[repr(transparent)]
pub struct MeasureResult(*mut sys::kiln_measure_result);
impl MeasureResult {
    /// The layout has `line` at `position`, px.
    pub fn line(self, line: AlignmentLine, position: i32) -> Self { MeasureResult(unsafe { sys::kiln_measure_result_set_line(self.0, line.0, position) }) }
    /// Everything inside it finds `ruler` at `position`, px.
    pub fn ruler(self, ruler: Ruler, position: impl elements::Num) -> Self { MeasureResult(unsafe { sys::kiln_measure_result_set_ruler(self.0, ruler.0, position.num()) }) }
}
/// A line that a layout gives everything inside it, however deep ([`MeasureResult::ruler`]), read while placing.
#[derive(Clone, Copy, PartialEq, Eq)]
pub struct Ruler(*const sys::kiln_ruler);
impl Ruler {
    pub fn raw(self) -> *const sys::kiln_ruler { self.0 }
    /// A distance from the left. The same ruler for the same name.
    pub fn vertical(name: &str) -> Ruler { let n = CStrBuf::new(name); Ruler(unsafe { sys::kiln_ruler_named(n.ptr(), true) }) }
    /// A distance from the top.
    pub fn horizontal(name: &str) -> Ruler { let n = CStrBuf::new(name); Ruler(unsafe { sys::kiln_ruler_named(n.ptr(), false) }) }
    /// For a side that `fit_inside` leaves alone.
    pub fn none() -> Ruler { Ruler(std::ptr::null()) }
    /// The left, top, right and bottom edge of the system's insets, for `fit_inside`.
    pub fn insets(of: impl Into<sys::kiln_window_insets_type>) -> [Ruler; 4] {
        let of = of.into();
        [sys::KILN_SIDES_LEFT, sys::KILN_SIDES_TOP, sys::KILN_SIDES_RIGHT, sys::KILN_SIDES_BOTTOM].map(|side| Ruler(unsafe { sys::kiln_window_insets_ruler(of, side) }))
    }
}
#[derive(Clone, Copy)]
#[repr(transparent)]
pub struct Measurable(*mut sys::kiln_measurable);
#[derive(Clone, Copy)]
#[repr(transparent)]
pub struct Placeable(*mut sys::kiln_placeable);
#[derive(Clone, Copy)]
#[repr(transparent)]
pub struct Placement(*mut sys::kiln_placement);
impl Measure {
    pub fn density(&self) -> f32 { unsafe { sys::kiln_measure_density(self.0) } }
    pub fn is_rtl(&self) -> bool { unsafe { sys::kiln_measure_is_rtl(self.0) } }
    /// This measure finds out where all will be; the one after it moves there ([`lookahead_layout`]).
    pub fn is_looking_ahead(&self) -> bool { unsafe { sys::kiln_measure_is_looking_ahead(self.0) } }
    /// layout(width, height) { place }.
    pub fn layout(&self, width: i32, height: i32, mut place: impl FnMut(&Placement) + 'static) -> MeasureResult {
        let c = move |s: *mut sys::kiln_placement| place(&Placement(s));
        MeasureResult(unsafe { sys::kiln_measure_layout(self.0, width, height, c.into_callback()) })
    }
}
impl Measurable {
    pub fn measure(&self, c: sys::kiln_int_constraints) -> Placeable { Placeable(unsafe { sys::kiln_measurable_measure(self.0, c) }) }
    pub fn layout_id(&self) -> Option<String> {
        let p = unsafe { sys::kiln_measurable_layout_id(self.0) };
        if p.is_null() { None } else { Some(crate::from_c(p)) }
    }
    /// What the element says with `layout_float`.
    pub fn layout_float(&self, name: &str, fallback: impl elements::Num) -> f32 {
        let n = CStrBuf::new(name);
        unsafe { sys::kiln_measurable_layout_float(self.0, n.ptr(), fallback.num()) }
    }
}
/// The size it wants when the other side is so long, px.
impl Measurable {
    pub fn min_intrinsic_width(&self, height: i32) -> i32 { unsafe { sys::kiln_measurable_min_intrinsic_width(self.0, height) } }
    pub fn max_intrinsic_width(&self, height: i32) -> i32 { unsafe { sys::kiln_measurable_max_intrinsic_width(self.0, height) } }
    pub fn min_intrinsic_height(&self, width: i32) -> i32 { unsafe { sys::kiln_measurable_min_intrinsic_height(self.0, width) } }
    pub fn max_intrinsic_height(&self, width: i32) -> i32 { unsafe { sys::kiln_measurable_max_intrinsic_height(self.0, width) } }
}
impl Placeable {
    /// Where `line` is in it, px; `i32::MIN` when it has none.
    pub fn line(&self, line: AlignmentLine) -> i32 { unsafe { sys::kiln_placeable_line(self.0, line.0) } }
    pub fn width(&self) -> i32 { unsafe { sys::kiln_placeable_width(self.0) } }
    pub fn height(&self) -> i32 { unsafe { sys::kiln_placeable_height(self.0) } }
}
impl Placement {
    pub fn place(&self, p: Placeable, x: i32, y: i32) { unsafe { sys::kiln_place(self.0, p.0, x, y) } }
    pub fn place_relative(&self, p: Placeable, x: i32, y: i32) { unsafe { sys::kiln_place_relative(self.0, p.0, x, y) } }
    /// Over those with a lower `z`, whatever their order.
    pub fn place_at(&self, p: Placeable, x: i32, y: i32, z: impl elements::Num) { unsafe { sys::kiln_place_at(self.0, p.0, x, y, z.num()) } }
    /// What `place` places is scrolled there: elements that animate their place do not follow it.
    pub fn scrolled(&self, place: impl FnMut() + 'static) { unsafe { sys::kiln_placement_scrolled(self.0, place.into_callback()) } }
    /// The layout that is placing; `None` when it is not known yet. Reading it places again when it moves.
    pub fn coordinates(&self) -> Option<LayoutCoordinates> {
        let c = unsafe { sys::kiln_placement_coordinates(self.0) };
        (!c.is_null()).then_some(LayoutCoordinates(c))
    }
    /// Where `ruler` is in this layout, px, or `fallback` when no layout around it has it.
    pub fn ruler(&self, ruler: Ruler, fallback: impl elements::Num) -> f32 { unsafe { sys::kiln_placement_ruler(self.0, ruler.0, fallback.num()) } }
}
/// Opens it and gives a file descriptor that is yours to close, or `None`. `mode`: "r", "w", "rw".
pub fn content_open_fd(uri: &str, mode: &str) -> Option<i32> {
    let (u, m) = (CStrBuf::new(uri), CStrBuf::new(mode));
    let fd = unsafe { sys::kiln_content_open_fd(u.ptr(), m.ptr()) };
    (fd >= 0).then_some(fd)
}
/// Bytes; `None` when its owner does not say.
pub fn content_size(uri: &str) -> Option<i64> {
    let u = CStrBuf::new(uri);
    let n = unsafe { sys::kiln_content_size(u.ptr()) };
    (n >= 0).then_some(n)
}
/// Its MIME type.
pub fn content_type(uri: &str) -> Option<String> { let u = CStrBuf::new(uri); from_c_opt(unsafe { sys::kiln_content_type(u.ptr()) }) }
/// Keeps the access a picker gave, through restarts (`takePersistableUriPermission`).
pub fn content_take_persistable(uri: &str, read: bool, write: bool) -> bool {
    let u = CStrBuf::new(uri);
    unsafe { sys::kiln_content_take_persistable(u.ptr(), read, write) }
}
pub fn content_release_persistable(uri: &str, read: bool, write: bool) -> bool {
    let u = CStrBuf::new(uri);
    unsafe { sys::kiln_content_release_persistable(u.ptr(), read, write) }
}
/// Content from pickers and shares (content:// URIs; files on the desktop): the bytes.
pub fn read_content(uri: &str) -> Option<Vec<u8>> {
    let u = CStrBuf::new(uri);
    let mut n: usize = 0;
    let p = unsafe { sys::kiln_content_read(u.ptr(), &mut n) };
    if p.is_null() { return None; }
    let v = unsafe { std::slice::from_raw_parts(p, n) }.to_vec();
    unsafe { sys::kiln_content_free(p) };
    Some(v)
}
/// Writes the bytes ("wt" replaces, "wa" appends).
pub fn write_content(uri: &str, bytes: &[u8], mode: &str) -> bool {
    let u = CStrBuf::new(uri);
    let m = CStrBuf::new(mode);
    unsafe { sys::kiln_content_write(u.ptr(), bytes.as_ptr(), bytes.len(), m.ptr()) }
}
/// OpenableColumns' display name.
pub fn content_display_name(uri: &str) -> Option<String> {
    let u = CStrBuf::new(uri);
    opt_c(unsafe { sys::kiln_content_display_name(u.ptr()) })
}

/// The app's private files directory (Context.getFilesDir).
pub fn files_dir() -> String { crate::from_c(unsafe { sys::kiln_files_dir() }) }
/// The app's cache directory (Context.getCacheDir).
pub fn cache_dir() -> String { crate::from_c(unsafe { sys::kiln_cache_dir() }) }
/// Files left out of backups (Context.getNoBackupFilesDir).
pub fn no_backup_files_dir() -> String { crate::from_c(unsafe { sys::kiln_no_backup_files_dir() }) }
/// Where a database file goes (Context.getDatabasePath).
pub fn database_path(name: &str) -> String { let n = CStrBuf::new(name); crate::from_c(unsafe { sys::kiln_database_path(n.ptr()) }) }

/// ContextCompat.checkSelfPermission.
pub fn permission_is_granted(permission: &str) -> bool {
    let p = CStrBuf::new(permission);
    unsafe { sys::kiln_permission_is_granted(p.ptr()) }
}

/// The app's own language: comma-separated BCP 47 tags ("de-DE"), or "" for the system's.
pub fn application_set_locales(tags: &str) { let t = CStrBuf::new(tags); unsafe { sys::kiln_application_set_locales(t.ptr()) } }
/// The app's own languages as set, comma-separated; "" when it follows the system.
pub fn application_locales() -> String {
    let p = unsafe { sys::kiln_application_locales() };
    if p.is_null() { String::new() } else { from_c(p) }
}
/// The app's own light / dark choice (AppCompatDelegate.setDefaultNightMode); not stored, so
/// set it as the app starts.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum NightMode { FollowSystem, AutoTime, No, Yes, AutoBattery }
pub fn application_set_night_mode(mode: NightMode) {
    let m = match mode {
        NightMode::FollowSystem => sys::kiln_night_mode::KILN_NIGHT_MODE_FOLLOW_SYSTEM,
        NightMode::AutoTime => sys::kiln_night_mode::KILN_NIGHT_MODE_AUTO_TIME,
        NightMode::No => sys::kiln_night_mode::KILN_NIGHT_MODE_NO,
        NightMode::Yes => sys::kiln_night_mode::KILN_NIGHT_MODE_YES,
        NightMode::AutoBattery => sys::kiln_night_mode::KILN_NIGHT_MODE_AUTO_BATTERY,
    };
    unsafe { sys::kiln_application_set_night_mode(m) }
}
pub fn application_night_mode() -> NightMode {
    match unsafe { sys::kiln_application_night_mode() } {
        sys::kiln_night_mode::KILN_NIGHT_MODE_AUTO_TIME => NightMode::AutoTime,
        sys::kiln_night_mode::KILN_NIGHT_MODE_NO => NightMode::No,
        sys::kiln_night_mode::KILN_NIGHT_MODE_YES => NightMode::Yes,
        sys::kiln_night_mode::KILN_NIGHT_MODE_AUTO_BATTERY => NightMode::AutoBattery,
        _ => NightMode::FollowSystem,
    }
}
/// A content:// URI for a file in the app's folders, to share; None outside them.
pub fn file_uri(path: &str, display_name: Option<&str>) -> Option<String> {
    let p = CStrBuf::new(path);
    let n = display_name.map(CStrBuf::new);
    let u = unsafe { sys::kiln_file_uri(p.ptr(), n.as_ref().map_or(std::ptr::null(), |b| b.ptr())) };
    if u.is_null() { None } else { Some(from_c(u)) }
}
/// Opens a link in the browser or the app that handles it.
pub fn uri_open(uri: &str) -> bool { let u = CStrBuf::new(uri); unsafe { sys::kiln_uri_open(u.ptr()) } }
/// Whether to explain a permission before asking again (Activity.shouldShowRequestPermissionRationale).
pub fn permission_should_explain(permission: &str) -> bool {
    let p = CStrBuf::new(permission);
    unsafe { sys::kiln_permission_should_explain(p.ptr()) }
}

/// One of `VibrationEffect`'s effects: 0 click, 1 double click, 2 tick, 5 heavy click.
pub fn vibration_start_predefined(effect: i32) -> bool { unsafe { sys::kiln_vibration_start_predefined(effect) } }
pub fn vibration_cancel() { unsafe { sys::kiln_vibration_cancel() } }
/// Plays a vibration waveform (off/on durations in ms, amplitudes 0-255 or empty for the default).
pub fn vibration_start_waveform(timings_ms: &[i64], amplitudes: &[i32], repeat: i32) -> bool {
    unsafe { sys::kiln_vibration_start_waveform(timings_ms.as_ptr(), if amplitudes.is_empty() { std::ptr::null() } else { amplitudes.as_ptr() }, timings_ms.len(), repeat) }
}

/// Runs a function as the app's library loads, before anything else of it: register workers and alarms there, so
/// that a process Android starts only for one of them has it.
///
/// ```no_run
/// kiln::on_load!(|| kiln::work_register("sync", |run| run.finish(kiln::ResultKind::Success)));
/// ```
#[macro_export]
macro_rules! on_load {
    ($run:expr) => {
        const _: () = {
            extern "C" fn load() { ($run)() }
            #[used]
            #[cfg_attr(target_vendor = "apple", unsafe(link_section = "__DATA,__mod_init_func"))]
            #[cfg_attr(not(target_vendor = "apple"), unsafe(link_section = ".init_array"))]
            static LOAD: extern "C" fn() = load;
        };
    };
}

/// Registers an alarm's handler: `f(name, payload, trigger_at_ms)`, run when the alarm goes off.
/// Register it as the library loads ([`on_load!`]), so a process started for the alarm has it.
pub fn alarm_register_handler(name: &str, mut f: impl FnMut(&str, &str, i64) + 'static) {
    let n = CStrBuf::new(name);
    let cb = move |name: *const std::ffi::c_char, payload: *const std::ffi::c_char, at: i64| f(&from_c(name), &from_c(payload), at);
    unsafe { sys::kiln_alarm_register_handler(n.ptr(), IntoCallback::<sys::kiln_fn_alarm>::into_callback(cb)) }
}
/// Sets the alarm `name` (replacing one of that name); false when refused (see kiln_alarm_schedule).
pub fn alarm_schedule(name: &str, trigger_at_ms: i64, kind: impl Into<sys::kiln_alarm_kind>, payload: &str) -> bool {
    let (n, p) = (CStrBuf::new(name), CStrBuf::new(payload));
    let a = sys::kiln_alarm { name: n.ptr(), trigger_at_ms, kind: kind.into(), window_length_ms: 0, payload: p.ptr(), show_uri: std::ptr::null() };
    unsafe { sys::kiln_alarm_schedule(&a) }
}
pub fn alarm_cancel(name: &str) { let n = CStrBuf::new(name); unsafe { sys::kiln_alarm_cancel(n.ptr()) } }
pub fn alarm_is_pending(name: &str) -> bool { let n = CStrBuf::new(name); unsafe { sys::kiln_alarm_is_pending(n.ptr()) } }
pub fn alarm_can_schedule_exact() -> bool { unsafe { sys::kiln_alarm_can_schedule_exact() } }
pub fn alarm_open_exact_settings() { unsafe { sys::kiln_alarm_open_exact_settings() } }

/// Keeps the launch splash screen up while true (after the first frame it would go).
pub fn splash_screen_keep(keep: bool) { unsafe { sys::kiln_splash_screen_keep(keep) } }

/// Log levels (android.util.Log priorities).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum LogLevel { Verbose = 2, Debug = 3, Info = 4, Warn = 5, Error = 6 }
/// Runs `f` once on the main thread, soon and in the order given; from any thread. It is how a camera
/// frame, a sound or work of the app's own sets a state. A remembered state goes away with its
/// content: use one of [`State::for_app`] where `f` may run after that. What `f` takes along goes to
/// the main thread with it, so it must not be shared with this one (an `Arc`, not an `Rc`).
pub fn post(f: impl FnOnce() + 'static) {
    let mut f = Some(f);
    let run = move || if let Some(f) = f.take() { f() };
    unsafe { sys::kiln_post(run.into_callback()) }
}
/// What `read` gives, without the content running again when the states it reads change.
pub fn untracked<R>(read: impl FnOnce() -> R) -> R {
    // kiln calls it before it returns, so it may borrow.
    unsafe extern "C" fn call<F: FnOnce() -> R, R>(user: *mut c_void) {
        let (read, given) = unsafe { &mut *(user as *mut (Option<F>, Option<R>)) };
        guard(|| *given = read.take().map(|read| read()));
    }
    fn caller<F: FnOnce() -> R, R>(_: &(Option<F>, Option<R>)) -> unsafe extern "C" fn(*mut c_void) { call::<F, R> }
    let mut slot = (Some(read), None);
    unsafe { sys::kiln_untracked(sys::kiln_fn { call: Some(caller(&slot)), user: &mut slot as *mut _ as *mut c_void, drop: None }) };
    slot.1.expect("untracked runs its function")
}
/// A task of the app's own, from outside content or to outlive it. Like [`launched_effect`]'s, it goes on
/// for as long as each step asks for a next one, also with no screen up. Gives a number for [`task_stop`].
pub fn task_start(start: impl FnOnce(&Task) + 'static) -> i64 {
    let mut start = Some(start);
    let c = move |t: Task| if let Some(start) = start.take() { start(&t) };
    unsafe { sys::kiln_task_start(c.into_callback()) }
}
/// Ends it, also from one of its steps.
pub fn task_stop(id: i64) { unsafe { sys::kiln_task_stop(id) } }
/// Runs `work` on a background thread, then `done` with what it gave on the main thread, where it may
/// set states. Call it from the main thread. The number is for [`background_stop`].
///
/// ```ignore
/// background_start(move || parse(&long_text), move |notes| shown.set(notes));
/// ```
pub fn background_start<T: Send + 'static>(work: impl FnOnce() -> T + Send + 'static, done: impl FnOnce(T) + 'static) -> i64 {
    let made = std::sync::Arc::new(std::sync::Mutex::new(None));
    let result = made.clone();
    let (mut work, mut done) = (Some(work), Some(done));
    let work = move || if let Some(work) = work.take() { *made.lock().unwrap() = Some(work()) };
    let done = move || {
        let value = result.lock().unwrap().take();
        if let (Some(done), Some(value)) = (done.take(), value) { done(value) }
    };
    unsafe { sys::kiln_background_start(work.into_callback(), done.into_callback()) }
}
/// Kiln's requests, pictures and media from the web go through `engine` from now on, as one of another
/// library. It runs on background threads, for several requests at once, and returns when the answer is
/// complete. It makes one exchange: redirects come back as they are, and kiln follows them.
///
/// ```ignore
/// http_set_engine(|x| match my_client::send(&x.method(), &x.url(), &x.body_bytes()) {
///     Ok(answer) => {
///         for (name, value) in &answer.headers { x.add_header(name, value) }
///         x.respond(answer.status);
///         for part in answer.body { if !x.write_body(&part) { break } }
///     }
///     Err(e) => x.fail("Io", e),
/// });
/// ```
pub fn http_set_engine(engine: impl Fn(*mut HttpExchange) + Send + Sync + 'static) {
    unsafe extern "C" fn call<F: Fn(*mut HttpExchange)>(user: *mut std::ffi::c_void, exchange: *mut HttpExchange) {
        __guard(|| unsafe { (*(user as *const F))(exchange) })
    }
    unsafe extern "C" fn drop_it<F>(user: *mut std::ffi::c_void) { drop(unsafe { Box::from_raw(user as *mut F) }) }
    fn set<F: Fn(*mut HttpExchange)>(f: F) {
        unsafe { sys::kiln_http_set_engine(sys::kiln_fn_http_exchange { call: Some(call::<F>), user: Box::into_raw(Box::new(f)) as *mut _, drop: Some(drop_it::<F>) }) }
    }
    set(engine)
}
/// The platform's web engine again.
pub fn http_reset_engine() { unsafe { sys::kiln_http_set_engine(Default::default()) } }
/// `done` does not run any more, as when the content whose states it sets goes.
pub fn background_stop(id: i64) { unsafe { sys::kiln_background_stop(id) } }
/// Writes to logcat on Android, stderr elsewhere. Below Info only for tags enabled with
/// `setprop log.tag.<tag> D`.
pub fn log(level: LogLevel, tag: &str, message: &str) {
    let t = CStrBuf::new(tag);
    let lvl = match level {
        LogLevel::Verbose => sys::kiln_log_level::KILN_LOG_VERBOSE,
        LogLevel::Debug => sys::kiln_log_level::KILN_LOG_DEBUG,
        LogLevel::Info => sys::kiln_log_level::KILN_LOG_INFO,
        LogLevel::Warn => sys::kiln_log_level::KILN_LOG_WARN,
        LogLevel::Error => sys::kiln_log_level::KILN_LOG_ERROR,
    };
    if unsafe { sys::kiln_log_is_enabled(lvl.clone(), t.ptr()) } {
        let m = CStrBuf::new(message);
        unsafe { sys::kiln_log(lvl, t.ptr(), m.ptr()) }
    }
}
/// `log` with a format string: `kiln::log!(Info, "Notes", "loaded {} notes", n)`.
#[macro_export]
macro_rules! log {
    ($level:ident, $tag:expr, $($arg:tt)*) => { $crate::log($crate::LogLevel::$level, $tag, &format!($($arg)*)) };
}

/// A system trace section (Perfetto, systrace) that ends when dropped.
pub struct TraceSection(());
impl TraceSection {
    pub fn new(name: &str) -> Self { let n = CStrBuf::new(name); unsafe { sys::kiln_trace_begin(n.ptr()) }; TraceSection(()) }
}
impl Drop for TraceSection {
    fn drop(&mut self) { unsafe { sys::kiln_trace_end() } }
}
/// A value plotted over time in a system trace.
pub fn trace_counter(name: &str, value: i64) { let n = CStrBuf::new(name); unsafe { sys::kiln_trace_counter(n.ptr(), value) } }
/// Whether a trace is being recorded.
pub fn trace_is_enabled() -> bool { unsafe { sys::kiln_trace_is_enabled() } }
/// A section that may end on another thread; the cookie tells those of one name apart.
pub fn trace_async_begin(name: &str, cookie: i32) { let n = CStrBuf::new(name); unsafe { sys::kiln_trace_async_begin(n.ptr(), cookie) } }
pub fn trace_async_end(name: &str, cookie: i32) { let n = CStrBuf::new(name); unsafe { sys::kiln_trace_async_end(n.ptr(), cookie) } }

/// Activity.setRequestedOrientation (ActivityInfo.SCREEN_ORIENTATION_*).
pub fn window_set_orientation(orientation: i32) { unsafe { sys::kiln_window_set_orientation(orientation) } }

/// An intent (a deep link, a share): only valid inside the call or callback that gave it.
#[derive(Clone, Copy)]
#[repr(transparent)]
pub struct Intent(*const sys::kiln_intent);
fn opt_c(p: *const std::ffi::c_char) -> Option<String> { if p.is_null() { None } else { Some(crate::from_c(p)) } }
impl Intent {
    pub fn action(&self) -> Option<String> { opt_c(unsafe { sys::kiln_intent_action(self.0) }) }
    pub fn data(&self) -> Option<String> { opt_c(unsafe { sys::kiln_intent_data(self.0) }) }
    pub fn mime_type(&self) -> Option<String> { opt_c(unsafe { sys::kiln_intent_mime_type(self.0) }) }
    pub fn flags(&self) -> i32 { unsafe { sys::kiln_intent_flags(self.0) } }
    pub fn extra_text(&self, name: &str) -> Option<String> {
        let n = CStrBuf::new(name);
        opt_c(unsafe { sys::kiln_intent_extra_text(self.0, n.ptr()) })
    }
    /// There is none: an answer without data. Everything it is asked is `None` or empty.
    pub fn is_none(&self) -> bool { self.0.is_null() }
    pub fn raw(&self) -> *const sys::kiln_intent { self.0 }
    pub fn has_extra(&self, name: &str) -> bool { let n = CStrBuf::new(name); unsafe { sys::kiln_intent_has_extra(self.0, n.ptr()) } }
    /// A number, or a flag as 0 or 1.
    pub fn extra_i64(&self, name: &str) -> Option<i64> {
        let n = CStrBuf::new(name);
        let read = |fallback| unsafe { sys::kiln_intent_extra_i64(self.0, n.ptr(), fallback) };
        let value = read(0);
        (value != 0 || read(1) == 0).then_some(value)
    }
    /// A list of strings or URIs.
    pub fn extra_texts(&self, name: &str) -> Vec<String> {
        let n = CStrBuf::new(name);
        let mut all = vec![std::ptr::null(); unsafe { sys::kiln_intent_extra_texts(self.0, n.ptr(), std::ptr::null_mut(), 0) }];
        unsafe { sys::kiln_intent_extra_texts(self.0, n.ptr(), all.as_mut_ptr(), all.len()) };
        all.into_iter().filter_map(opt_c).collect()
    }
    pub fn clip_uris(&self) -> Vec<String> {
        (0..unsafe { sys::kiln_intent_clip_uri_count(self.0) }).filter_map(|i| opt_c(unsafe { sys::kiln_intent_clip_uri_at(self.0, i) })).collect()
    }
}
/// The activity's launch intent, read now (None off Android).
pub fn with_activity_intent<R>(f: impl FnOnce(&Intent) -> R) -> Option<R> {
    let p = unsafe { sys::kiln_activity_intent() };
    if p.is_null() { None } else { Some(f(&Intent(p))) }
}
/// OnNewIntent: `f` gets each intent the activity receives while this is composed.
#[track_caller]
pub fn on_new_intent(mut f: impl FnMut(&Intent) + 'static) {
    let c = move |i: *const sys::kiln_intent| f(&Intent(i));
    unsafe { sys::kiln_on_new_intent(here(), c.into_callback()) }
}

/// A format argument for resource strings.
pub enum FormatArg<'a> { Str(&'a str), Int(i64), Double(f64) }
impl<'a> From<&'a str> for FormatArg<'a> { fn from(v: &'a str) -> Self { FormatArg::Str(v) } }
impl<'a> From<&'a String> for FormatArg<'a> { fn from(v: &'a String) -> Self { FormatArg::Str(v) } }
impl From<i32> for FormatArg<'_> { fn from(v: i32) -> Self { FormatArg::Int(v as i64) } }
impl From<i64> for FormatArg<'_> { fn from(v: i64) -> Self { FormatArg::Int(v) } }
impl From<f64> for FormatArg<'_> { fn from(v: f64) -> Self { FormatArg::Double(v) } }
/// String.format in the user's language: `text_format("%s has %,d notes", &["Ada".into(), 1234.into()])`.
pub fn text_format(pattern: &str, args: &[FormatArg]) -> String { format_text_in("", pattern, args) }
/// String.format in the language of a tag.
pub fn format_text_in(language: &str, pattern: &str, args: &[FormatArg]) -> String {
    let (l, p) = (CStrBuf::new(language), CStrBuf::new(pattern));
    with_format_args(args, |a, len| crate::from_c(unsafe { sys::kiln_text_format(p.ptr(), a, len, l.ptr()) }))
}
fn with_format_args<R>(args: &[FormatArg], f: impl FnOnce(*const sys::kiln_format_arg, usize) -> R) -> R {
    let strings: Vec<CStrBuf> = args.iter().map(|a| match a { FormatArg::Str(s) => CStrBuf::new(s), _ => CStrBuf::new("") }).collect();
    let c: Vec<sys::kiln_format_arg> = args.iter().zip(&strings).map(|(a, s)| match a {
        FormatArg::Str(_) => sys::kiln_format_arg { kind: sys::kiln_format_arg_kind::KILN_FORMAT_TEXT, s: s.ptr(), i: 0, d: 0.0 },
        FormatArg::Int(i) => sys::kiln_format_arg { kind: sys::kiln_format_arg_kind::KILN_FORMAT_INT, s: std::ptr::null(), i: *i, d: 0.0 },
        FormatArg::Double(d) => sys::kiln_format_arg { kind: sys::kiln_format_arg_kind::KILN_FORMAT_F64, s: std::ptr::null(), i: 0, d: *d },
    }).collect();
    f(c.as_ptr(), c.len())
}
/// stringResource(name, args): the app's res/ string, formatted (kiln_res_c.h names them).
pub fn string_resource(name: &str, args: &[FormatArg]) -> Option<String> {
    let n = CStrBuf::new(name);
    with_format_args(args, |a, len| {
        let p = unsafe { sys::kiln_string_resource(n.ptr(), a, len) };
        if p.is_null() { None } else { Some(crate::from_c(p)) }
    })
}
/// pluralStringResource(name, quantity, args).
pub fn plural_string_resource(name: &str, quantity: i32, args: &[FormatArg]) -> Option<String> {
    let n = CStrBuf::new(name);
    with_format_args(args, |a, len| {
        let p = unsafe { sys::kiln_plural_string_resource(n.ptr(), quantity, a, len) };
        if p.is_null() { None } else { Some(crate::from_c(p)) }
    })
}
pub fn color_resource(name: &str) -> Option<sys::kiln_color> {
    let n = CStrBuf::new(name);
    let mut c: sys::kiln_color = 0;
    if unsafe { sys::kiln_color_resource(n.ptr(), &mut c) } { Some(c) } else { None }
}
pub fn dimension_resource(name: &str) -> Option<f32> {
    let n = CStrBuf::new(name);
    let mut d = 0.0f32;
    if unsafe { sys::kiln_dimension_resource(n.ptr(), &mut d) } { Some(d) } else { None }
}

/// A draw scope (px, +y down); only valid inside the draw callback.
#[derive(Clone, Copy)]
#[repr(transparent)]
pub struct Draw(*mut sys::kiln_draw);
fn style_ptr(style: Option<&sys::kiln_draw_style>) -> *const sys::kiln_draw_style { style.map_or(std::ptr::null(), |s| s as *const _) }
/// A stroke of `width` px (butt caps, miter joins); `None` as a style fills.
pub fn stroke(width: f32) -> sys::kiln_draw_style {
    sys::kiln_draw_style { width, miter: 4.0, cap: sys::kiln_stroke_cap::KILN_STROKE_CAP_BUTT, join: sys::kiln_stroke_join::KILN_STROKE_JOIN_MITER }
}
fn off(x: f32, y: f32) -> sys::kiln_offset { sys::kiln_offset { x, y } }
fn sz(w: f32, h: f32) -> sys::kiln_size { sys::kiln_size { width: w, height: h } }
impl Draw {
    pub fn size(self) -> (f32, f32) { let s = unsafe { sys::kiln_draw_size(self.0) }; (s.width, s.height) }
    pub fn density(self) -> f32 { unsafe { sys::kiln_draw_density(self.0) } }
    pub fn is_rtl(self) -> bool { unsafe { sys::kiln_draw_is_rtl(self.0) } }
    pub fn draw_rect(self, color: sys::kiln_color, x: f32, y: f32, w: f32, h: f32, style: Option<&sys::kiln_draw_style>) {
        unsafe { sys::kiln_draw_rect(self.0, color, off(x, y), sz(w, h), style_ptr(style)) }
    }
    pub fn draw_round_rect(self, color: sys::kiln_color, x: f32, y: f32, w: f32, h: f32, radius: f32, style: Option<&sys::kiln_draw_style>) {
        unsafe { sys::kiln_draw_round_rect(self.0, color, off(x, y), sz(w, h), radius, style_ptr(style)) }
    }
    pub fn draw_circle(self, color: sys::kiln_color, cx: f32, cy: f32, radius: f32, style: Option<&sys::kiln_draw_style>) {
        unsafe { sys::kiln_draw_circle(self.0, color, off(cx, cy), radius, style_ptr(style)) }
    }
    pub fn draw_oval(self, color: sys::kiln_color, x: f32, y: f32, w: f32, h: f32, style: Option<&sys::kiln_draw_style>) {
        unsafe { sys::kiln_draw_oval(self.0, color, off(x, y), sz(w, h), style_ptr(style)) }
    }
    pub fn draw_arc(self, color: sys::kiln_color, start: f32, sweep: f32, use_center: bool, x: f32, y: f32, w: f32, h: f32,
                    style: Option<&sys::kiln_draw_style>) {
        unsafe { sys::kiln_draw_arc(self.0, color, start, sweep, use_center, off(x, y), sz(w, h), style_ptr(style)) }
    }
    pub fn draw_line(self, color: sys::kiln_color, x0: f32, y0: f32, x1: f32, y1: f32, width: f32) {
        unsafe { sys::kiln_draw_line(self.0, color, off(x0, y0), off(x1, y1), width, sys::kiln_stroke_cap::KILN_STROKE_CAP_BUTT) }
    }
    pub fn draw_path(self, path: &Path, color: sys::kiln_color, style: Option<&sys::kiln_draw_style>) {
        unsafe { sys::kiln_draw_path(self.0, path.0, color, style_ptr(style)) }
    }
    /// A picture with its top left corner there, in its own size.
    pub fn draw_image(self, image: &ImageBitmap, x: f32, y: f32, alpha: f32) {
        unsafe { sys::kiln_draw_image(self.0, image.0, off(x, y), alpha) }
    }
    pub fn save(self) { unsafe { sys::kiln_draw_save(self.0) } }
    pub fn restore(self) { unsafe { sys::kiln_draw_restore(self.0) } }
    pub fn translate(self, dx: f32, dy: f32) { unsafe { sys::kiln_draw_translate(self.0, dx, dy) } }
    pub fn rotate(self, degrees: f32, px: f32, py: f32) { unsafe { sys::kiln_draw_rotate(self.0, degrees, off(px, py)) } }
    pub fn scale(self, sx: f32, sy: f32, px: f32, py: f32) { unsafe { sys::kiln_draw_scale(self.0, sx, sy, off(px, py)) } }
    pub fn clip_rect(self, left: f32, top: f32, right: f32, bottom: f32, radius: f32) {
        unsafe { sys::kiln_draw_clip_rect(self.0, sys::kiln_rect { left, top, right, bottom }, radius) }
    }
    pub fn clip_path(self, path: &Path) { unsafe { sys::kiln_draw_clip_path(self.0, path.0) } }
    pub fn multiply_alpha(self, alpha: f32) { unsafe { sys::kiln_draw_multiply_alpha(self.0, alpha) } }
    /// In `draw_with_content`: draws what the modifier wraps.
    pub fn draw_content(self) { unsafe { sys::kiln_draw_content(self.0) } }
}

/// A path (freed on drop).
pub struct Path(*mut sys::kiln_path);
impl Path {
    /// Part of an oval: degrees, clockwise from the right. `move_there` starts a new part of the
    /// path; without it a line leads there.
    pub fn arc_to(&mut self, left: f32, top: f32, right: f32, bottom: f32, start: f32, sweep: f32, move_there: bool) -> &mut Self {
        unsafe { sys::kiln_path_arc_to(self.0, sys::kiln_rect { left, top, right, bottom }, start, sweep, move_there) }; self
    }
    pub fn add_round_rect(&mut self, left: f32, top: f32, right: f32, bottom: f32, radius: f32) -> &mut Self {
        unsafe { sys::kiln_path_add_round_rect(self.0, sys::kiln_rect { left, top, right, bottom }, radius) }; self
    }
    /// Empty again.
    pub fn reset(&mut self) -> &mut Self { unsafe { sys::kiln_path_reset(self.0) }; self }
    pub fn new() -> Self { Path(unsafe { sys::kiln_path_new() }) }
    pub fn move_to(&mut self, x: f32, y: f32) -> &mut Self { unsafe { sys::kiln_path_move_to(self.0, x, y) }; self }
    pub fn line_to(&mut self, x: f32, y: f32) -> &mut Self { unsafe { sys::kiln_path_line_to(self.0, x, y) }; self }
    pub fn quadratic_to(&mut self, x1: f32, y1: f32, x2: f32, y2: f32) -> &mut Self { unsafe { sys::kiln_path_quadratic_to(self.0, x1, y1, x2, y2) }; self }
    pub fn cubic_to(&mut self, x1: f32, y1: f32, x2: f32, y2: f32, x3: f32, y3: f32) -> &mut Self {
        unsafe { sys::kiln_path_cubic_to(self.0, x1, y1, x2, y2, x3, y3) }; self
    }
    pub fn add_rect(&mut self, left: f32, top: f32, right: f32, bottom: f32) -> &mut Self {
        unsafe { sys::kiln_path_add_rect(self.0, sys::kiln_rect { left, top, right, bottom }) }; self
    }
    pub fn add_oval(&mut self, left: f32, top: f32, right: f32, bottom: f32) -> &mut Self {
        unsafe { sys::kiln_path_add_oval(self.0, sys::kiln_rect { left, top, right, bottom }) }; self
    }
    pub fn close(&mut self) -> &mut Self { unsafe { sys::kiln_path_close(self.0) }; self }
    /// The `d` of an SVG path: `"M10 10h80v80z"`.
    pub fn from_svg(data: &str) -> Self { let d = CStrBuf::new(data); Path(unsafe { sys::kiln_path_new_from_svg(d.ptr()) }) }
    /// A radius across and one down for each corner, from the top left one clockwise.
    pub fn add_round_rect_corners(&mut self, rect: sys::kiln_rect, radii: [sys::kiln_offset; 4]) -> &mut Self {
        unsafe { sys::kiln_path_add_round_rect_corners(self.0, rect, radii[0], radii[1], radii[2], radii[3]) }; self
    }
    /// A part of its own, joined to nothing.
    pub fn add_arc(&mut self, oval: sys::kiln_rect, start: f32, sweep: f32) -> &mut Self { unsafe { sys::kiln_path_add_arc(self.0, oval, start, sweep) }; self }
    pub fn add_path(&mut self, other: &Path, dx: f32, dy: f32) -> &mut Self { unsafe { sys::kiln_path_add_path(self.0, other.0, off(dx, dy)) }; self }
    /// `weight` 1: a parabola, less: an ellipse, more: a hyperbola.
    pub fn conic_to(&mut self, x1: f32, y1: f32, x2: f32, y2: f32, weight: f32) -> &mut Self { unsafe { sys::kiln_path_conic_to(self.0, x1, y1, x2, y2, weight) }; self }
    // From where the path is now.
    pub fn relative_move_to(&mut self, dx: f32, dy: f32) -> &mut Self { unsafe { sys::kiln_path_relative_move_to(self.0, dx, dy) }; self }
    pub fn relative_line_to(&mut self, dx: f32, dy: f32) -> &mut Self { unsafe { sys::kiln_path_relative_line_to(self.0, dx, dy) }; self }
    pub fn relative_quadratic_to(&mut self, dx1: f32, dy1: f32, dx2: f32, dy2: f32) -> &mut Self {
        unsafe { sys::kiln_path_relative_quadratic_to(self.0, dx1, dy1, dx2, dy2) }; self
    }
    pub fn relative_cubic_to(&mut self, dx1: f32, dy1: f32, dx2: f32, dy2: f32, dx3: f32, dy3: f32) -> &mut Self {
        unsafe { sys::kiln_path_relative_cubic_to(self.0, dx1, dy1, dx2, dy2, dx3, dy3) }; self
    }
    /// What counts as inside where the path crosses itself: every other part instead of all.
    pub fn even_odd(&mut self, on: bool) -> &mut Self {
        unsafe { sys::kiln_path_set_fill(self.0, if on { sys::kiln_path_fill::KILN_PATH_FILL_EVEN_ODD } else { sys::kiln_path_fill::KILN_PATH_FILL_NON_ZERO }) }; self
    }
    pub fn translate(&mut self, dx: f32, dy: f32) -> &mut Self { unsafe { sys::kiln_path_translate(self.0, dx, dy) }; self }
    /// x' = a x + c y + e, y' = b x + d y + f.
    pub fn transform(&mut self, a: f32, b: f32, c: f32, d: f32, e: f32, f: f32) -> &mut Self { unsafe { sys::kiln_path_transform(self.0, a, b, c, d, e, f) }; self }
    /// The path becomes what the two make together; `false`: it could not be done, and nothing changed.
    pub fn combine(&mut self, other: &Path, operation: PathOperation) -> bool {
        use sys::kiln_path_operation::*;
        let op = match operation {
            PathOperation::Difference => KILN_PATH_OPERATION_DIFFERENCE, PathOperation::Intersect => KILN_PATH_OPERATION_INTERSECT,
            PathOperation::Union => KILN_PATH_OPERATION_UNION, PathOperation::Xor => KILN_PATH_OPERATION_XOR,
            PathOperation::ReverseDifference => KILN_PATH_OPERATION_REVERSE_DIFFERENCE,
        };
        unsafe { sys::kiln_path_combine(self.0, other.0, op) }
    }
    pub fn is_empty(&self) -> bool { unsafe { sys::kiln_path_is_empty(self.0) } }
    pub fn is_convex(&self) -> bool { unsafe { sys::kiln_path_is_convex(self.0) } }
    /// Around all its points, those that only bend it included.
    pub fn bounds(&self) -> sys::kiln_rect { unsafe { sys::kiln_path_bounds(self.0) } }
    /// Places along the path as it is now.
    pub fn measure(&self, force_closed: bool) -> PathMeasure { PathMeasure(unsafe { sys::kiln_path_measure_new(self.0, force_closed) }) }
}
impl Clone for Path { fn clone(&self) -> Self { Path(unsafe { sys::kiln_path_new_copy(self.0) }) } }
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PathOperation { Difference, Intersect, Union, Xor, ReverseDifference }

/// Places along a path, by how far along (px). It measures one part (contour) of the path at a time,
/// the first one at first.
pub struct PathMeasure(*mut sys::kiln_path_measure);
impl PathMeasure {
    /// `false`: that was the last.
    pub fn next_contour(&mut self) -> bool { unsafe { sys::kiln_path_measure_next_contour(self.0) } }
    pub fn length(&self) -> f32 { unsafe { sys::kiln_path_measure_length(self.0) } }
    pub fn is_closed(&self) -> bool { unsafe { sys::kiln_path_measure_is_closed(self.0) } }
    pub fn position(&self, distance: f32) -> sys::kiln_offset { unsafe { sys::kiln_path_measure_position(self.0, distance) } }
    /// The way it goes there, 1 long.
    pub fn tangent(&self, distance: f32) -> sys::kiln_offset { unsafe { sys::kiln_path_measure_tangent(self.0, distance) } }
    /// Adds the part between two distances to another path; `false`: there is none.
    pub fn segment(&self, start: f32, stop: f32, into: &mut Path, start_with_move_to: bool) -> bool {
        unsafe { sys::kiln_path_measure_segment(self.0, start, stop, into.0, start_with_move_to) }
    }
}
impl Drop for PathMeasure { fn drop(&mut self) { unsafe { sys::kiln_path_measure_free(self.0) } } }
impl Default for Path { fn default() -> Self { Path::new() } }
impl Drop for Path { fn drop(&mut self) { unsafe { sys::kiln_path_free(self.0) } } }

/// Where an element sits, in px; only valid inside the callback that gave it.
pub struct LayoutCoordinates(pub *const sys::kiln_layout_coordinates);
impl LayoutCoordinates {
    pub(crate) fn given(p: *const sys::kiln_layout_coordinates) -> Option<Self> { (!p.is_null()).then_some(LayoutCoordinates(p)) }
    pub fn is_attached(&self) -> bool { unsafe { sys::kiln_layout_coordinates_is_attached(self.0) } }
    pub fn size(&self) -> sys::kiln_int_size { unsafe { sys::kiln_layout_coordinates_size(self.0) } }
    pub fn position_in_root(&self) -> sys::kiln_offset { unsafe { sys::kiln_layout_coordinates_position_in_root(self.0) } }
    pub fn bounds_in_root(&self) -> sys::kiln_rect { unsafe { sys::kiln_layout_coordinates_bounds_in_root(self.0) } }
    pub fn position_in_window(&self) -> sys::kiln_offset { unsafe { sys::kiln_layout_coordinates_position_in_window(self.0) } }
    pub fn bounds_in_window(&self) -> sys::kiln_rect { unsafe { sys::kiln_layout_coordinates_bounds_in_window(self.0) } }
    pub fn position_in_parent(&self) -> sys::kiln_offset { unsafe { sys::kiln_layout_coordinates_position_in_parent(self.0) } }
    pub fn bounds_in_parent(&self) -> sys::kiln_rect { unsafe { sys::kiln_layout_coordinates_bounds_in_parent(self.0) } }
    pub fn local_position_of(&self, source: &LayoutCoordinates, relative: sys::kiln_offset) -> sys::kiln_offset {
        unsafe { sys::kiln_layout_coordinates_local_position_of(self.0, source.0, relative) }
    }
    pub fn local_bounding_box_of(&self, source: &LayoutCoordinates) -> sys::kiln_rect {
        unsafe { sys::kiln_layout_coordinates_local_bounding_box_of(self.0, source.0) }
    }
}

/// FocusRequester: `request` moves focus to the focusable after `.focus_requester(r)`.
#[derive(Clone, Copy)]
pub struct FocusRequester(pub *mut sys::kiln_focus_requester);
impl FocusRequester {
    pub fn request(&self) -> bool { unsafe { sys::kiln_focus_requester_request(self.0) } }
}
#[track_caller]
pub fn remember_focus_requester() -> FocusRequester { FocusRequester(unsafe { sys::kiln_remember_focus_requester(here()) }) }
pub fn focus_clear(force: bool) { unsafe { sys::kiln_focus_clear(force) } }

/// MutableTransitionState<Boolean>: a target set by hand, a current state that follows.
#[derive(Clone, Copy)]
pub struct TransitionState(pub *mut sys::kiln_transition_state);
impl TransitionState {
    pub fn value(&self) -> bool { unsafe { sys::kiln_transition_state_value(self.0) } }
    pub fn target(&self) -> bool { unsafe { sys::kiln_transition_state_target(self.0) } }
    pub fn set_target(&self, target: bool) { unsafe { sys::kiln_transition_state_set_target(self.0, target) } }
    pub fn is_idle(&self) -> bool { unsafe { sys::kiln_transition_state_is_idle(self.0) } }
}
#[track_caller]
pub fn remember_transition_state(initial: bool) -> TransitionState { TransitionState(unsafe { sys::kiln_remember_transition_state(here(), initial) }) }
// --- Android --------------------------------------------------------------------------------

/// The library's JNI entry: kiln registers its natives. A Rust cdylib exports only Rust symbols,
/// so the C one is reached through this (it replaces kiln's weak JNI_OnLoad).
#[cfg(target_os = "android")]
#[no_mangle]
pub extern "C" fn JNI_OnLoad(vm: *mut c_void, _reserved: *mut c_void) -> i32 {
    extern "C" {
        fn kiln_jni_onload(vm: *mut c_void) -> i32;
    }
    unsafe { kiln_jni_onload(vm) }
}

// --- Volition ---------------------------------------------------------------------------------

/// Volition (github.com/mKonic/volition): what the app tells `where`, and where `go` can send
/// it. Debug builds answer it; release builds keep the registration and answer nothing.
pub mod volition {
    use super::{sys, IntoCallback};
    use std::ffi::{c_char, CStr, CString};

    /// `where`'s fields.
    pub struct Fields(*mut sys::kiln_volition_fields);
    impl Fields {
        fn c(s: &str) -> CString { CString::new(s.replace('\0', "")).unwrap() }
        pub fn text(&mut self, key: &str, value: &str) {
            let (k, v) = (Self::c(key), Self::c(value));
            unsafe { sys::kiln_volition_field_text(self.0, k.as_ptr(), v.as_ptr()) }
        }
        pub fn f64(&mut self, key: &str, value: f64) {
            let k = Self::c(key);
            unsafe { sys::kiln_volition_field_f64(self.0, k.as_ptr(), value) }
        }
        pub fn bool(&mut self, key: &str, value: bool) {
            let k = Self::c(key);
            unsafe { sys::kiln_volition_field_bool(self.0, k.as_ptr(), value) }
        }
        pub fn texts(&mut self, key: &str, values: &[&str]) {
            let k = Self::c(key);
            let owned: Vec<CString> = values.iter().map(|v| Self::c(v)).collect();
            let ptrs: Vec<*const c_char> = owned.iter().map(|v| v.as_ptr()).collect();
            unsafe { sys::kiln_volition_field_texts(self.0, k.as_ptr(), ptrs.as_ptr(), ptrs.len()) }
        }
    }

    /// What the app answers; any part may be left out.
    #[derive(Default)]
    pub struct Adapter {
        pub state: Option<Box<dyn FnMut(&mut Fields)>>,
        /// One line each: `name` or `name:<argument>`, two spaces, what it does.
        pub destinations: Option<Box<dyn FnMut() -> Vec<String>>>,
        /// `go name[:argument]`: the answer, or `None` when `name` is not a destination here.
        pub go: Option<Box<dyn FnMut(&str, Option<&str>) -> Option<String>>>,
    }

    /// Registered while it lives.
    pub struct Registration(*mut sys::kiln_volition_registration);
    impl Drop for Registration {
        fn drop(&mut self) { unsafe { sys::kiln_volition_unregister(self.0) } }
    }

    pub fn register(adapter: Adapter) -> Registration {
        let mut a = sys::kiln_volition_adapter::default();
        unsafe { sys::kiln_volition_adapter_init(&mut a) };
        if let Some(mut state) = adapter.state {
            a.state = (move |f: *mut sys::kiln_volition_fields| state(&mut Fields(f))).into_callback();
        }
        if let Some(mut lines) = adapter.destinations {
            a.destinations = (move |l: *mut sys::kiln_volition_lines| {
                for line in lines() {
                    let c = Fields::c(&line);
                    unsafe { sys::kiln_volition_line(l, c.as_ptr()) }
                }
            }).into_callback();
        }
        // `answer` is assigned to keep the returned pointer's string alive, not to be read.
        #[allow(unused_assignments)]
        if let Some(mut go) = adapter.go {
            let mut answer = CString::default();   // kiln copies it before the next call
            a.go = (move |n: *const c_char, arg: *const c_char| -> *const c_char {
                let name = unsafe { CStr::from_ptr(n) }.to_string_lossy();
                let argument = if arg.is_null() { None } else { Some(unsafe { CStr::from_ptr(arg) }.to_string_lossy().into_owned()) };
                match go(&name, argument.as_deref()) {
                    Some(r) => { answer = Fields::c(&r); answer.as_ptr() }
                    None => std::ptr::null(),
                }
            }).into_callback();
        }
        Registration(unsafe { sys::kiln_volition_register(&a) })
    }
}
