//! Things made once and used in many places: animation specs, pictures, icons, insets, shapes of
//! many corners. Cloning one is cheap: the clones share it.
use crate::elements::Keep;
use crate::{sys, CStrBuf, Shape};

/// What can stand for a handle of the C API: its Rust type, a reference to it, a raw pointer, or an
/// `Option` of one.
pub trait Handle<T> {
    #[doc(hidden)]
    fn hold(self, keep: &mut Keep) -> *mut T;
}
impl<T> Handle<T> for *const T { fn hold(self, _: &mut Keep) -> *mut T { self.cast_mut() } }
impl<T> Handle<T> for *mut T { fn hold(self, _: &mut Keep) -> *mut T { self } }
impl<T, H: Handle<T>> Handle<T> for Option<H> {
    fn hold(self, keep: &mut Keep) -> *mut T { self.map_or(std::ptr::null_mut(), |h| h.hold(keep)) }
}

macro_rules! refcounted { ($($(#[$doc:meta])* $name:ident $c:ident $retain:ident $release:ident;)*) => { $(
    $(#[$doc])*
    pub struct $name(pub(crate) *mut sys::$c);
    impl $name {
        /// For the raw calls; good while this is.
        pub fn raw(&self) -> *const sys::$c { self.0 }
        /// Keeps one kiln lent for the callback that is running.
        pub fn keep(p: *const sys::$c) -> Option<Self> { if p.is_null() { None } else { Self::made(unsafe { sys::$retain(p.cast_mut()) }) } }
        #[allow(dead_code)]
        pub(crate) fn made(p: *mut sys::$c) -> Option<Self> { (!p.is_null()).then_some($name(p)) }
    }
    impl Clone for $name { fn clone(&self) -> Self { $name(unsafe { sys::$retain(self.0) }) } }
    impl Drop for $name { fn drop(&mut self) { unsafe { sys::$release(self.0) } } }
    impl crate::elements::Answer<*const sys::$c> for $name { type Kept = Self; fn answer(self) -> (*const sys::$c, Self) { (self.0, self) } }
    impl Handle<sys::$c> for $name { fn hold(self, keep: &mut Keep) -> *mut sys::$c { let p = self.0; keep.put(self); p } }
    impl Handle<sys::$c> for &$name { fn hold(self, keep: &mut Keep) -> *mut sys::$c { self.clone().hold(keep) } }
)* } }
/// One of kiln's objects (a brush, a path effect, a curve) kept for longer than the callback that made
/// it: what a drawing prepares once, or an app has for good.
pub struct Kept<T: Keepable>(*mut T);
#[doc(hidden)]
pub trait Keepable: Sized {
    fn keep(p: *const Self) -> *mut Self;
    fn free(p: *mut Self);
}
impl<T: Keepable> Kept<T> {
    pub fn new(p: *const T) -> Self { Kept(T::keep(p)) }
    pub fn raw(&self) -> *mut T { self.0 }
}
impl<T: Keepable> Clone for Kept<T> { fn clone(&self) -> Self { Kept::new(self.0) } }
impl<T: Keepable> Drop for Kept<T> { fn drop(&mut self) { T::free(self.0) } }
impl<T: Keepable> Handle<T> for &Kept<T> { fn hold(self, _: &mut Keep) -> *mut T { self.0 } }
#[doc(hidden)]
#[macro_export]
macro_rules! __kiln_kept { (sys::$c:ident, $keep:ident, $free:ident) => {
    impl $crate::handles::Keepable for sys::$c {
        fn keep(p: *const Self) -> *mut Self { unsafe { sys::$keep(p) } }
        fn free(p: *mut Self) { unsafe { sys::$free(p) } }
    }
} }

refcounted! {
    /// How a value moves to its target.
    AnimSpec kiln_anim_spec kiln_anim_spec_retain kiln_anim_spec_release;
    /// A picture of pixels.
    ImageBitmap kiln_image_bitmap kiln_image_bitmap_retain kiln_image_bitmap_release;
    /// A picture of paths, sharp at any size.
    ImageVector kiln_image_vector kiln_image_vector_retain kiln_image_vector_release;
    /// The room the system's bars, the keyboard and cutouts take.
    WindowInsets kiln_window_insets kiln_window_insets_retain kiln_window_insets_release;
    /// A shape of rounded corners that can turn into another.
    RoundedPolygon kiln_rounded_polygon kiln_rounded_polygon_retain kiln_rounded_polygon_release;
    /// Text with styled parts and links; [`TextBuilder`](crate::TextBuilder) makes one.
    AnnotatedString kiln_annotated_string kiln_annotated_string_retain kiln_annotated_string_release;
}

/// How fast an animation goes at each moment.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Easing { FastOutSlowIn, LinearOutSlowIn, FastOutLinearIn, Linear }

/// A spring: `damping_ratio` 1 does not swing past its target, less does; a stiffer one is faster.
/// `f32::NAN` for the usual.
pub fn spring(damping_ratio: f32, stiffness: f32) -> AnimSpec { AnimSpec(unsafe { sys::kiln_anim_spring(damping_ratio, stiffness) }) }
/// So many milliseconds.
pub fn tween(millis: i32) -> AnimSpec { tween_with(millis, 0, Easing::FastOutSlowIn) }
/// The same, after a delay and with an easing of your own.
pub fn tween_with(millis: i32, delay_millis: i32, easing: Easing) -> AnimSpec {
    use sys::kiln_easing::*;
    let e = match easing {
        Easing::FastOutSlowIn => KILN_EASING_FAST_OUT_SLOW_IN, Easing::LinearOutSlowIn => KILN_EASING_LINEAR_OUT_SLOW_IN,
        Easing::FastOutLinearIn => KILN_EASING_FAST_OUT_LINEAR_IN, Easing::Linear => KILN_EASING_LINEAR,
    };
    AnimSpec(unsafe { sys::kiln_anim_tween(millis, delay_millis, e) })
}

impl ImageBitmap {
    /// A PNG, JPEG or WebP file's bytes; `None` when they are not one.
    pub fn decode(bytes: &[u8]) -> Option<Self> { Self::made(unsafe { sys::kiln_image_bitmap_decode(bytes.as_ptr(), bytes.len()) }) }
    /// A file of the app's assets.
    pub fn from_asset(path: &str) -> Option<Self> {
        let p = CStrBuf::new(path);
        Self::made(unsafe { sys::kiln_image_bitmap_from_asset(p.ptr()) })
    }
    /// `width` x `height` pixels, 0xAARRGGBB each, row by row.
    pub fn from_pixels(width: i32, height: i32, argb: &[u32]) -> Option<Self> {
        if width <= 0 || height <= 0 || argb.len() < width as usize * height as usize { return None; }
        Self::made(unsafe { sys::kiln_image_bitmap_from_pixels(width, height, argb.as_ptr()) })
    }
    /// One of the app's drawables.
    pub fn from_resource(name: &str) -> Option<Self> {
        let n = CStrBuf::new(name);
        Self::made(unsafe { sys::kiln_image_resource(n.ptr()) })
    }
    /// Pixels.
    pub fn width(&self) -> i32 { unsafe { sys::kiln_image_bitmap_width(self.0) } }
    pub fn height(&self) -> i32 { unsafe { sys::kiln_image_bitmap_height(self.0) } }
}

impl ImageVector {
    /// SVG path data, `size` dp drawn on a square of `viewport` units; both 24 for most icons.
    pub fn from_paths(size: f32, viewport: f32, paths: &[&str]) -> Option<Self> {
        let mut keep = Keep::default();
        let p = keep.strs(paths);
        Self::made(unsafe { sys::kiln_image_vector_from_paths(size, size, viewport, viewport, p, paths.len(), false) })
    }
    /// An SVG document. `None`, with the reason in the log, for what kiln cannot draw. `mirrored`:
    /// turned around in languages written from right to left.
    pub fn from_svg(document: &str, mirrored: bool) -> Option<Self> {
        let d = CStrBuf::new(document);
        Self::made(unsafe { sys::kiln_image_vector_from_svg(d.ptr(), mirrored) })
    }
    /// One of the app's vector drawables.
    pub fn from_resource(name: &str) -> Option<Self> {
        let n = CStrBuf::new(name);
        Self::made(unsafe { sys::kiln_vector_resource(n.ptr()) })
    }
}

/// Which insets (`WindowInsets.Type`).
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Insets {
    None, SystemBars, StatusBars, NavigationBars, CaptionBar,
    /// The keyboard.
    Ime,
    DisplayCutout, SafeDrawing, SafeGestures, SafeContent, SystemGestures, MandatorySystemGestures, TappableElement, Waterfall,
}
/// Sides for [`WindowInsets::only`]; `sides::TOP | sides::HORIZONTAL`.
pub mod sides {
    use crate::sys;
    pub const START: u32 = sys::KILN_SIDES_START;
    pub const END: u32 = sys::KILN_SIDES_END;
    pub const TOP: u32 = sys::KILN_SIDES_TOP;
    pub const BOTTOM: u32 = sys::KILN_SIDES_BOTTOM;
    pub const LEFT: u32 = sys::KILN_SIDES_LEFT;
    pub const RIGHT: u32 = sys::KILN_SIDES_RIGHT;
    pub const HORIZONTAL: u32 = LEFT | RIGHT;
    pub const VERTICAL: u32 = TOP | BOTTOM;
}
impl WindowInsets {
    pub fn of(which: Insets) -> Self {
        use sys::kiln_window_insets_type::*;
        let t = match which {
            Insets::None => KILN_INSETS_NONE, Insets::SystemBars => KILN_INSETS_SYSTEM_BARS, Insets::StatusBars => KILN_INSETS_STATUS_BARS,
            Insets::NavigationBars => KILN_INSETS_NAVIGATION_BARS, Insets::CaptionBar => KILN_INSETS_CAPTION_BAR, Insets::Ime => KILN_INSETS_IME,
            Insets::DisplayCutout => KILN_INSETS_DISPLAY_CUTOUT, Insets::SafeDrawing => KILN_INSETS_SAFE_DRAWING,
            Insets::SafeGestures => KILN_INSETS_SAFE_GESTURES, Insets::SafeContent => KILN_INSETS_SAFE_CONTENT,
            Insets::SystemGestures => KILN_INSETS_SYSTEM_GESTURES, Insets::MandatorySystemGestures => KILN_INSETS_MANDATORY_SYSTEM_GESTURES,
            Insets::TappableElement => KILN_INSETS_TAPPABLE_ELEMENT, Insets::Waterfall => KILN_INSETS_WATERFALL,
        };
        WindowInsets(unsafe { sys::kiln_window_insets_of(t) })
    }
    /// dp.
    pub fn fixed(left: f32, top: f32, right: f32, bottom: f32) -> Self { WindowInsets(unsafe { sys::kiln_window_insets_fixed(left, top, right, bottom) }) }
    /// The larger of the two on each side.
    pub fn union(&self, other: &WindowInsets) -> Self { WindowInsets(unsafe { sys::kiln_window_insets_union(self.0, other.0) }) }
    /// The two together on each side.
    pub fn plus(&self, other: &WindowInsets) -> Self { WindowInsets(unsafe { sys::kiln_window_insets_add(self.0, other.0) }) }
    /// What is left of this after `other`.
    pub fn exclude(&self, other: &WindowInsets) -> Self { WindowInsets(unsafe { sys::kiln_window_insets_exclude(self.0, other.0) }) }
    /// Only some [`sides`].
    pub fn only(&self, sides: u32) -> Self { WindowInsets(unsafe { sys::kiln_window_insets_only(self.0, sides) }) }
}

impl Shape {
    /// Round corners of their own, dp.
    pub fn rounded_corners(top_start: f32, top_end: f32, bottom_end: f32, bottom_start: f32) -> Self {
        Shape(unsafe { sys::kiln_shape_rounded_corners(top_start, top_end, bottom_end, bottom_start) })
    }
    /// Cut corners of their own, dp.
    pub fn cut_corners(top_start: f32, top_end: f32, bottom_end: f32, bottom_start: f32) -> Self {
        Shape(unsafe { sys::kiln_shape_cut_corners(top_start, top_end, bottom_end, bottom_start) })
    }
    /// A polygon (`material3::shapes`), turned by so many degrees.
    pub fn polygon(polygon: impl Handle<sys::kiln_rounded_polygon>, turned: i32) -> Self {
        let mut keep = Keep::default();
        let p = polygon.hold(&mut keep);
        Shape(unsafe { sys::kiln_shape_from_polygon(p, turned) })
    }
}
