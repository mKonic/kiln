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
pub mod elements;
pub use elements::*;
/// The rest of the base layer: popups, dialogs, grids, gestures, transitions, brushes (generated from kiln_base.h).
pub mod base_api;
pub use base_api::*;
pub mod icons;
mod handles;
pub use handles::{Kept, sides, spring, tween, tween_with, AnimSpec, AnnotatedString, Easing, Handle, ImageBitmap, ImageVector, Insets, RoundedPolygon, WindowInsets};
mod text;
pub use text::{annotated_text, bool_resource, integer_resource, string_array_resource, AnnotatedText, TextBuilder, TextLayout};
mod scrolling;
pub use scrolling::{horizontal_pager, remember_interaction_source, remember_lazy_grid_state, remember_lazy_grid_state_at, remember_lazy_list_state,
                    remember_lazy_list_state_at, remember_lazy_staggered_grid_state, remember_lazy_staggered_grid_state_at,
                    remember_nested_scroll_interop_connection, remember_pager_state, vertical_pager, HorizontalPager, InteractionSource, LazyGridState,
                    LazyListState, LazyStaggeredGridState, NestedScrollConnection, PagerState, ScrollIndicator, Scrollable, VerticalPager};
mod frame;
pub use frame::{abi_version, App, Frame, Paragraph};
pub mod m3;
pub mod material3;
#[cfg(feature = "glass")]
pub mod glass;
#[cfg(feature = "glass")]
pub mod glass_api;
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
pub mod platform { pub use crate::platform_api::*; }
#[doc(hidden)]
pub mod platform_api;
mod view_model;
pub use view_model::view_model;
// `use kiln::*` brings the settings glass adds.
#[cfg(feature = "glass")]
pub use glass::{Glass as _, Glassy as _};
mod camera_analysis;
pub use camera_analysis::{camera_supports_private_analysis, remember_camera_with_analysis, AnalysisBackpressure,
                         AnalysisCoordinates, AnalysisFormat, AnalysisFrame, AnalysisOptions, AnalysisPlane};
mod camera_extensions;
pub use camera_extensions::{camera_extension_available, estimated_capture_latency, extension_capabilities, raw_capture_capabilities,
                            remember_camera_with_options, CameraOptions, CaptureLatency, ExtensionCapabilities, ExtensionControls,
                            ExtensionState, PictureEvent, PictureEventWithDng, PostviewBitmap, RawCaptureCapabilities,
                            ScreenFlashEvent, ScreenFlashReady};
mod camera_features;
pub use camera_features::{camera_frame_rate_ranges, camera_intrinsic_zoom_ratio, camera_must_play_shutter_sound, camera_supports_night_mode_indicator, camera_supports_zero_shutter_lag,
    camera_supports_stabilization, remember_camera_with_constraints, remember_camera_with_resolutions, remember_camera_with_postview_resolution, remember_camera_with_view_port, remember_configured_camera, remember_video_camera_with_constraints, remember_video_camera_with_view_port,
    set_default_camera_force_repeating_stream, set_default_camera_open_retry_ceiling, CameraFrameRateRange, CameraGroupFeature, CameraRecordingQuality, CameraSessionConstraints, CameraSessionFeatures, CameraResolutionOutput, FlashState, NightModeIndicator,
    StabilizationMode, CameraPresenceChange, CameraPresenceSubscription, listen_for_camera_presence};
mod offline_drm;
pub use offline_drm::{OfflineDrmCall, OfflineDrmError, OfflineDrmLicenses, OfflineDrmStatus};
mod recording;
pub use recording::{MediaStoreValue, RecordingDestination, RecordingOptions};
pub use camera_extensions::{CameraMirrorMode, StillDestination, StillLocation, StillSaveMetadata};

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
                        let (c, kept) = f($($a),*).answer();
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
__kiln_callback!(sys::kiln_fn_http, (r: *const sys::kiln_http_response) -> ());
__kiln_callback!(sys::kiln_fn_sensor, (v: *const f32, n: i32, t: i64) -> ());
__kiln_callback!(sys::kiln_fn_location, (has: bool, lat: f64, lon: f64, acc: f32) -> ());
__kiln_callback!(sys::kiln_fn_glance_content, (w: *const std::ffi::c_char, id: i32, width: f32, height: f32) -> ());
__kiln_callback!(sys::kiln_fn_glance_action, (w: *const std::ffi::c_char, id: i32, params: *const std::ffi::c_char, checked: i32) -> ());
__kiln_callback!(sys::kiln_fn_tts_event, (event: sys::kiln_tts_event, utterance_id: *const std::ffi::c_char, a: i32, b: i32) -> ());
__kiln_callback!(sys::kiln_fn_recognition, (event: sys::kiln_recognition_event, text: *const std::ffi::c_char, value: f32) -> ());
__kiln_callback!(sys::kiln_fn_alarm, (name: *const std::ffi::c_char, payload: *const std::ffi::c_char, trigger_at_ms: i64) -> ());
__kiln_callback!(sys::kiln_fn_worker, (name: *const std::ffi::c_char, input: *const std::ffi::c_char, attempt: i32, done: *mut sys::kiln_work_done) -> ());
__kiln_callback!(sys::kiln_fn_biometric, (ok: bool, code: i32, msg: *const std::ffi::c_char) -> ());
__kiln_callback!(sys::kiln_fn_int, (v: i32) -> ());
__kiln_callback!(sys::kiln_fn_page_size, (available: i32, spacing: i32) -> i32);
// Texts come as `&str`.
impl<F: FnMut(&str) -> R + 'static, R: elements::Shown> IntoCallback<sys::kiln_fn_str> for F {
    fn into_callback(self) -> sys::kiln_fn_str {
        unsafe extern "C" fn call<F: FnMut(&str) -> R, R>(u: *mut std::ffi::c_void, s: *const std::ffi::c_char) {
            __guard(|| {
                let s = if s.is_null() { Default::default() } else { unsafe { CStr::from_ptr(s) }.to_string_lossy() };
                drop(unsafe { (*(u as *mut F))(&s) })
            })
        }
        unsafe extern "C" fn drop_it<F>(u: *mut std::ffi::c_void) { drop(unsafe { Box::from_raw(u as *mut F) }) }
        let mut c = sys::kiln_fn_str::default();
        c.call = Some(call::<F, R>);
        c.user = Box::into_raw(Box::new(self)) as *mut std::ffi::c_void;
        c.drop = Some(drop_it::<F>);
        c
    }
}
__kiln_callback!(@release sys::kiln_fn_str);
__kiln_callback!(sys::kiln_fn_camera_analyzer, (frame: *const sys::kiln_camera_analysis_frame) -> ());
__kiln_callback!(sys::kiln_fn_camera_analyzer_with_metadata, (frame: *const sys::kiln_camera_analysis_frame, flash: i32) -> ());
__kiln_callback!(sys::kiln_fn_camera_done, (error: *const ::std::ffi::c_char) -> ());
__kiln_callback!(sys::kiln_fn_picture, (error: i32, text: *const ::std::ffi::c_char) -> ());
__kiln_callback!(sys::kiln_fn_camera_still_write, (bytes: *const u8, size: usize) -> bool);
__kiln_callback!(sys::kiln_fn_camera_presence_change, (change: *const sys::kiln_camera_presence_change) -> ());
__kiln_callback!(sys::kiln_fn_camera_capabilities, (caps: *const sys::kiln_camera_extension_capabilities) -> ());
__kiln_callback!(sys::kiln_fn_camera_raw_capabilities, (caps: *const sys::kiln_camera_raw_capabilities) -> ());
__kiln_callback!(sys::kiln_fn_camera_selected_features, (features: *const sys::kiln_camera_group_feature, count: usize) -> ());
__kiln_callback!(sys::kiln_fn_camera_picture_event, (event: *const sys::kiln_camera_picture_event) -> ());
__kiln_callback!(sys::kiln_fn_camera_picture_event_with_dng, (event: *const sys::kiln_camera_picture_event_with_dng) -> ());
__kiln_callback!(sys::kiln_fn_camera_picture_event_with_metadata, (event: *const sys::kiln_camera_picture_event_with_dng, flash: i32) -> ());
__kiln_callback!(sys::kiln_fn_camera_picture_event_with_crop, (event: *const sys::kiln_camera_picture_event_with_dng, flash: i32, crop: sys::kiln_camera_crop_rect) -> ());
__kiln_callback!(sys::kiln_fn_camera_picture_event_with_crops, (event: *const sys::kiln_camera_picture_event_with_dng, flash: i32, crop: sys::kiln_camera_picture_crops) -> ());
__kiln_callback!(sys::kiln_fn_camera_screen_flash, (event: i32, expiration_ms: i64, ready_token: u64) -> ());
__kiln_callback!(sys::kiln_fn_record_event, (event: *const sys::kiln_record_event) -> ());
__kiln_callback!(sys::kiln_fn_rating, (kind: i32, rated: bool, liked: bool, max_stars: i32, value: f32) -> ());
__kiln_callback!(sys::kiln_fn_media_request, (media_id: *const ::std::ffi::c_char, uri: *const ::std::ffi::c_char, query: *const ::std::ffi::c_char) -> *const ::std::ffi::c_char);
__kiln_callback!(sys::kiln_fn_float, (v: f32) -> ());
__kiln_callback!(sys::kiln_fn_text_layout, (l: *const sys::kiln_text_layout_result) -> ());
__kiln_callback!(sys::kiln_fn_lazy, (s: *mut sys::kiln_lazy_scope) -> ());
__kiln_callback!(sys::kiln_fn_item_key, (i: i32) -> sys::kiln_key);
__kiln_callback!(sys::kiln_fn_layout_coordinates, (c: *const sys::kiln_layout_coordinates) -> ());
__kiln_callback!(sys::kiln_fn_size, (s: sys::kiln_int_size) -> ());
__kiln_callback!(sys::kiln_fn_draw, (d: crate::DrawScope) -> ());
__kiln_callback!(sys::kiln_fn_place, (s: *mut sys::kiln_placement_scope) -> ());
__kiln_callback!(sys::kiln_fn_measure, (s: *mut sys::kiln_measure_scope, m: *const *mut sys::kiln_measurable, n: usize, c: sys::kiln_int_constraints) -> *mut sys::kiln_measure_result);
__kiln_callback!(sys::kiln_fn_layout_modifier, (s: *mut sys::kiln_measure_scope, m: *mut sys::kiln_measurable, c: sys::kiln_int_constraints) -> *mut sys::kiln_measure_result);
__kiln_callback!(sys::kiln_fn_intent, (i: *const sys::kiln_intent) -> ());
__kiln_callback!(sys::kiln_fn_lazy_grid, (s: *mut sys::kiln_lazy_grid_scope) -> ());
__kiln_callback!(sys::kiln_fn_lazy_staggered_grid, (s: *mut sys::kiln_lazy_staggered_grid_scope) -> ());
__kiln_callback!(sys::kiln_fn_item_full_line, (i: i32) -> bool);
__kiln_callback!(sys::kiln_fn_grid_span, (i: i32, max_current_line_span: i32, max_line_span: i32) -> i32);
__kiln_callback!(sys::kiln_fn_count, () -> i32);
__kiln_callback!(sys::kiln_fn_effect, () -> sys::kiln_fn);
__kiln_callback!(sys::kiln_fn_volition_state, (f: *mut sys::kiln_volition_fields) -> ());
__kiln_callback!(sys::kiln_fn_volition_lines, (l: *mut sys::kiln_volition_lines) -> ());
__kiln_callback!(sys::kiln_fn_volition_go, (n: *const ::std::ffi::c_char, a: *const ::std::ffi::c_char) -> *const ::std::ffi::c_char);
__kiln_callback!(sys::kiln_fn_task, (t: *mut sys::kiln_task) -> ());
__kiln_callback!(sys::kiln_fn_task_frame, (t: *mut sys::kiln_task, time: i64) -> ());
__kiln_callback!(sys::kiln_fn_constraints, (c: *const sys::kiln_constraints) -> ());
__kiln_callback!(sys::kiln_fn_view_factory, (env: *mut ::std::ffi::c_void, context: *mut ::std::ffi::c_void) -> *mut ::std::ffi::c_void);
__kiln_callback!(sys::kiln_fn_view, (env: *mut ::std::ffi::c_void, view: *mut ::std::ffi::c_void) -> ());

/// No callback.
pub fn none<C: Default>() -> C { C::default() }

// --- Values ---------------------------------------------------------------------------------

/// A colour from 0xAARRGGBB.
pub const fn argb(v: u32) -> sys::kiln_color { 0x1_0000_0000 | v as u64 }
pub const UNSPECIFIED: sys::kiln_color = 0;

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
pub fn key_int(v: i64) -> sys::kiln_key { sys::kiln_key { value: (v as u64).wrapping_mul(0x9E3779B97F4A7C15).wrapping_add(1), explicit_key: true } }
pub fn key_str(s: &str) -> sys::kiln_key { sys::kiln_key { value: fnv(s) | 1, explicit_key: true } }

/// The number a [`key_int`] key was made of.
pub fn key_to_int(k: sys::kiln_key) -> i64 { k.value.wrapping_sub(1).wrapping_mul(0xF1DE83E19937733D) as i64 }

/// What says which content is meant: a number, a string, or a key.
pub trait ToKey { fn to_key(self) -> sys::kiln_key; }
impl ToKey for sys::kiln_key { fn to_key(self) -> sys::kiln_key { self } }
impl ToKey for i64 { fn to_key(self) -> sys::kiln_key { key_int(self) } }
impl ToKey for i32 { fn to_key(self) -> sys::kiln_key { key_int(self as i64) } }
impl ToKey for usize { fn to_key(self) -> sys::kiln_key { key_int(self as i64) } }
impl ToKey for bool { fn to_key(self) -> sys::kiln_key { key_int(self as i64) } }
impl ToKey for &str { fn to_key(self) -> sys::kiln_key { key_str(self) } }

/// `key(k) { content }`: content with its own identity (items in a loop).
pub fn key(k: sys::kiln_key, content: impl IntoCallback<sys::kiln_fn>) {
    unsafe { sys::kiln_group(k, content.into_callback()) }
}

// --- App ------------------------------------------------------------------------------------

/// The app's content (call from `kiln_main`).
pub fn set_content(app: *mut sys::kiln_app, content: impl IntoCallback<sys::kiln_fn>) {
    unsafe { sys::kiln_app_set_content(app, content.into_callback()) }
}

// --- Modifiers ------------------------------------------------------------------------------

/// Settings kept apart from an element, to give to one with [`Chain::modifier`]. Valid inside the
/// content call that made them.
#[derive(Clone, Copy)]
pub struct Modifier(*mut sys::kiln_modifier);

impl Default for Modifier { fn default() -> Self { Modifier::new() } }

impl Modifier {
    pub fn new() -> Self { Modifier(std::ptr::null_mut()) }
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

// --- Refcounted handles ---------------------------------------------------------------------

/// A shape (refcounted).
pub struct Shape(*mut sys::kiln_shape);
impl Shape {
    pub fn rectangle() -> Self { Shape(unsafe { sys::kiln_shape_rectangle() }) }
    pub fn circle() -> Self { Shape(unsafe { sys::kiln_shape_circle() }) }
    pub fn rounded(dp: f32) -> Self { Shape(unsafe { sys::kiln_shape_rounded(dp) }) }
    pub fn rounded_percent(p: f32) -> Self { Shape(unsafe { sys::kiln_shape_rounded_percent(p) }) }
    pub fn cut(dp: f32) -> Self { Shape(unsafe { sys::kiln_shape_cut(dp) }) }
    /// The corners from the top start clockwise, dp.
    pub fn rounded_corners(top_start: impl Num, top_end: impl Num, bottom_end: impl Num, bottom_start: impl Num) -> Self {
        Shape(unsafe { sys::kiln_shape_rounded_corners(top_start.num(), top_end.num(), bottom_end.num(), bottom_start.num()) })
    }
    pub fn cut_corners(top_start: impl Num, top_end: impl Num, bottom_end: impl Num, bottom_start: impl Num) -> Self {
        Shape(unsafe { sys::kiln_shape_cut_corners(top_start.num(), top_end.num(), bottom_end.num(), bottom_start.num()) })
    }
    /// The corners from the top left clockwise, dp: the same whichever way the text runs.
    pub fn rounded_absolute(top_left: impl Num, top_right: impl Num, bottom_right: impl Num, bottom_left: impl Num) -> Self {
        Shape(unsafe { sys::kiln_shape_rounded_absolute(top_left.num(), top_right.num(), bottom_right.num(), bottom_left.num()) })
    }
    pub fn cut_absolute(top_left: impl Num, top_right: impl Num, bottom_right: impl Num, bottom_left: impl Num) -> Self {
        Shape(unsafe { sys::kiln_shape_cut_absolute(top_left.num(), top_right.num(), bottom_right.num(), bottom_left.num()) })
    }
    pub fn raw(&self) -> *const sys::kiln_shape { self.0 }
}
impl Clone for Shape { fn clone(&self) -> Self { Shape(unsafe { sys::kiln_shape_retain(self.0) }) } }
impl Drop for Shape { fn drop(&mut self) { unsafe { sys::kiln_shape_release(self.0) } } }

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
    fn get(h: *mut Self::Handle) -> i64 { unsafe { sys::kiln_state_i64_get(h) } }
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
    fn get(h: *mut Self::Handle) -> f64 { unsafe { sys::kiln_state_f64_get(h) } }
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
    type Handle = sys::kiln_state_str;
    fn new(v: String) -> *mut Self::Handle { let c = CStrBuf::new(&v); unsafe { sys::kiln_state_str_new(c.ptr()) } }
    unsafe fn free(h: *mut Self::Handle) { unsafe { sys::kiln_state_str_free(h) } }
    fn remember(k: sys::kiln_key, v: String, s: bool) -> *mut Self::Handle {
        let c = CStrBuf::new(&v);
        unsafe { if s { sys::kiln_remember_saveable_str(k, c.ptr()) } else { sys::kiln_remember_state_str(k, c.ptr()) } }
    }
    fn get(h: *mut Self::Handle) -> String { from_c(unsafe { sys::kiln_state_str_get(h) }) }
    fn set(h: *mut Self::Handle, v: String) {
        let c = CStrBuf::new(&v);
        unsafe { sys::kiln_state_str_set(h, c.ptr()) }
    }
}

/// A type of your own that a [`State`] can hold: `impl kiln::Value for Note {}`. Lists, maps and options
/// of such values are values too.
pub trait Value: Clone + PartialEq + 'static {}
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
pub struct Derived<T: 'static>(*mut sys::kiln_derived_number, &'static std::cell::RefCell<(Option<T>, i64)>);
impl<T> Clone for Derived<T> { fn clone(&self) -> Self { *self } }
impl<T> Copy for Derived<T> {}
impl<T: Clone> Derived<T> {
    pub fn get(&self) -> T { self.with(T::clone) }
}
impl<T> Derived<T> {
    pub fn with<R>(&self, read: impl FnOnce(&T) -> R) -> R {
        unsafe { sys::kiln_derived_number_get(self.0) };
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
    Derived(unsafe { sys::kiln_remember_derived_number(key, input.to_key(), count.into_callback()) }, made)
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
    unsafe { sys::kiln_on_number_change(here(), input.to_key(), count.into_callback(), call.into_callback()) }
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
        unsafe { sys::kiln_local_provide(here(), self.raw(), value, content.into_callback()) }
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
pub fn is_system_in_dark_theme() -> bool { unsafe { sys::kiln_is_system_in_dark_theme() } }

/// `DisposableEffect(keys)`: `effect` returns the closure run when the call leaves.
#[track_caller]
pub fn disposable_effect<D: FnMut() + 'static>(keys: &[u64], mut effect: impl FnMut() -> D + 'static) {
    let wrapped = move || -> sys::kiln_fn { effect().into_callback() };
    unsafe { sys::kiln_disposable_effect(here(), keys.as_ptr(), keys.len(), wrapped.into_callback()) }
}

/// A launched effect's handle, valid during the step it is given to.
pub struct Task(*mut sys::kiln_task);
impl Task {
    /// `next` runs after `millis`, unless the effect is cancelled before.
    pub fn delay(&self, millis: i64, mut next: impl FnMut(&Task) + 'static) {
        let c = move |t: *mut sys::kiln_task| next(&Task(t));
        unsafe { sys::kiln_task_delay(self.0, millis, c.into_callback()) }
    }
    /// `next(task, time)` runs before the next frame, with its time in nanoseconds.
    pub fn next_frame(&self, mut next: impl FnMut(&Task, i64) + 'static) {
        let c = move |t: *mut sys::kiln_task, time: i64| next(&Task(t), time);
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
    let c = move |t: *mut sys::kiln_task| start(&Task(t));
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
pub struct MeasureScope(*mut sys::kiln_measure_scope);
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
    pub fn insets(of: sys::kiln_window_insets_type) -> [Ruler; 4] {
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
pub struct PlacementScope(*mut sys::kiln_placement_scope);
impl MeasureScope {
    pub fn density(&self) -> f32 { unsafe { sys::kiln_measure_scope_density(self.0) } }
    pub fn is_rtl(&self) -> bool { unsafe { sys::kiln_measure_scope_is_rtl(self.0) } }
    /// This measure finds out where all will be; the one after it moves there ([`lookahead_layout`]).
    pub fn is_looking_ahead(&self) -> bool { unsafe { sys::kiln_measure_scope_is_looking_ahead(self.0) } }
    /// layout(width, height) { place }.
    pub fn layout(&self, width: i32, height: i32, mut place: impl FnMut(&PlacementScope) + 'static) -> MeasureResult {
        let c = move |s: *mut sys::kiln_placement_scope| place(&PlacementScope(s));
        MeasureResult(unsafe { sys::kiln_measure_scope_layout(self.0, width, height, c.into_callback()) })
    }
}
impl Measurable {
    pub fn measure(&self, c: sys::kiln_int_constraints) -> Placeable { Placeable(unsafe { sys::kiln_measurable_measure(self.0, c) }) }
    pub fn layout_id(&self) -> Option<String> {
        let p = unsafe { sys::kiln_measurable_layout_id(self.0) };
        if p.is_null() { None } else { Some(crate::from_c(p)) }
    }
    /// What the element says with `layout_number`.
    pub fn layout_number(&self, name: &str, fallback: impl elements::Num) -> f32 {
        let n = CStrBuf::new(name);
        unsafe { sys::kiln_measurable_layout_number(self.0, n.ptr(), fallback.num()) }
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
    pub fn line(&self, line: AlignmentLine) -> i32 { unsafe { sys::kiln_placeable_get(self.0, line.0) } }
    pub fn width(&self) -> i32 { unsafe { sys::kiln_placeable_width(self.0) } }
    pub fn height(&self) -> i32 { unsafe { sys::kiln_placeable_height(self.0) } }
}
impl PlacementScope {
    pub fn place(&self, p: Placeable, x: i32, y: i32) { unsafe { sys::kiln_place(self.0, p.0, x, y) } }
    pub fn place_relative(&self, p: Placeable, x: i32, y: i32) { unsafe { sys::kiln_place_relative(self.0, p.0, x, y) } }
    /// Over those with a lower `z`, whatever their order.
    pub fn place_at(&self, p: Placeable, x: i32, y: i32, z: impl elements::Num) { unsafe { sys::kiln_place_at(self.0, p.0, x, y, z.num()) } }
    /// What `place` places is scrolled there: elements that animate their place do not follow it.
    pub fn scrolled(&self, place: impl FnMut() + 'static) { unsafe { sys::kiln_placement_scope_scrolled(self.0, place.into_callback()) } }
    /// The layout that is placing; `None` when it is not known yet. Reading it places again when it moves.
    pub fn coordinates(&self) -> Option<LayoutCoordinates> {
        let c = unsafe { sys::kiln_placement_scope_coordinates(self.0) };
        (!c.is_null()).then_some(LayoutCoordinates(c))
    }
    /// Where `ruler` is in this layout, px, or `fallback` when no layout around it has it.
    pub fn ruler(&self, ruler: Ruler, fallback: impl elements::Num) -> f32 { unsafe { sys::kiln_placement_scope_ruler(self.0, ruler.0, fallback.num()) } }
}
/// Opens it and gives a file descriptor that is yours to close, or `None`. `mode`: "r", "w", "rw".
pub fn open_content(uri: &str, mode: &str) -> Option<i32> {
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
pub fn take_persistable_content(uri: &str, read: bool, write: bool) -> bool {
    let u = CStrBuf::new(uri);
    unsafe { sys::kiln_content_take_persistable(u.ptr(), read, write) }
}
pub fn release_persistable_content(uri: &str, read: bool, write: bool) -> bool {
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

/// A media player remembered at the call (see `kiln_remember_player`).
#[derive(Clone, Copy)]
pub struct Player(*mut sys::kiln_player);
impl Player {
    pub fn set_media_uri(&self, uri: &str) { let u = CStrBuf::new(uri); unsafe { sys::kiln_player_set_media_uri(self.0, u.ptr()) } }
    pub fn play(&self) { unsafe { sys::kiln_player_play(self.0) } }
    pub fn pause(&self) { unsafe { sys::kiln_player_pause(self.0) } }
    pub fn seek_to(&self, ms: i64) { unsafe { sys::kiln_player_seek_to(self.0, ms) } }
    /// The item's default position: a live stream's live edge less its target offset.
    pub fn seek_to_default_position(&self) { unsafe { sys::kiln_player_seek_to_default_position(self.0) } }
    pub fn set_repeat(&self, repeat: bool) { unsafe { sys::kiln_player_set_repeat(self.0, repeat) } }
    pub fn set_volume(&self, volume: f32) { unsafe { sys::kiln_player_set_volume(self.0, volume) } }
    /// Audio focus for `usage` / `content_type` (AudioAttributes.USAGE_* / CONTENT_TYPE_*).
    pub fn set_audio_attributes(&self, usage: i32, content_type: i32, handle_audio_focus: bool) {
        unsafe { sys::kiln_player_set_audio_attributes(self.0, usage, content_type, handle_audio_focus) }
    }
    /// Pauses when headphones are unplugged.
    pub fn set_handle_audio_becoming_noisy(&self, handle: bool) { unsafe { sys::kiln_player_set_handle_audio_becoming_noisy(self.0, handle) } }
    /// The state; reading it in content recomposes when it changes.
    pub fn state(&self) -> sys::kiln_player_state {
        let mut s = unsafe { std::mem::zeroed() };
        unsafe { sys::kiln_player_get_state(self.0, &mut s) };
        s
    }
    /// Replaces the playlist, including each item's optional DRM configuration.
    pub fn set_media_items(&self, items: &[MediaItem], reset_position: bool) {
        let c = CMediaItems::new(items);
        unsafe { sys::kiln_player_set_media_items_with_drm(self.0, c.items.as_ptr(), c.items.len(), reset_position) }
    }
    /// Adds items at `index` (`None`: the end).
    pub fn add_media_items(&self, index: Option<i32>, items: &[MediaItem]) {
        let c = CMediaItems::new(items);
        unsafe { sys::kiln_player_add_media_items_with_drm(self.0, index.unwrap_or(-1), c.items.as_ptr(), c.items.len()) }
    }
    /// Loads a playlist with optional app-owned offline key-set IDs. Each `Some` must be
    /// nonempty and correspond to an item with DRM configured. Invalid input leaves the playlist alone.
    pub fn set_media_items_with_offline_keys(&self, items: &[MediaItem], key_sets: &[Option<&[u8]>], reset_position: bool) -> bool {
        let Some(c) = CMediaItems::with_offline_keys(items, key_sets) else { return false; };
        unsafe { sys::kiln_player_set_media_items_with_drm(self.0, c.base.items.as_ptr(), c.base.items.len(), reset_position) }
        true
    }
    /// Inserts items with optional app-owned offline key sets; `None` index appends.
    pub fn add_media_items_with_offline_keys(&self, index: Option<i32>, items: &[MediaItem], key_sets: &[Option<&[u8]>]) -> bool {
        let Some(c) = CMediaItems::with_offline_keys(items, key_sets) else { return false; };
        unsafe { sys::kiln_player_add_media_items_with_drm(self.0, index.unwrap_or(-1), c.base.items.as_ptr(), c.base.items.len()) }
        true
    }
    /// One multi-session choice per item. Items opting in must have streaming DRM configured.
    pub fn set_media_items_with_drm_sessions(&self, items: &[MediaItem], multi_session: &[bool], reset_position: bool) -> bool {
        if items.len() != multi_session.len() { return false; }
        let c = CMediaItems::new(items);
        let flags = drm_session_flags(multi_session);
        unsafe { sys::kiln_player_set_media_items_with_drm_flags(self.0, c.items.as_ptr(), c.items.len(), flags.as_ptr(), reset_position) }
    }
    /// Inserts items with per-item multi-session choices. `None` appends to the playlist.
    pub fn add_media_items_with_drm_sessions(&self, index: Option<i32>, items: &[MediaItem], multi_session: &[bool]) -> bool {
        if items.len() != multi_session.len() { return false; }
        let c = CMediaItems::new(items);
        let flags = drm_session_flags(multi_session);
        unsafe { sys::kiln_player_add_media_items_with_drm_flags(self.0, index.unwrap_or(-1), c.items.as_ptr(), c.items.len(), flags.as_ptr()) }
    }
    pub fn move_media_items(&self, from: i32, to: i32, new_index: i32) { unsafe { sys::kiln_player_move_media_items(self.0, from, to, new_index) } }
    pub fn remove_media_items(&self, from: i32, to: i32) { unsafe { sys::kiln_player_remove_media_items(self.0, from, to) } }
    pub fn prepare(&self) { unsafe { sys::kiln_player_prepare(self.0) } }
    pub fn stop(&self) { unsafe { sys::kiln_player_stop(self.0) } }
    pub fn seek_to_media_item(&self, index: i32, ms: i64) { unsafe { sys::kiln_player_seek_to_media_item(self.0, index, ms) } }
    pub fn seek_to_next(&self) { unsafe { sys::kiln_player_seek_to_next(self.0) } }
    pub fn seek_to_previous(&self) { unsafe { sys::kiln_player_seek_to_previous(self.0) } }
    pub fn seek_back(&self) { unsafe { sys::kiln_player_seek_back(self.0) } }
    pub fn seek_forward(&self) { unsafe { sys::kiln_player_seek_forward(self.0) } }
    pub fn set_repeat_mode(&self, mode: sys::kiln_repeat_mode) { unsafe { sys::kiln_player_set_repeat_mode(self.0, mode) } }
    pub fn set_shuffle_mode_enabled(&self, enabled: bool) { unsafe { sys::kiln_player_set_shuffle_mode_enabled(self.0, enabled) } }
    /// Faster or slower (more than 0), keeping the pitch unless `pitch` differs from 1.
    pub fn set_playback_parameters(&self, speed: f32, pitch: f32) { unsafe { sys::kiln_player_set_playback_parameters(self.0, speed, pitch) } }
    /// The current item's tracks and which play.
    pub fn tracks(&self) -> Vec<Track> {
        let n = unsafe { sys::kiln_player_track_count(self.0) };
        (0..n).filter_map(|i| {
            let mut t: sys::kiln_track = unsafe { std::mem::zeroed() };
            if !unsafe { sys::kiln_player_get_track(self.0, i, &mut t) } { return None; }
            Some(Track { group_id: from_c(t.group_id), track_type: t.type_, index: t.index, language: from_c(t.language), label: from_c(t.label),
                         mime_type: from_c(t.mime_type), supported: t.supported, selected: t.selected })
        }).collect()
    }
    pub fn set_preferred_audio_languages(&self, languages: &[&str]) {
        let b: Vec<CStrBuf> = languages.iter().map(|l| CStrBuf::new(l)).collect();
        let p: Vec<*const std::ffi::c_char> = b.iter().map(|x| x.ptr()).collect();
        unsafe { sys::kiln_player_set_preferred_audio_languages(self.0, p.as_ptr(), p.len()) }
    }
    pub fn set_preferred_text_languages(&self, languages: &[&str]) {
        let b: Vec<CStrBuf> = languages.iter().map(|l| CStrBuf::new(l)).collect();
        let p: Vec<*const std::ffi::c_char> = b.iter().map(|x| x.ptr()).collect();
        unsafe { sys::kiln_player_set_preferred_text_languages(self.0, p.as_ptr(), p.len()) }
    }
    /// Turns a track type off (1 audio, 2 video, 3 text).
    pub fn set_track_type_disabled(&self, track_type: i32, disabled: bool) { unsafe { sys::kiln_player_set_track_type_disabled(self.0, track_type, disabled) } }
    /// Picks a group's track for its type (`track` -1: none of the type; `group_id` None: back to the preferences).
    pub fn select_track(&self, track_type: i32, group_id: Option<&str>, track: i32) {
        let g = group_id.map(CStrBuf::new);
        unsafe { sys::kiln_player_select_track(self.0, track_type, g.as_ref().map_or(std::ptr::null(), |g| g.ptr()), track) }
    }
    /// The largest video to choose (-1: no limit).
    pub fn set_max_video_size(&self, max_width: i32, max_height: i32) { unsafe { sys::kiln_player_set_max_video_size(self.0, max_width, max_height) } }
    /// The highest video bitrate to choose (-1: no limit).
    pub fn set_max_video_bitrate(&self, max_bitrate: i32) { unsafe { sys::kiln_player_set_max_video_bitrate(self.0, max_bitrate) } }
    /// The viewport the video shows in (-1 x -1: the display's size).
    pub fn set_viewport_size(&self, width: i32, height: i32, orientation_may_change: bool) {
        unsafe { sys::kiln_player_set_viewport_size(self.0, width, height, orientation_may_change) }
    }
}
/// How a live stream plays (see `kiln_media_item`): the offset from the live edge to keep, its
/// bounds and the speeds that may keep it; -1 / 0: from the media.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct LiveConfiguration { pub target_offset_ms: i64, pub min_offset_ms: i64, pub max_offset_ms: i64, pub min_playback_speed: f32, pub max_playback_speed: f32 }
impl Default for LiveConfiguration {
    fn default() -> Self { LiveConfiguration { target_offset_ms: -1, min_offset_ms: -1, max_offset_ms: -1, min_playback_speed: 0.0, max_playback_speed: 0.0 } }
}
/// A side-loaded subtitle of a `MediaItem` (WebVTT, SubRip).
#[derive(Clone, Default)]
pub struct Subtitle { pub uri: String, pub mime_type: Option<String>, pub language: String, pub label: String, pub selection_flags: i32, pub role_flags: i32 }
/// Stock Android DRM settings, copied with the item. The UUID is in big-endian byte order.
#[derive(Clone, Default, PartialEq, Eq)]
pub struct DrmConfiguration {
    pub scheme_uuid: [u8; 16],
    pub license_uri: String,
    pub license_request_headers: Vec<(String, String)>,
    pub force_default_license_uri: bool,
}
/// A playlist item; `clip_end_ms` -1 plays to the end.
#[derive(Clone)]
pub struct MediaItem {
    pub uri: String, pub media_id: String, pub mime_type: String, pub title: String, pub artist: String, pub artwork_uri: String,
    pub clip_start_ms: i64, pub clip_end_ms: i64, pub subtitles: Vec<Subtitle>, pub live: LiveConfiguration,
    pub drm: Option<DrmConfiguration>,
}
impl MediaItem {
    pub fn from_uri(uri: &str) -> Self {
        MediaItem { uri: uri.into(), media_id: String::new(), mime_type: String::new(), title: String::new(), artist: String::new(),
                    artwork_uri: String::new(), clip_start_ms: 0, clip_end_ms: -1, subtitles: Vec::new(), live: LiveConfiguration::default(), drm: None }
    }
}
/// A track of the current item (see `kiln_track`).
#[derive(Clone, Debug)]
pub struct Track { pub group_id: String, pub track_type: i32, pub index: i32, pub language: String, pub label: String, pub mime_type: String, pub supported: bool, pub selected: bool }
// The C structs for a call, with the strings they point at kept alive.
struct CMediaItems {
    _strings: Vec<CStrBuf>,
    _subs: Vec<Vec<sys::kiln_subtitle>>,
    _headers: Vec<Vec<sys::kiln_drm_header>>,
    _configs: Vec<Box<sys::kiln_media_drm_configuration>>,
    items: Vec<sys::kiln_media_item_with_drm>,
}
fn drm_session_flags(multi_session: &[bool]) -> Vec<u32> {
    multi_session.iter().map(|&enabled| if enabled { sys::kiln_drm_playback_flag::KILN_DRM_MULTI_SESSION as u32 } else { 0 }).collect()
}
struct CMediaItemsWithKeys<'a> {
    base: CMediaItems,
    _configs: Vec<Box<sys::kiln_media_offline_drm_configuration>>,
    _keys: &'a [Option<&'a [u8]>],
}
impl CMediaItems {
    fn with_offline_keys<'a>(items: &[MediaItem], keys: &'a [Option<&'a [u8]>]) -> Option<CMediaItemsWithKeys<'a>> {
        if items.len() != keys.len() || items.iter().zip(keys).any(|(item, key)| {
            key.is_some_and(|id| item.drm.is_none() || id.is_empty() || id.len() > i32::MAX as usize)
        }) { return None; }
        let mut base = Self::new(items);
        let mut configs = Vec::new();
        for (item, key) in base.items.iter_mut().zip(keys) {
            if let Some(id) = key {
                let mut extended: Box<sys::kiln_media_offline_drm_configuration> = Box::new(unsafe { std::mem::zeroed() });
                unsafe {
                    sys::kiln_media_offline_drm_configuration_init(extended.as_mut());
                    let size = extended.base.size;
                    extended.base = *item.drm;
                    extended.base.size = size;
                }
                extended.key_set_id = id.as_ptr();
                extended.key_set_id_size = id.len();
                item.drm = std::ptr::from_ref(&extended.base);
                configs.push(extended);
            }
        }
        Some(CMediaItemsWithKeys { base, _configs: configs, _keys: keys })
    }
    fn new(items: &[MediaItem]) -> Self {
        let mut strings = Vec::new();
        let mut keep = |s: &str| -> *const std::ffi::c_char { let b = CStrBuf::new(s); let p = b.ptr(); strings.push(b); p };
        let mut subs = Vec::new();
        let mut headers = Vec::new();
        let mut configs = Vec::new();
        let mut out = Vec::with_capacity(items.len());
        for it in items {
            let list: Vec<sys::kiln_subtitle> = it.subtitles.iter().map(|s| sys::kiln_subtitle {
                uri: keep(&s.uri), mime_type: s.mime_type.as_deref().map_or(std::ptr::null(), |m| keep(m)), language: keep(&s.language),
                label: keep(&s.label), selection_flags: s.selection_flags, role_flags: s.role_flags,
            }).collect();
            let mut c: sys::kiln_media_item = unsafe { std::mem::zeroed() };
            unsafe { sys::kiln_media_item_init(&mut c) };
            c.uri = keep(&it.uri);
            c.media_id = keep(&it.media_id);
            c.mime_type = keep(&it.mime_type);
            c.title = keep(&it.title);
            c.artist = keep(&it.artist);
            c.artwork_uri = keep(&it.artwork_uri);
            c.clip_start_ms = it.clip_start_ms;
            c.clip_end_ms = it.clip_end_ms;
            c.subtitles = list.as_ptr();
            c.subtitle_count = list.len();
            c.live_target_offset_ms = it.live.target_offset_ms;
            c.live_min_offset_ms = it.live.min_offset_ms;
            c.live_max_offset_ms = it.live.max_offset_ms;
            c.live_min_playback_speed = it.live.min_playback_speed;
            c.live_max_playback_speed = it.live.max_playback_speed;
            let drm = it.drm.as_ref().map_or(std::ptr::null(), |drm| {
                let fields: Vec<_> = drm.license_request_headers.iter().map(|(name, value)|
                    sys::kiln_drm_header { name: keep(name), value: keep(value) }).collect();
                let mut config: Box<sys::kiln_media_drm_configuration> = Box::new(unsafe { std::mem::zeroed() });
                unsafe { sys::kiln_media_drm_configuration_init(config.as_mut()) };
                config.scheme_uuid = drm.scheme_uuid;
                config.license_uri = keep(&drm.license_uri);
                config.headers = fields.as_ptr();
                config.header_count = fields.len();
                config.force_default_license_uri = drm.force_default_license_uri;
                let ptr = std::ptr::from_ref(config.as_ref());
                headers.push(fields);
                configs.push(config);
                ptr
            });
            subs.push(list);
            out.push(sys::kiln_media_item_with_drm { item: c, drm });
        }
        CMediaItems { _strings: strings, _subs: subs, _headers: headers, _configs: configs, items: out }
    }
}
#[track_caller]
pub fn remember_player() -> Player { Player(unsafe { sys::kiln_remember_player(here()) }) }
/// Text to speech remembered at the call (see `kiln_remember_tts`).
#[derive(Clone, Copy)]
pub struct TextToSpeech(*mut sys::kiln_tts);
impl TextToSpeech {
    /// `f(event, utterance_id, a, b)`; `utterance_id` is empty for the engine's events.
    pub fn set_listener(&self, mut f: impl FnMut(sys::kiln_tts_event, &str, i32, i32) + 'static) {
        let cb = move |e: sys::kiln_tts_event, id: *const std::ffi::c_char, a: i32, b: i32| {
            let id = if id.is_null() { String::new() } else { from_c(id) };
            f(e, &id, a, b)
        };
        unsafe { sys::kiln_tts_set_listener(self.0, IntoCallback::<sys::kiln_fn_tts_event>::into_callback(cb)) }
    }
    pub fn speak(&self, text: &str, flush: bool, utterance_id: &str) -> bool {
        let (t, u) = (CStrBuf::new(text), CStrBuf::new(utterance_id));
        unsafe { sys::kiln_tts_speak(self.0, t.ptr(), flush, u.ptr()) }
    }
    /// 0 binding to the engine, 1 ready, 2 no engine.
    pub fn status(&self) -> i32 { unsafe { sys::kiln_tts_status(self.0) } }
    pub fn stop(&self) { unsafe { sys::kiln_tts_stop(self.0) } }
    pub fn is_speaking(&self) -> bool { unsafe { sys::kiln_tts_is_speaking(self.0) } }
    pub fn set_speech_rate(&self, rate: f32) { unsafe { sys::kiln_tts_set_speech_rate(self.0, rate) } }
    pub fn set_pitch(&self, pitch: f32) { unsafe { sys::kiln_tts_set_pitch(self.0, pitch) } }
    pub fn set_language(&self, tag: &str) -> i32 { let t = CStrBuf::new(tag); unsafe { sys::kiln_tts_set_language(self.0, t.ptr()) } }
}
#[track_caller]
pub fn remember_text_to_speech() -> TextToSpeech { TextToSpeech(unsafe { sys::kiln_remember_tts(here(), std::ptr::null()) }) }
/// Speech to text remembered at the call (see `kiln_remember_speech_recognizer`).
#[derive(Clone, Copy)]
pub struct SpeechRecognizer(*mut sys::kiln_speech_recognizer);
impl SpeechRecognizer {
    /// `f(event, text, value)`: the best candidate for partial and final results; the level or the error as `value`.
    pub fn set_listener(&self, mut f: impl FnMut(sys::kiln_recognition_event, &str, f32) + 'static) {
        let cb = move |e: sys::kiln_recognition_event, text: *const std::ffi::c_char, v: f32| f(e, &from_c(text), v);
        unsafe { sys::kiln_speech_recognizer_set_listener(self.0, IntoCallback::<sys::kiln_fn_recognition>::into_callback(cb)) }
    }
    /// `language`: BCP 47, or empty for the device's.
    pub fn start(&self, language: &str, partial_results: bool) {
        let l = CStrBuf::new(language);
        unsafe { sys::kiln_speech_recognizer_start(self.0, if language.is_empty() { std::ptr::null() } else { l.ptr() }, partial_results) }
    }
    pub fn stop(&self) { unsafe { sys::kiln_speech_recognizer_stop(self.0) } }
    pub fn cancel(&self) { unsafe { sys::kiln_speech_recognizer_cancel(self.0) } }
    pub fn available(on_device: bool) -> bool { unsafe { sys::kiln_speech_recognition_available(on_device) } }
}
#[track_caller]
pub fn remember_speech_recognizer(on_device: bool) -> SpeechRecognizer {
    SpeechRecognizer(unsafe { sys::kiln_remember_speech_recognizer(here(), on_device) })
}
/// A media session for a player (see `kiln_remember_media_session`).
#[derive(Clone, Copy)]
pub struct MediaSession(*mut sys::kiln_media_session);
impl MediaSession {
    pub fn set_metadata(&self, title: &str, artist: &str, album_title: &str, artwork_uri: &str) {
        let (t, a, b, w) = (CStrBuf::new(title), CStrBuf::new(artist), CStrBuf::new(album_title), CStrBuf::new(artwork_uri));
        unsafe { sys::kiln_media_session_set_metadata(self.0, t.ptr(), a.ptr(), b.ptr(), w.ptr()) }
    }
    /// setMediaButtonPreferences (see `kiln_command_button`).
    pub fn set_media_button_preferences(&self, buttons: &[CommandButton]) {
        let strings: Vec<(CStrBuf, CStrBuf, CStrBuf)> = buttons.iter()
            .map(|b| (CStrBuf::new(&b.display_name), CStrBuf::new(&b.custom_action), CStrBuf::new(&b.icon_resource)))
            .collect();
        let c: Vec<sys::kiln_command_button> = buttons.iter().zip(&strings).map(|(b, (name, action, res))| {
            let mut x: sys::kiln_command_button = unsafe { std::mem::zeroed() };
            unsafe { sys::kiln_command_button_init(&mut x) };
            x.icon = b.icon;
            x.display_name = name.ptr();
            x.custom_action = if b.custom_action.is_empty() { std::ptr::null() } else { action.ptr() };
            x.icon_resource = if b.icon_resource.is_empty() { std::ptr::null() } else { res.ptr() };
            x.player_command = b.player_command;
            x.slots = b.slots.as_ptr();
            x.slot_count = b.slots.len();
            x.enabled = b.enabled;
            x.compact_view_index = b.compact_view_index;
            x
        }).collect();
        unsafe { sys::kiln_media_session_set_media_button_preferences(self.0, c.as_ptr(), c.len()) }
    }
    /// setSessionExtras.
    pub fn set_extras(&self, extras: &[(&str, &str)]) {
        let bufs: Vec<(CStrBuf, CStrBuf)> = extras.iter().map(|(k, v)| (CStrBuf::new(k), CStrBuf::new(v))).collect();
        let k: Vec<*const std::ffi::c_char> = bufs.iter().map(|b| b.0.ptr()).collect();
        let v: Vec<*const std::ffi::c_char> = bufs.iter().map(|b| b.1.ptr()).collect();
        unsafe { sys::kiln_media_session_set_extras(self.0, k.as_ptr(), v.as_ptr(), k.len()) }
    }
}
/// A media3 CommandButton: a custom action, or a player command (media3's `Player.COMMAND_*`).
#[derive(Clone, Debug)]
pub struct CommandButton {
    pub icon: i32,
    pub display_name: String,
    pub custom_action: String,
    pub icon_resource: String,
    pub player_command: i32,
    pub slots: Vec<i32>,
    pub enabled: bool,
    pub compact_view_index: i32,
}
impl Default for CommandButton {
    fn default() -> Self {
        CommandButton { icon: 0, display_name: String::new(), custom_action: String::new(), icon_resource: String::new(),
                        player_command: 0, slots: Vec::new(), enabled: true, compact_view_index: -1 }
    }
}
/// The rest of a media session's options (see `kiln_media_session_options`).
#[derive(Default)]
pub struct MediaSessionCallbacks {
    pub on_custom_command: sys::kiln_fn_str,
    pub on_set_rating: sys::kiln_fn_rating,
    pub on_media_request: sys::kiln_fn_media_request,
}
/// A media session with the custom command, rating and media request callbacks too.
#[track_caller]
pub fn remember_media_session_with(player: Player, on_skip_to_previous: Option<impl FnMut() + 'static>,
                                   on_skip_to_next: Option<impl FnMut() + 'static>, notification: bool,
                                   callbacks: MediaSessionCallbacks) -> MediaSession {
    let mut o: sys::kiln_media_session_options = unsafe { std::mem::zeroed() };
    unsafe { sys::kiln_media_session_options_init(&mut o) };
    if let Some(f) = on_skip_to_previous { o.on_skip_to_previous = f.into_callback(); }
    if let Some(f) = on_skip_to_next { o.on_skip_to_next = f.into_callback(); }
    o.notification = notification;
    o.on_custom_command = callbacks.on_custom_command;
    o.on_set_rating = callbacks.on_set_rating;
    o.on_media_request = callbacks.on_media_request;
    MediaSession(unsafe { sys::kiln_remember_media_session(here(), player.0, &o) })
}
/// A media session remembered at the call; the skip callbacks show their buttons (taken the
/// first time).
#[track_caller]
pub fn remember_media_session(player: Player, on_skip_to_previous: Option<impl FnMut() + 'static>,
                              on_skip_to_next: Option<impl FnMut() + 'static>, notification: bool) -> MediaSession {
    let mut o: sys::kiln_media_session_options = unsafe { std::mem::zeroed() };
    unsafe { sys::kiln_media_session_options_init(&mut o) };
    if let Some(f) = on_skip_to_previous { o.on_skip_to_previous = f.into_callback(); }
    if let Some(f) = on_skip_to_next { o.on_skip_to_next = f.into_callback(); }
    o.notification = notification;
    MediaSession(unsafe { sys::kiln_remember_media_session(here(), player.0, &o) })
}
/// The id of the first camera facing that way (0 front, 1 back, 2 external).
pub fn find_camera(facing: i32) -> Option<String> {
    let p = unsafe { sys::kiln_find_camera(facing) };
    if p.is_null() { None } else { Some(from_c(p)) }
}
/// ContextCompat.checkSelfPermission.
pub fn check_self_permission(permission: &str) -> bool {
    let p = CStrBuf::new(permission);
    unsafe { sys::kiln_check_self_permission(p.ptr()) }
}
/// A camera with its use cases (see `kiln_remember_camera`).
#[derive(Clone, Copy)]
pub struct Camera(*mut sys::kiln_camera);
/// A camera remembered at the call; `image_capture` binds still capture.
#[track_caller]
pub fn remember_camera(camera_id: &str, image_capture: bool, capture_mode: i32, flash_mode: i32) -> Camera {
    let id = CStrBuf::new(camera_id);
    Camera(unsafe { sys::kiln_remember_camera(here(), id.ptr(), image_capture, capture_mode, flash_mode) })
}
fn camera_done(done: Option<impl FnMut(Option<String>) + 'static>) -> sys::kiln_fn_camera_done {
    match done {
        Some(mut f) => (move |e: *const std::ffi::c_char| f(from_c_opt(e))).into_callback(),
        None => Default::default(),
    }
}
impl Camera {
    pub fn state(&self) -> sys::kiln_camera_state {
        let mut s: sys::kiln_camera_state = unsafe { std::mem::zeroed() };
        unsafe { sys::kiln_camera_get_state(self.0, &mut s) };
        s
    }
    /// `done` gets None on success, else why it failed.
    pub fn set_zoom_ratio(&self, ratio: f32, done: Option<impl FnMut(Option<String>) + 'static>) {
        unsafe { sys::kiln_camera_set_zoom_ratio(self.0, ratio, camera_done(done)) }
    }
    pub fn set_linear_zoom(&self, zoom: f32, done: Option<impl FnMut(Option<String>) + 'static>) {
        unsafe { sys::kiln_camera_set_linear_zoom(self.0, zoom, camera_done(done)) }
    }
    pub fn enable_torch(&self, on: bool, done: Option<impl FnMut(Option<String>) + 'static>) {
        unsafe { sys::kiln_camera_enable_torch(self.0, on, camera_done(done)) }
    }
    /// The default, maximum and selected torch levels; `max_level > 1` means adjustable.
    pub fn torch_strength(&self) -> sys::kiln_camera_torch_strength {
        let mut strength = sys::kiln_camera_torch_strength { default_level: 1, max_level: 1, level: 1 };
        unsafe { sys::kiln_camera_get_torch_strength(self.0, &mut strength) };
        strength
    }
    /// Stores the level without lighting the torch if it is off.
    pub fn set_torch_strength_level(&self, level: i32, done: Option<impl FnMut(Option<String>) + 'static>) {
        unsafe { sys::kiln_camera_set_torch_strength_level(self.0, level, camera_done(done)) }
    }
    pub fn low_light_boost(&self) -> sys::kiln_camera_low_light_boost {
        let mut state = sys::kiln_camera_low_light_boost { supported: false, state: -1 };
        unsafe { sys::kiln_camera_get_low_light_boost(self.0, &mut state) };
        state
    }
    pub fn enable_low_light_boost(&self, on: bool, done: Option<impl FnMut(Option<String>) + 'static>) {
        unsafe { sys::kiln_camera_enable_low_light_boost(self.0, on, camera_done(done)) }
    }
    pub fn set_exposure_compensation_index(&self, index: i32, done: Option<impl FnMut(Option<String>) + 'static>) {
        unsafe { sys::kiln_camera_set_exposure_compensation_index(self.0, index, camera_done(done)) }
    }
    pub fn focus_and_meter(&self, x: f32, y: f32, done: impl FnMut(bool) + 'static) {
        unsafe { sys::kiln_camera_focus_and_meter(self.0, x, y, done.into_callback()) }
    }
    pub fn cancel_focus_and_metering(&self) { unsafe { sys::kiln_camera_cancel_focus_and_metering(self.0) } }
    pub fn set_flash_mode(&self, mode: i32) { unsafe { sys::kiln_camera_set_flash_mode(self.0, mode) } }
    /// `done(Ok(file))` or `done(Err((code, message)))`.
    pub fn take_picture(&self, file: &str, display_rotation: i32, mut done: impl FnMut(Result<String, (i32, String)>) + 'static) {
        let f = CStrBuf::new(file);
        let cb = (move |e: i32, t: *const std::ffi::c_char| done(if e < 0 { Ok(from_c(t)) } else { Err((e, from_c(t))) })).into_callback();
        unsafe { sys::kiln_camera_take_picture(self.0, f.ptr(), display_rotation, cb) }
    }
    /// Its preview; a tap focuses, a pinch zooms.
    #[track_caller]
    pub fn preview(&self) -> CameraView { camera_view(*self) }
}
/// A camera with video capture (see `kiln_remember_video_camera`).
#[track_caller]
pub fn remember_video_camera(camera_id: &str, image_capture: bool) -> Camera {
    let id = CStrBuf::new(camera_id);
    Camera(unsafe { sys::kiln_remember_video_camera(here(), id.ptr(), image_capture, true) })
}
/// A recording; stopped when dropped (see `kiln_camera_start_recording`).
pub struct Recording(*mut sys::kiln_recording);
impl Recording {
    pub fn pause(&self) { unsafe { sys::kiln_recording_pause(self.0) } }
    pub fn resume(&self) { unsafe { sys::kiln_recording_resume(self.0) } }
    pub fn mute(&self, muted: bool) { unsafe { sys::kiln_recording_mute(self.0, muted) } }
    pub fn stop(&self) { unsafe { sys::kiln_recording_stop(self.0) } }
}
impl Drop for Recording {
    fn drop(&mut self) { unsafe { sys::kiln_recording_free(self.0) } }
}
impl Camera {
    /// Starts recording into `file`; `listener` gets each event.
    pub fn start_recording(&self, file: &str, with_audio: bool, display_rotation: i32,
                           listener: impl FnMut(*const sys::kiln_record_event) + 'static) -> Recording {
        let f = CStrBuf::new(file);
        Recording(unsafe { sys::kiln_camera_start_recording(self.0, f.ptr(), with_audio, 0, 0, display_rotation, listener.into_callback()) })
    }
}

/// An HTTP request for [`http_fetch`]. Timeouts of 0 mean 10 s; negative, no limit.
#[derive(Clone, Default)]
pub struct HttpRequest {
    pub url: String,
    /// Empty: GET.
    pub method: String,
    pub headers: Vec<(String, String)>,
    pub body: Vec<u8>,
    pub connect_timeout_ms: i32,
    pub read_timeout_ms: i32,
    pub no_redirects: bool,
}
/// What a request ended with: a response (any status), or `status` 0 and an `error`.
#[derive(Clone, Default, Debug)]
pub struct HttpResponse {
    pub status: i32,
    pub status_text: String,
    pub url: String,
    pub body: Vec<u8>,
    pub headers: Vec<(String, String)>,
    pub error: Option<String>,
}
impl HttpResponse {
    pub fn ok(&self) -> bool { (200..300).contains(&self.status) }
    pub fn text(&self) -> String { String::from_utf8_lossy(&self.body).into_owned() }
    /// The first value of the header, names compared without case.
    pub fn header(&self, name: &str) -> Option<&str> {
        self.headers.iter().find(|(n, _)| n.eq_ignore_ascii_case(name)).map(|(_, v)| v.as_str())
    }
}
/// Runs the request in the background through the platform (HttpURLConnection on Android,
/// libcurl on the desktop); `done` runs once on the main thread. `wanted_headers` names the
/// response headers to copy into the result. Returns an id for [`http_cancel`].
pub fn http_fetch(request: &HttpRequest, wanted_headers: &[&str], mut done: impl FnMut(HttpResponse) + 'static) -> u64 {
    let url = CStrBuf::new(&request.url);
    let method = CStrBuf::new(if request.method.is_empty() { "GET" } else { &request.method });
    let fields: Vec<CStrBuf> = request.headers.iter().flat_map(|(n, v)| [CStrBuf::new(n), CStrBuf::new(v)]).collect();
    let pointers: Vec<*const std::ffi::c_char> = fields.iter().map(|f| f.ptr()).collect();
    let wanted: Vec<String> = wanted_headers.iter().map(|s| s.to_string()).collect();
    let mut r: sys::kiln_http_request = unsafe { std::mem::zeroed() };
    r.size = std::mem::size_of::<sys::kiln_http_request>();
    r.url = url.ptr();
    r.method = method.ptr();
    r.headers = pointers.as_ptr();
    r.header_count = request.headers.len();
    r.body = request.body.as_ptr() as *const std::ffi::c_void;
    r.body_size = request.body.len();
    r.connect_timeout_ms = request.connect_timeout_ms;
    r.read_timeout_ms = request.read_timeout_ms;
    r.no_redirects = request.no_redirects;
    let callback = move |c: *const sys::kiln_http_response| {
        let c = unsafe { &*c };
        let mut out = HttpResponse {
            status: c.status,
            status_text: crate::from_c(c.status_text),
            url: crate::from_c(c.url),
            body: if c.body.is_null() { Vec::new() } else { unsafe { std::slice::from_raw_parts(c.body as *const u8, c.body_size) }.to_vec() },
            headers: Vec::new(),
            error: if c.error.is_null() { None } else { Some(crate::from_c(c.error)) },
        };
        for name in &wanted {
            let n = CStrBuf::new(name);
            let v = unsafe { sys::kiln_http_response_header(c, n.ptr()) };
            if !v.is_null() { out.headers.push((name.clone(), crate::from_c(v))); }
        }
        done(out);
    };
    unsafe { sys::kiln_http_fetch(&r, IntoCallback::<sys::kiln_fn_http>::into_callback(callback)) }
}
/// Shows the system's share sheet for text and/or content:// streams.
pub fn share(text: &str, subject: &str, streams: &[&str], mime_type: &str, chooser_title: Option<&str>) -> bool {
    let t = CStrBuf::new(text);
    let s = CStrBuf::new(subject);
    let m = CStrBuf::new(mime_type);
    let bufs: Vec<CStrBuf> = streams.iter().map(|u| CStrBuf::new(u)).collect();
    let ptrs: Vec<*const std::ffi::c_char> = bufs.iter().map(|b| b.ptr()).collect();
    let title = chooser_title.map(CStrBuf::new);
    unsafe { sys::kiln_share(t.ptr(), s.ptr(), ptrs.as_ptr(), ptrs.len(), m.ptr(), title.as_ref().map_or(std::ptr::null(), |b| b.ptr())) }
}
/// The app's own language: comma-separated BCP 47 tags ("de-DE"), or "" for the system's.
pub fn set_application_locales(tags: &str) { let t = CStrBuf::new(tags); unsafe { sys::kiln_set_application_locales(t.ptr()) } }
/// The app's own languages as set, comma-separated; "" when it follows the system.
pub fn get_application_locales() -> String {
    let p = unsafe { sys::kiln_get_application_locales() };
    if p.is_null() { String::new() } else { from_c(p) }
}
/// The app's own light / dark choice (AppCompatDelegate.setDefaultNightMode); not stored, so
/// set it as the app starts.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum NightMode { FollowSystem, AutoTime, No, Yes, AutoBattery }
pub fn set_default_night_mode(mode: NightMode) {
    let m = match mode {
        NightMode::FollowSystem => sys::kiln_night_mode::KILN_NIGHT_MODE_FOLLOW_SYSTEM,
        NightMode::AutoTime => sys::kiln_night_mode::KILN_NIGHT_MODE_AUTO_TIME,
        NightMode::No => sys::kiln_night_mode::KILN_NIGHT_MODE_NO,
        NightMode::Yes => sys::kiln_night_mode::KILN_NIGHT_MODE_YES,
        NightMode::AutoBattery => sys::kiln_night_mode::KILN_NIGHT_MODE_AUTO_BATTERY,
    };
    unsafe { sys::kiln_set_default_night_mode(m) }
}
pub fn get_default_night_mode() -> NightMode {
    match unsafe { sys::kiln_get_default_night_mode() } {
        sys::kiln_night_mode::KILN_NIGHT_MODE_AUTO_TIME => NightMode::AutoTime,
        sys::kiln_night_mode::KILN_NIGHT_MODE_NO => NightMode::No,
        sys::kiln_night_mode::KILN_NIGHT_MODE_YES => NightMode::Yes,
        sys::kiln_night_mode::KILN_NIGHT_MODE_AUTO_BATTERY => NightMode::AutoBattery,
        _ => NightMode::FollowSystem,
    }
}
/// A content:// URI for a file in the app's folders, to share; None outside them.
pub fn get_uri_for_file(path: &str, display_name: Option<&str>) -> Option<String> {
    let p = CStrBuf::new(path);
    let n = display_name.map(CStrBuf::new);
    let u = unsafe { sys::kiln_get_uri_for_file(p.ptr(), n.as_ref().map_or(std::ptr::null(), |b| b.ptr())) };
    if u.is_null() { None } else { Some(from_c(u)) }
}
/// Opens a link in the browser or the app that handles it.
pub fn open_uri(uri: &str) -> bool { let u = CStrBuf::new(uri); unsafe { sys::kiln_open_uri(u.ptr()) } }
/// Whether to explain a permission before asking again (Activity.shouldShowRequestPermissionRationale).
pub fn should_show_permission_rationale(permission: &str) -> bool {
    let p = CStrBuf::new(permission);
    unsafe { sys::kiln_should_show_permission_rationale(p.ptr()) }
}

/// Opens the URL in a Custom Tab (the browser inside the app); `toolbar_argb` 0 keeps the browser's colour.
pub fn launch_custom_tab(url: &str, toolbar_argb: u32, show_title: bool) -> bool {
    let u = CStrBuf::new(url);
    let color = if toolbar_argb == 0 { 0 } else { 0x1_0000_0000u64 | toolbar_argb as u64 };
    unsafe { sys::kiln_launch_custom_tab(u.ptr(), color, show_title) }
}
/// An app shortcut: opens the app at `data`.
pub struct Shortcut<'a> { pub id: &'a str, pub short_label: &'a str, pub long_label: &'a str, pub data: &'a str, pub icon: &'a str, pub rank: i32 }
/// Replaces the app's dynamic shortcuts.
pub fn set_dynamic_shortcuts(shortcuts: &[Shortcut]) -> bool {
    let bufs: Vec<[CStrBuf; 5]> = shortcuts.iter().map(|s| [CStrBuf::new(s.id), CStrBuf::new(s.short_label), CStrBuf::new(s.long_label), CStrBuf::new(s.data), CStrBuf::new(s.icon)]).collect();
    let raw: Vec<sys::kiln_shortcut> = bufs.iter().zip(shortcuts).map(|(b, s)| sys::kiln_shortcut {
        id: b[0].ptr(), short_label: b[1].ptr(), long_label: b[2].ptr(), data: b[3].ptr(), icon: b[4].ptr(), rank: s.rank,
    }).collect();
    unsafe { sys::kiln_set_dynamic_shortcuts(raw.as_ptr(), raw.len()) }
}

/// Creates a notification channel (importance: NotificationManager.IMPORTANCE_*).
pub fn remove_all_dynamic_shortcuts() { unsafe { sys::kiln_remove_all_dynamic_shortcuts() } }
/// Says a shortcut's action was used from inside the app, which ranks it higher.
pub fn report_shortcut_used(id: &str) { let i = CStrBuf::new(id); unsafe { sys::kiln_report_shortcut_used(i.ptr()) } }
/// Whether the user lets the app show notifications.
pub fn notifications_enabled() -> bool { unsafe { sys::kiln_notifications_enabled() } }
pub fn create_notification_channel(id: &str, name: &str, importance: i32) -> bool {
    let (i, n) = (CStrBuf::new(id), CStrBuf::new(name));
    unsafe { sys::kiln_create_notification_channel(i.ptr(), n.ptr(), importance) }
}
/// Posts a notification that opens the app at `data` when tapped.
pub fn notify(id: i32, channel: &str, title: &str, text: &str, data: &str) -> bool {
    let (c, t, x, d) = (CStrBuf::new(channel), CStrBuf::new(title), CStrBuf::new(text), CStrBuf::new(data));
    unsafe { sys::kiln_notify(id, c.ptr(), t.ptr(), x.ptr(), d.ptr()) }
}
pub fn cancel_notification(id: i32) { unsafe { sys::kiln_cancel_notification(id) } }

/// One of `VibrationEffect`'s effects: 0 click, 1 double click, 2 tick, 5 heavy click.
pub fn vibrate_predefined(effect: i32) -> bool { unsafe { sys::kiln_vibrate_predefined(effect) } }
pub fn cancel_vibration() { unsafe { sys::kiln_cancel_vibration() } }
/// Latitude and longitude, when one is known.
pub fn last_known_location() -> Option<(f64, f64)> {
    let (mut lat, mut lon) = (0.0, 0.0);
    unsafe { sys::kiln_last_known_location(&mut lat, &mut lon) }.then_some((lat, lon))
}
/// `BiometricManager.canAuthenticate`: 0 when it can. `authenticators`: 15 strong, 255 strong or weak.
pub fn can_authenticate(authenticators: i32) -> i32 { unsafe { sys::kiln_can_authenticate(authenticators) } }
/// Plays a vibration waveform (off/on durations in ms, amplitudes 0-255 or empty for the default).
pub fn vibrate(timings_ms: &[i64], amplitudes: &[i32], repeat: i32) -> bool {
    unsafe { sys::kiln_vibrate_waveform(timings_ms.as_ptr(), if amplitudes.is_empty() { std::ptr::null() } else { amplitudes.as_ptr() }, timings_ms.len(), repeat) }
}
/// Listens to a sensor (Sensor.TYPE_*) until [`sensor_stop`]; 0 when there is no such sensor.
pub fn sensor_listen(sensor_type: i32, period_us: i32, mut f: impl FnMut(&[f32], i64) + 'static) -> u64 {
    let cb = move |v: *const f32, n: i32, t: i64| f(unsafe { std::slice::from_raw_parts(v, n.max(0) as usize) }, t);
    unsafe { sys::kiln_sensor_listen(sensor_type, period_us, IntoCallback::<sys::kiln_fn_sensor>::into_callback(cb)) }
}
pub fn has_sensor(sensor_type: i32) -> bool { unsafe { sys::kiln_has_sensor(sensor_type) } }
pub fn sensor_stop(id: u64) { unsafe { sys::kiln_sensor_stop(id) } }
/// A fresh location fix, once: `None` without a fix or permission.
pub fn current_location(mut f: impl FnMut(Option<(f64, f64, f32)>) + 'static) {
    let cb = move |has: bool, lat: f64, lon: f64, acc: f32| f(if has { Some((lat, lon, acc)) } else { None });
    unsafe { sys::kiln_current_location(IntoCallback::<sys::kiln_fn_location>::into_callback(cb)) }
}
/// Shows the biometric prompt; `f` gets success, or the error code and message.
pub fn authenticate(title: &str, mut f: impl FnMut(Result<(), (i32, String)>) + 'static) {
    let t = CStrBuf::new(title);
    let cb = move |ok: bool, code: i32, msg: *const std::ffi::c_char| f(if ok { Ok(()) } else { Err((code, from_c(msg))) });
    unsafe { sys::kiln_authenticate(t.ptr(), std::ptr::null(), std::ptr::null(), 0, IntoCallback::<sys::kiln_fn_biometric>::into_callback(cb)) }
}

/// Home-screen widgets (see `kiln_glance_register_widget`): register in the cdylib's
/// `JNI_OnLoad`. `content(widget, app_widget_id, width_dp, height_dp)` calls the `glance_*`
/// functions.
pub fn glance_register_widget(name: &str, size_mode: i32, mut content: impl FnMut(&str, i32, f32, f32) + 'static) {
    let n = CStrBuf::new(name);
    let cb = move |w: *const std::ffi::c_char, id: i32, width: f32, height: f32| content(&from_c(w), id, width, height);
    unsafe { sys::kiln_glance_register_widget(n.ptr(), size_mode, IntoCallback::<sys::kiln_fn_glance_content>::into_callback(cb)) }
}
/// Register a home-screen widget with an explicit update strategy.
pub fn glance_register_widget_with_update_strategy(name: &str, size_mode: i32, strategy: sys::kiln_glance_update_strategy,
    mut content: impl FnMut(&str, i32, f32, f32) + 'static) {
    let n = CStrBuf::new(name);
    let cb = move |w: *const std::ffi::c_char, id: i32, width: f32, height: f32| content(&from_c(w), id, width, height);
    unsafe { sys::kiln_glance_register_widget_with_update_strategy(n.ptr(), size_mode, strategy, IntoCallback::<sys::kiln_fn_glance_content>::into_callback(cb)) }
}
/// `action(widget, app_widget_id, params, checked)`; checked is -1 unless a check box changed.
pub fn glance_register_action(key: &str, mut action: impl FnMut(&str, i32, &str, i32) + 'static) {
    let k = CStrBuf::new(key);
    let cb = move |w: *const std::ffi::c_char, id: i32, p: *const std::ffi::c_char, checked: i32| action(&from_c(w), id, &from_c(p), checked);
    unsafe { sys::kiln_glance_register_action(k.ptr(), IntoCallback::<sys::kiln_fn_glance_action>::into_callback(cb)) }
}
pub fn glance_column(modifier: &sys::kiln_glance_modifier, alignment: sys::kiln_alignment, content: impl FnMut() + 'static) {
    unsafe { sys::kiln_glance_column(modifier, alignment, IntoCallback::<sys::kiln_fn>::into_callback(content)) }
}
pub fn glance_row(modifier: &sys::kiln_glance_modifier, alignment: sys::kiln_alignment, content: impl FnMut() + 'static) {
    unsafe { sys::kiln_glance_row(modifier, alignment, IntoCallback::<sys::kiln_fn>::into_callback(content)) }
}
pub fn glance_text(text: &str, modifier: &sys::kiln_glance_modifier, font_size: f32, color: u32, weight: i32, max_lines: i32) {
    let t = CStrBuf::new(text);
    unsafe { sys::kiln_glance_text(t.ptr(), modifier, font_size, color, weight, max_lines) }
}
/// A button running the callback `key` with `params`.
pub fn glance_button(text: &str, key: &str, params: &str, modifier: &sys::kiln_glance_modifier) {
    let (t, k, p) = (CStrBuf::new(text), CStrBuf::new(key), CStrBuf::new(params));
    let action = glance_action(&k, &p);
    unsafe { sys::kiln_glance_button(t.ptr(), action, modifier) }
}
fn glance_action(key: &CStrBuf, params: &CStrBuf) -> sys::kiln_glance_action {
    sys::kiln_glance_action { kind: 2, uri: std::ptr::null(), key: key.ptr(), params: params.ptr() }
}
pub fn glance_box(modifier: &sys::kiln_glance_modifier, alignment: sys::kiln_alignment, content: impl FnMut() + 'static) {
    unsafe { sys::kiln_glance_box(modifier, alignment, IntoCallback::<sys::kiln_fn>::into_callback(content)) }
}
/// One of the app's drawables; `description` is what a screen reader says.
pub fn glance_image(drawable: &str, description: Option<&str>, modifier: &sys::kiln_glance_modifier) {
    let (d, t) = (CStrBuf::new(drawable), description.map(CStrBuf::new));
    unsafe { sys::kiln_glance_image(d.ptr(), t.as_ref().map_or(std::ptr::null(), |t| t.ptr()), modifier) }
}
pub fn glance_spacer(modifier: &sys::kiln_glance_modifier) { unsafe { sys::kiln_glance_spacer(modifier) } }
/// Runs the action `key` with `params` when it is changed.
pub fn glance_check_box(checked: bool, text: &str, key: &str, params: &str, modifier: &sys::kiln_glance_modifier) {
    let (t, k, p) = (CStrBuf::new(text), CStrBuf::new(key), CStrBuf::new(params));
    unsafe { sys::kiln_glance_check_box(checked, glance_action(&k, &p), t.ptr(), modifier) }
}
/// Asks the launcher to offer the widget to the user; false when it cannot.
pub fn glance_request_pin(name: &str) -> bool { let n = CStrBuf::new(name); unsafe { sys::kiln_glance_request_pin(n.ptr()) } }
pub fn glance_update_all(name: &str) { let n = CStrBuf::new(name); unsafe { sys::kiln_glance_update_all(n.ptr()) } }

/// A background worker's answer: call [`WorkDone::complete`] once, from any thread.
pub struct WorkDone(*mut sys::kiln_work_done);
unsafe impl Send for WorkDone {}
impl WorkDone {
    pub fn complete(self, result: sys::kiln_work_result) { unsafe { sys::kiln_work_complete(self.0, result) } }
}
/// Registers a background worker: `f(name, input, attempt, done)`. Register it as the library
/// loads (in the cdylib's `JNI_OnLoad`, before `kiln_jni_onload`).
pub fn register_worker(name: &str, mut f: impl FnMut(&str, &str, i32, WorkDone) + 'static) {
    let n = CStrBuf::new(name);
    let cb = move |name: *const std::ffi::c_char, input: *const std::ffi::c_char, attempt: i32, done: *mut sys::kiln_work_done| {
        f(&from_c(name), &from_c(input), attempt, WorkDone(done))
    };
    unsafe { sys::kiln_work_register_worker(n.ptr(), IntoCallback::<sys::kiln_fn_worker>::into_callback(cb)) }
}
/// Enqueues unique work (see kiln_work_enqueue); `keep_existing` leaves a scheduled one alone.
pub fn enqueue_work(name: &str, worker: &str, input: &str, request: sys::kiln_work_request, keep_existing: bool) {
    let (n, w, i) = (CStrBuf::new(name), CStrBuf::new(worker), CStrBuf::new(input));
    let mut r = request;
    r.worker = w.ptr();
    r.input = i.ptr();
    unsafe { sys::kiln_work_enqueue(n.ptr(), &r, keep_existing) }
}
pub fn cancel_all_work() { unsafe { sys::kiln_work_cancel_all() } }
pub fn work_is_scheduled(name: &str) -> bool { let n = CStrBuf::new(name); unsafe { sys::kiln_work_is_scheduled(n.ptr()) } }
pub fn cancel_work(name: &str) { let n = CStrBuf::new(name); unsafe { sys::kiln_work_cancel(n.ptr()) } }

/// Registers an alarm's handler: `f(name, payload, trigger_at_ms)`, run when the alarm goes off.
/// Register it as the library loads (as workers), so a process started for the alarm has it.
pub fn register_alarm_handler(name: &str, mut f: impl FnMut(&str, &str, i64) + 'static) {
    let n = CStrBuf::new(name);
    let cb = move |name: *const std::ffi::c_char, payload: *const std::ffi::c_char, at: i64| f(&from_c(name), &from_c(payload), at);
    unsafe { sys::kiln_alarm_register_handler(n.ptr(), IntoCallback::<sys::kiln_fn_alarm>::into_callback(cb)) }
}
/// Sets the alarm `name` (replacing one of that name); false when refused (see kiln_alarm_schedule).
pub fn schedule_alarm(name: &str, trigger_at_ms: i64, kind: sys::kiln_alarm_kind, payload: &str) -> bool {
    let (n, p) = (CStrBuf::new(name), CStrBuf::new(payload));
    let a = sys::kiln_alarm { name: n.ptr(), trigger_at_ms, kind, window_length_ms: 0, payload: p.ptr(), show_uri: std::ptr::null() };
    unsafe { sys::kiln_alarm_schedule(&a) }
}
pub fn cancel_alarm(name: &str) { let n = CStrBuf::new(name); unsafe { sys::kiln_alarm_cancel(n.ptr()) } }
pub fn alarm_pending(name: &str) -> bool { let n = CStrBuf::new(name); unsafe { sys::kiln_alarm_is_pending(n.ptr()) } }
pub fn can_schedule_exact_alarms() -> bool { unsafe { sys::kiln_alarm_can_schedule_exact() } }
pub fn open_exact_alarm_settings() { unsafe { sys::kiln_alarm_open_exact_settings() } }

/// Keeps the launch splash screen up while true (after the first frame it would go).
pub fn keep_splash_screen(keep: bool) { unsafe { sys::kiln_keep_splash_screen(keep) } }

/// Log levels (android.util.Log priorities).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum LogLevel { Verbose = 2, Debug = 3, Info = 4, Warn = 5, Error = 6 }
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
    if unsafe { sys::kiln_log_is_loggable(lvl.clone(), t.ptr()) } {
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
pub fn trace_enabled() -> bool { unsafe { sys::kiln_trace_enabled() } }
/// A section that may end on another thread; the cookie tells those of one name apart.
pub fn trace_async_begin(name: &str, cookie: i32) { let n = CStrBuf::new(name); unsafe { sys::kiln_trace_async_begin(n.ptr(), cookie) } }
pub fn trace_async_end(name: &str, cookie: i32) { let n = CStrBuf::new(name); unsafe { sys::kiln_trace_async_end(n.ptr(), cookie) } }

/// Enters picture-in-picture (the activity declares `android:supportsPictureInPicture`);
/// an aspect of 0 is the platform's.
pub fn enter_picture_in_picture(aspect_width: i32, aspect_height: i32) -> bool { unsafe { sys::kiln_enter_picture_in_picture(aspect_width, aspect_height) } }
/// The params for later entries and auto-enter.
pub fn set_picture_in_picture_params(aspect_width: i32, aspect_height: i32, auto_enter: bool) -> bool {
    unsafe { sys::kiln_set_picture_in_picture_params(aspect_width, aspect_height, auto_enter) }
}
/// Whether the activity is in picture-in-picture; content recomposes when it changes.
pub fn is_in_picture_in_picture() -> bool { unsafe { sys::kiln_is_in_picture_in_picture() } }
/// Activity.setRequestedOrientation (ActivityInfo.SCREEN_ORIENTATION_*).
pub fn set_requested_orientation(orientation: i32) { unsafe { sys::kiln_set_requested_orientation(orientation) } }

/// Aborts a request still in progress; its callback is not called.
pub fn http_cancel(request: u64) { unsafe { sys::kiln_http_cancel(request) } }
/// Whether the default network is connected. For content: recomposes on a change.
#[track_caller]
pub fn network_connected() -> bool { unsafe { sys::kiln_network_connected(here()) } }

/// Secrets at rest: string values encrypted with a key the Android Keystore keeps.
#[derive(Clone, Copy)]
pub struct SecureStore(*mut sys::kiln_secure_store);
impl SecureStore {
    pub fn open(name: &str) -> Self { let n = CStrBuf::new(name); SecureStore(unsafe { sys::kiln_secure_store_open(n.ptr()) }) }
    pub fn get(&self, key: &str) -> Option<String> {
        let k = CStrBuf::new(key);
        let p = unsafe { sys::kiln_secure_store_get(self.0, k.ptr()) };
        if p.is_null() { None } else { Some(crate::from_c(p)) }
    }
    pub fn set(&self, key: &str, value: &str) { let (k, v) = (CStrBuf::new(key), CStrBuf::new(value)); unsafe { sys::kiln_secure_store_set(self.0, k.ptr(), v.ptr()) } }
    pub fn remove(&self, key: &str) { let k = CStrBuf::new(key); unsafe { sys::kiln_secure_store_remove(self.0, k.ptr()) } }
    pub fn clear(&self) { unsafe { sys::kiln_secure_store_clear(self.0) } }
}

/// Preferences (DataStore): typed key-value data kept in the app's files directory. The getters
/// are for content and recompose it when the value changes; the setters write in the background.
#[derive(Clone, Copy)]
pub struct Preferences(*mut sys::kiln_preferences);
impl Preferences {
    pub fn open(name: &str) -> Self { let n = CStrBuf::new(name); Preferences(unsafe { sys::kiln_preferences_open(n.ptr()) }) }
    #[track_caller]
    pub fn bool(&self, name: &str, fallback: bool) -> bool { let n = CStrBuf::new(name); unsafe { sys::kiln_preferences_bool(here(), self.0, n.ptr(), fallback) } }
    #[track_caller]
    pub fn i64(&self, name: &str, fallback: i64) -> i64 { let n = CStrBuf::new(name); unsafe { sys::kiln_preferences_i64(here(), self.0, n.ptr(), fallback) } }
    #[track_caller]
    pub fn f64(&self, name: &str, fallback: f64) -> f64 { let n = CStrBuf::new(name); unsafe { sys::kiln_preferences_f64(here(), self.0, n.ptr(), fallback) } }
    #[track_caller]
    pub fn string(&self, name: &str, fallback: &str) -> String {
        let n = CStrBuf::new(name);
        let p = unsafe { sys::kiln_preferences_str(here(), self.0, n.ptr(), std::ptr::null()) };
        if p.is_null() { fallback.to_string() } else { crate::from_c(p) }
    }
    pub fn set_bool(&self, name: &str, v: bool) { let n = CStrBuf::new(name); unsafe { sys::kiln_preferences_set_bool(self.0, n.ptr(), v) } }
    pub fn set_i64(&self, name: &str, v: i64) { let n = CStrBuf::new(name); unsafe { sys::kiln_preferences_set_i64(self.0, n.ptr(), v) } }
    pub fn set_f64(&self, name: &str, v: f64) { let n = CStrBuf::new(name); unsafe { sys::kiln_preferences_set_f64(self.0, n.ptr(), v) } }
    pub fn set_string(&self, name: &str, v: &str) { let n = CStrBuf::new(name); let s = CStrBuf::new(v); unsafe { sys::kiln_preferences_set_str(self.0, n.ptr(), s.ptr()) } }
    pub fn remove(&self, name: &str) { let n = CStrBuf::new(name); unsafe { sys::kiln_preferences_remove(self.0, n.ptr()) } }
    pub fn clear(&self) { unsafe { sys::kiln_preferences_clear(self.0) } }
}

/// An intent (a deep link, a share): only valid inside the call or callback that gave it.
#[derive(Clone, Copy)]
#[repr(transparent)]
pub struct Intent(*const sys::kiln_intent);
fn opt_c(p: *const std::ffi::c_char) -> Option<String> { if p.is_null() { None } else { Some(crate::from_c(p)) } }
impl Intent {
    pub fn action(&self) -> Option<String> { opt_c(unsafe { sys::kiln_intent_action(self.0) }) }
    pub fn data(&self) -> Option<String> { opt_c(unsafe { sys::kiln_intent_data(self.0) }) }
    pub fn mime_type(&self) -> Option<String> { opt_c(unsafe { sys::kiln_intent_type(self.0) }) }
    pub fn flags(&self) -> i32 { unsafe { sys::kiln_intent_flags(self.0) } }
    pub fn extra_string(&self, name: &str) -> Option<String> {
        let n = CStrBuf::new(name);
        opt_c(unsafe { sys::kiln_intent_extra_string(self.0, n.ptr()) })
    }
    /// There is none: an answer without data. Everything it is asked is `None` or empty.
    pub fn is_none(&self) -> bool { self.0.is_null() }
    pub fn raw(&self) -> *const sys::kiln_intent { self.0 }
    pub fn has_extra(&self, name: &str) -> bool { let n = CStrBuf::new(name); unsafe { sys::kiln_intent_has_extra(self.0, n.ptr()) } }
    /// A number, or a flag as 0 or 1.
    pub fn extra_number(&self, name: &str) -> Option<i64> {
        let n = CStrBuf::new(name);
        let read = |fallback| unsafe { sys::kiln_intent_extra_i64(self.0, n.ptr(), fallback) };
        let value = read(0);
        (value != 0 || read(1) == 0).then_some(value)
    }
    /// A list of strings or URIs.
    pub fn extra_strings(&self, name: &str) -> Vec<String> {
        let n = CStrBuf::new(name);
        let mut all = vec![std::ptr::null(); unsafe { sys::kiln_intent_extra_strings(self.0, n.ptr(), std::ptr::null_mut(), 0) }];
        unsafe { sys::kiln_intent_extra_strings(self.0, n.ptr(), all.as_mut_ptr(), all.len()) };
        all.into_iter().filter_map(opt_c).collect()
    }
    pub fn clip_uris(&self) -> Vec<String> {
        (0..unsafe { sys::kiln_intent_clip_uri_count(self.0) }).filter_map(|i| opt_c(unsafe { sys::kiln_intent_clip_uri(self.0, i) })).collect()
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
/// String.format in the user's language: `format_text("%s has %,d notes", &["Ada".into(), 1234.into()])`.
pub fn format_text(pattern: &str, args: &[FormatArg]) -> String { format_text_in("", pattern, args) }
/// String.format in the language of a tag.
pub fn format_text_in(language: &str, pattern: &str, args: &[FormatArg]) -> String {
    let (l, p) = (CStrBuf::new(language), CStrBuf::new(pattern));
    with_format_args(args, |a, len| crate::from_c(unsafe { sys::kiln_format_text(p.ptr(), a, len, l.ptr()) }))
}
fn with_format_args<R>(args: &[FormatArg], f: impl FnOnce(*const sys::kiln_format_arg, usize) -> R) -> R {
    let strings: Vec<CStrBuf> = args.iter().map(|a| match a { FormatArg::Str(s) => CStrBuf::new(s), _ => CStrBuf::new("") }).collect();
    let c: Vec<sys::kiln_format_arg> = args.iter().zip(&strings).map(|(a, s)| match a {
        FormatArg::Str(_) => sys::kiln_format_arg { kind: sys::kiln_format_arg_kind::KILN_FORMAT_STRING, s: s.ptr(), i: 0, d: 0.0 },
        FormatArg::Int(i) => sys::kiln_format_arg { kind: sys::kiln_format_arg_kind::KILN_FORMAT_INT, s: std::ptr::null(), i: *i, d: 0.0 },
        FormatArg::Double(d) => sys::kiln_format_arg { kind: sys::kiln_format_arg_kind::KILN_FORMAT_DOUBLE, s: std::ptr::null(), i: 0, d: *d },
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
pub struct DrawScope(*mut sys::kiln_draw_scope);
fn style_ptr(style: Option<&sys::kiln_draw_style>) -> *const sys::kiln_draw_style { style.map_or(std::ptr::null(), |s| s as *const _) }
/// A stroke of `width` px (butt caps, miter joins); `None` as a style fills.
pub fn stroke(width: f32) -> sys::kiln_draw_style {
    sys::kiln_draw_style { width, miter: 4.0, cap: sys::kiln_stroke_cap::KILN_STROKE_CAP_BUTT, join: sys::kiln_stroke_join::KILN_STROKE_JOIN_MITER }
}
fn off(x: f32, y: f32) -> sys::kiln_offset { sys::kiln_offset { x, y } }
fn sz(w: f32, h: f32) -> sys::kiln_size { sys::kiln_size { width: w, height: h } }
impl DrawScope {
    pub fn size(self) -> (f32, f32) { let s = unsafe { sys::kiln_draw_scope_size(self.0) }; (s.width, s.height) }
    pub fn density(self) -> f32 { unsafe { sys::kiln_draw_scope_density(self.0) } }
    pub fn is_rtl(self) -> bool { unsafe { sys::kiln_draw_scope_is_rtl(self.0) } }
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
    pub fn from_svg(data: &str) -> Self { let d = CStrBuf::new(data); Path(unsafe { sys::kiln_path_from_svg(d.ptr()) }) }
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
impl Clone for Path { fn clone(&self) -> Self { Path(unsafe { sys::kiln_path_copy(self.0) }) } }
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

/// FocusRequester: `request_focus` moves focus to the focusable after `.focus_requester(r)`.
#[derive(Clone, Copy)]
pub struct FocusRequester(pub *mut sys::kiln_focus_requester);
impl FocusRequester {
    pub fn request_focus(&self) -> bool { unsafe { sys::kiln_focus_requester_request_focus(self.0) } }
}
#[track_caller]
pub fn remember_focus_requester() -> FocusRequester { FocusRequester(unsafe { sys::kiln_remember_focus_requester(here()) }) }
pub fn clear_focus(force: bool) { unsafe { sys::kiln_clear_focus(force) } }

/// MutableTransitionState<Boolean>: a target set by hand, a current state that follows.
#[derive(Clone, Copy)]
pub struct TransitionState(pub *mut sys::kiln_transition_state);
impl TransitionState {
    pub fn current(&self) -> bool { unsafe { sys::kiln_transition_state_current(self.0) } }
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
        pub fn string(&mut self, key: &str, value: &str) {
            let (k, v) = (Self::c(key), Self::c(value));
            unsafe { sys::kiln_volition_field_string(self.0, k.as_ptr(), v.as_ptr()) }
        }
        pub fn number(&mut self, key: &str, value: f64) {
            let k = Self::c(key);
            unsafe { sys::kiln_volition_field_number(self.0, k.as_ptr(), value) }
        }
        pub fn boolean(&mut self, key: &str, value: bool) {
            let k = Self::c(key);
            unsafe { sys::kiln_volition_field_bool(self.0, k.as_ptr(), value) }
        }
        pub fn strings(&mut self, key: &str, values: &[&str]) {
            let k = Self::c(key);
            let owned: Vec<CString> = values.iter().map(|v| Self::c(v)).collect();
            let ptrs: Vec<*const c_char> = owned.iter().map(|v| v.as_ptr()).collect();
            unsafe { sys::kiln_volition_field_strings(self.0, k.as_ptr(), ptrs.as_ptr(), ptrs.len()) }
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
