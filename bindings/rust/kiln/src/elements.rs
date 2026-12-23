//! Elements: what content is made of. An element is a value whose settings are chained, and which
//! shows where its statement ends:
//!
//! ```ignore
//! column().padding(16).gap(8).content(move || {
//!     text("Notes").font_size(24).bold();
//!     text(count.get()).color(FAINT)
//! });
//! ```
//!
//! The last element of a content closure needs no semicolon. One kept in a variable shows when the
//! variable is dropped, so do not keep them.
use crate::{key_i64, sys, AlignmentLine, Handle, LazyGridState, LazyListState, StaggeredGridState, ToKey, CStrBuf, Draw, FocusRequester, IntoCallback, LayoutCoordinates, Measurable, MeasureResult,
            Measure, Modifier, ScrollState, Shape, TextFieldState};
use std::any::Any;
use std::fmt::Display;
use std::ptr::{null, null_mut};

/// A colour; [`crate::argb`] makes one, 0 leaves it unset.
pub type Color = sys::kiln_color;
/// KILN_COLOR_UNSPECIFIED: whatever is right there.
pub const UNSPECIFIED: Color = 0;

/// A length or factor: `12` or `12.5`.
pub trait Num { fn num(self) -> f32; }
impl Num for f32 { fn num(self) -> f32 { self } }
impl Num for i32 { fn num(self) -> f32 { self as f32 } }
/// A size in a text: `12` or `12.5` in sp, or [`em`] of the text's own size.
pub trait TextSize { fn unit(self) -> sys::kiln_text_unit; }
impl TextSize for f32 { fn unit(self) -> sys::kiln_text_unit { sys::kiln_text_unit { value: self, type_: sys::kiln_text_unit_type::KILN_TEXT_UNIT_SP } } }
impl TextSize for i32 { fn unit(self) -> sys::kiln_text_unit { (self as f32).unit() } }
impl TextSize for sys::kiln_text_unit { fn unit(self) -> sys::kiln_text_unit { self } }
/// So many times the size of the text it is in.
pub fn em(times: impl Num) -> sys::kiln_text_unit { sys::kiln_text_unit { value: times.num(), type_: sys::kiln_text_unit_type::KILN_TEXT_UNIT_EM } }

/// A place, size or rectangle: `(x, y)`, `(width, height)` or `(left, top, right, bottom)`, or the C struct.
pub trait Coords<T> { fn coords(self) -> T; }
macro_rules! coords {
    ($($t:ident { $($f:ident: $n:ident),* } $num:ident $conv:ident;)*) => { $(
        impl Coords<sys::$t> for sys::$t { fn coords(self) -> sys::$t { self } }
        impl<$($n: $num),*> Coords<sys::$t> for ($($n,)*) {
            #[allow(non_snake_case)]
            fn coords(self) -> sys::$t { let ($($n,)*) = self; sys::$t { $($f: $n.$conv()),* } }
        }
    )* };
}
/// A whole number of pixels.
pub trait Int { fn int(self) -> i32; }
impl Int for i32 { fn int(self) -> i32 { self } }
coords! {
    kiln_offset { x: A, y: B } Num num;
    kiln_size { width: A, height: B } Num num;
    kiln_dp_offset { x: A, y: B } Num num;
    kiln_dp_size { width: A, height: B } Num num;
    kiln_rect { left: A, top: B, right: C, bottom: D } Num num;
    kiln_int_offset { x: A, y: B } Int int;
    kiln_int_size { width: A, height: B } Int int;
    kiln_text_range { start: A, end: B } Int int;
}
impl Coords<sys::kiln_m3_slider_range> for sys::kiln_m3_slider_range { fn coords(self) -> Self { self } }
impl<T: Num> Coords<sys::kiln_m3_slider_range> for std::ops::RangeInclusive<T> {
    fn coords(self) -> sys::kiln_m3_slider_range {
        let (start, end) = self.into_inner();
        let mut r = init(sys::kiln_m3_slider_range_init);
        (r.start, r.end_inclusive) = (start.num(), end.num());
        r
    }
}
impl Coords<sys::kiln_text_range> for std::ops::Range<i32> { fn coords(self) -> sys::kiln_text_range { sys::kiln_text_range { start: self.start, end: self.end } } }

/// What a content closure may end with: nothing, or its last element.
pub trait Shown {}
impl Shown for () {}

/// What an element's settings point to, kept until it has shown.
#[derive(Default)]
#[doc(hidden)]
pub struct Keep(Vec<Box<dyn Any>>);
impl Keep {
    pub fn put<T: 'static>(&mut self, v: T) -> *const T {
        let b = Box::new(v);
        let p: *const T = &*b;
        self.0.push(b);
        p
    }
    pub fn list<T: Clone + 'static>(&mut self, v: &[T]) -> *const T {
        let v = v.to_vec();
        let p = v.as_ptr();
        self.0.push(Box::new(v));
        p
    }
    pub fn strs(&mut self, v: &[&str]) -> *const *const std::ffi::c_char {
        let p: Vec<_> = v.iter().map(|s| self.str(s)).collect();
        self.list(&p)
    }
    /// A struct made with chained settings, and what it points to.
    pub fn built<B: Built>(&mut self, b: impl Into<B>) -> *const B::C {
        let (c, keep) = b.into().parts();
        self.0.push(Box::new(keep));
        self.put(c)
    }
    pub fn all<B: Built>(&mut self, v: impl IntoIterator<Item = B>) -> (*const B::C, usize) {
        let all: Vec<B::C> = v.into_iter().map(|b| { let (c, keep) = b.parts(); self.0.push(Box::new(keep)); c }).collect();
        let n = all.len();
        let p = all.as_ptr();
        self.0.push(Box::new(all));
        (p, n)
    }
    pub fn str(&mut self, s: impl AsRef<str>) -> *const std::ffi::c_char {
        let c = CStrBuf::new(s.as_ref());
        let p = c.ptr();
        self.0.push(Box::new(c));
        p
    }
    pub fn shape(&mut self, s: impl Into<Shape>) -> *const sys::kiln_shape {
        let s = s.into();
        let p = s.raw();
        self.0.push(Box::new(s));
        p
    }
    pub fn style(&mut self, s: impl Into<TextStyle>) -> *const sys::kiln_text_style {
        let s = RawTextStyle::new(&s.into());
        let p: *const sys::kiln_text_style = s.0;
        self.0.push(Box::new(s));
        p
    }
}

/// What a closure that sets a struct's fields may end with: nothing, or the struct with its settings.
#[doc(hidden)]
pub trait Filled<C> { type Kept: 'static; fn __fill(self, c: &mut C) -> Self::Kept; }
impl<C> Filled<C> for () { type Kept = (); fn __fill(self, _: &mut C) {} }

/// What a closure may give where kiln takes a pointer: the pointer, or what owns it.
#[doc(hidden)]
pub trait Answer<T> { type Kept: 'static; fn __answer(self) -> (T, Self::Kept); }
impl<T: 'static> Answer<*const T> for *const T { type Kept = (); fn __answer(self) -> (*const T, ()) { (self, ()) } }
impl<T: 'static> Answer<*mut T> for *mut T { type Kept = (); fn __answer(self) -> (*mut T, ()) { (self, ()) } }
impl Answer<*const std::ffi::c_char> for String {
    type Kept = std::ffi::CString;
    fn __answer(self) -> (*const std::ffi::c_char, std::ffi::CString) { let s = crate::CStrBuf::new(&self); (s.ptr(), s.0) }
}
impl Answer<*const std::ffi::c_char> for &str {
    type Kept = std::ffi::CString;
    fn __answer(self) -> (*const std::ffi::c_char, std::ffi::CString) { let s = crate::CStrBuf::new(self); (s.ptr(), s.0) }
}

/// A C struct with settings: a closure may give one, or None, where kiln takes a pointer.
#[doc(hidden)]
pub trait CStruct: 'static {}
impl<T: CStruct> Answer<*const T> for T { type Kept = Box<T>; fn __answer(self) -> (*const T, Box<T>) { let b = Box::new(self); (&*b, b) } }
/// What a pointer that may be null is to: a C struct, a text, or one of the things in `handles`.
#[doc(hidden)]
pub trait MayBeNone: 'static {}
impl<T: CStruct> MayBeNone for T {}
impl MayBeNone for std::ffi::c_char {}
impl<T: MayBeNone, A: Answer<*const T>> Answer<*const T> for Option<A> {
    type Kept = Option<A::Kept>;
    fn __answer(self) -> (*const T, Self::Kept) { self.map_or((std::ptr::null(), None), |a| { let (p, kept) = a.__answer(); (p, Some(kept)) }) }
}

/// A C struct made with chained settings.
#[doc(hidden)]
pub trait Built { type C: 'static; fn parts(self) -> (Self::C, Keep); }
#[macro_export]
#[doc(hidden)]
macro_rules! __kiln_built {
    ($name:ident $c:ident $init:ident $($settings:tt)*) => {
        #[doc = concat!("`", stringify!($c), "` with its defaults, and settings to change them.")]
        pub struct $name(pub $crate::sys::$c, $crate::elements::Keep);
        impl Default for $name { fn default() -> Self { Self::new() } }
        impl From<$crate::sys::$c> for $name { fn from(c: $crate::sys::$c) -> Self { $name(c, Default::default()) } }
        impl $crate::elements::Built for $name {
            type C = $crate::sys::$c;
            fn parts(self) -> (Self::C, $crate::elements::Keep) { (self.0, self.1) }
        }
        impl $crate::elements::CStruct for $crate::sys::$c {}
        impl $crate::elements::Filled<$crate::sys::$c> for $name {
            type Kept = $crate::elements::Keep;
            fn __fill(self, c: &mut $crate::sys::$c) -> $crate::elements::Keep { *c = self.0; self.1 }
        }
        impl $crate::elements::Answer<*const $crate::sys::$c> for $name {
            type Kept = (Box<$crate::sys::$c>, $crate::elements::Keep);
            fn __answer(self) -> (*const $crate::sys::$c, Self::Kept) { let c = Box::new(self.0); (&*c, (c, self.1)) }
        }
        impl $name {
            pub fn new() -> Self { $name($crate::elements::init($crate::sys::$init), Default::default()) }
            $($settings)*
        }
    };
}

/// A C struct with its defaults.
#[doc(hidden)]
pub fn init<T: Default>(f: unsafe extern "C" fn(*mut T)) -> T {
    let mut v = T::default();
    unsafe { f(&mut v) };
    v
}
/// Puts a callback in place of the one there.
#[doc(hidden)]
pub fn put<C: CCallback>(slot: &mut C, new: C) {
    slot.release();
    *slot = new;
}
/// The C callback structs: one that is not given to kiln is released by hand.
#[doc(hidden)]
pub trait CCallback: Copy { fn release(&mut self); }

/// Defines an element: its function (what it cannot do without), its fields with their defaults,
/// and the C call that shows it.
#[macro_export]
#[doc(hidden)]
macro_rules! __kiln_element {
    // One that has only the settings of its own, such as those of home screen widgets.
    (bare $name:ident $func:ident $(<$($g:ident: $b:path),*>)? ($($a:ident: $at:ty),*) |$keep:ident| { $($f:ident: $ft:ty = $fe:expr),* $(,)? } |$s:ident| $show:expr) => {
        pub struct $name { key: $crate::sys::kiln_key, #[allow(dead_code)] keep: $crate::elements::Keep, $(pub(crate) $f: $ft),* }
        #[track_caller]
        pub fn $func $(<$($g: $b),*>)? ($($a: $at),*) -> $name {
            #[allow(unused_mut)]
            let mut $keep = $crate::elements::Keep::default();
            $(let $f: $ft = $fe;)*
            $name { key: $crate::here(), keep: $keep, $($f),* }
        }
        $crate::__kiln_element! { @shows $name |$s| $show }
    };
    ($(#[$doc:meta])* $name:ident $func:ident $(<$($g:ident: $b:path),*>)? ($($a:ident: $at:ty),*) |$keep:ident| { $($f:ident: $ft:ty = $fe:expr),* $(,)? } |$s:ident| $show:expr) => {
        $(#[$doc])*
        pub struct $name { key: $crate::sys::kiln_key, modifier: $crate::Modifier, #[allow(dead_code)] keep: $crate::elements::Keep, $(pub(crate) $f: $ft),* }
        $(#[$doc])*
        #[track_caller]
        pub fn $func $(<$($g: $b),*>)? ($($a: $at),*) -> $name {
            #[allow(unused_mut)]
            let mut $keep = $crate::elements::Keep::default();
            $(let $f: $ft = $fe;)*
            $name { key: $crate::here(), modifier: $crate::Modifier::new(), keep: $keep, $($f),* }
        }
        impl $crate::Chain for $name { fn __modifier(&mut self) -> &mut $crate::Modifier { &mut self.modifier } }
        $crate::__kiln_element! { @shows $name |$s| $show }
    };
    (@shows $name:ident |$s:ident| $show:expr) => {
        impl $crate::elements::Shown for $name {}
        impl Drop for $name {
            fn drop(&mut self) {
                if std::thread::panicking() { return; }
                #[allow(unused_mut)]
                let mut $s = self;
                #[allow(unused_unsafe)]
                unsafe { $show }
            }
        }
    };
}
pub(crate) use crate::__kiln_element as element;

// --- Settings every element has -------------------------------------------------------------

/// The settings every element and [`Modifier`] shares. Their order matters: each applies inside
/// the one before it, so `padding(8).background(c)` leaves the padding clear and
/// `background(c).padding(8)` colours it.
pub trait Chain: Sized {
    #[doc(hidden)]
    fn __modifier(&mut self) -> &mut Modifier;
    /// Settings kept apart, after the ones so far.
    fn modifier(self, m: Modifier) -> Self { self.__c(|p| unsafe { sys::kiln_mod_then(p, m.0) }) }
    #[doc(hidden)]
    fn __c(mut self, f: impl FnOnce(*mut sys::kiln_modifier) -> *mut sys::kiln_modifier) -> Self {
        let m = self.__modifier();
        m.0 = f(m.0);
        self
    }

    /// Space around, dp.
    fn padding(self, all: impl Num) -> Self { self.__c(|m| unsafe { sys::kiln_mod_padding_all(m, all.num()) }) }
    fn padding_x(self, sides: impl Num) -> Self { self.__c(|m| unsafe { sys::kiln_mod_padding_hv(m, sides.num(), 0.0) }) }
    fn padding_y(self, ends: impl Num) -> Self { self.__c(|m| unsafe { sys::kiln_mod_padding_hv(m, 0.0, ends.num()) }) }
    fn padding_top(self, top: impl Num) -> Self { self.__c(|m| unsafe { sys::kiln_mod_padding(m, 0.0, top.num(), 0.0, 0.0) }) }
    fn padding_bottom(self, bottom: impl Num) -> Self { self.__c(|m| unsafe { sys::kiln_mod_padding(m, 0.0, 0.0, 0.0, bottom.num()) }) }
    fn padding_start(self, start: impl Num) -> Self { self.__c(|m| unsafe { sys::kiln_mod_padding(m, start.num(), 0.0, 0.0, 0.0) }) }
    fn padding_end(self, end: impl Num) -> Self { self.__c(|m| unsafe { sys::kiln_mod_padding(m, 0.0, 0.0, end.num(), 0.0) }) }
    /// The space a scaffold's content is given.
    fn padding_of(self, p: sys::kiln_padding) -> Self { self.__c(|m| unsafe { sys::kiln_mod_padding(m, p.start, p.top, p.end, p.bottom) }) }
    /// Room for the status and navigation bars, a cutout and the keyboard.
    fn safe_drawing_padding(self) -> Self { self.__c(|m| unsafe { sys::kiln_mod_safe_drawing_padding(m) }) }
    fn system_bars_padding(self) -> Self { self.__c(|m| unsafe { sys::kiln_mod_system_bars_padding(m) }) }
    fn window_insets_padding(self, insets: impl Handle<sys::kiln_window_insets>) -> Self {
        let mut keep = Keep::default();
        self.__c(|m| unsafe { sys::kiln_mod_window_insets_padding(m, insets.hold(&mut keep)) })
    }
    /// Room for the keyboard.
    fn ime_padding(self) -> Self { self.__c(|m| unsafe { sys::kiln_mod_ime_padding(m) }) }
    /// paddingFrom: from a baseline to the edges, dp; `f32::NAN` leaves a side alone.
    fn padding_from(self, line: AlignmentLine, before: impl Num, after: impl Num) -> Self {
        self.__c(|m| unsafe { sys::kiln_mod_padding_from(m, line.0, before.num(), after.num()) })
    }

    fn size(self, width: impl Num, height: impl Num) -> Self { self.__c(|m| unsafe { sys::kiln_mod_size(m, width.num(), height.num()) }) }
    fn width(self, w: impl Num) -> Self { self.__c(|m| unsafe { sys::kiln_mod_width(m, w.num()) }) }
    fn height(self, h: impl Num) -> Self { self.__c(|m| unsafe { sys::kiln_mod_height(m, h.num()) }) }
    fn min_size(self, width: impl Num, height: impl Num) -> Self {
        self.__c(|m| unsafe { sys::kiln_mod_size_in(m, width.num(), height.num(), f32::NAN, f32::NAN) })
    }
    fn max_size(self, width: impl Num, height: impl Num) -> Self {
        self.__c(|m| unsafe { sys::kiln_mod_size_in(m, f32::NAN, f32::NAN, width.num(), height.num()) })
    }
    /// All the width there is.
    fn fill_width(self) -> Self { self.fill_width_part(1.0) }
    fn fill_height(self) -> Self { self.fill_height_part(1.0) }
    /// All the space there is.
    fn fill(self) -> Self { self.__c(|m| unsafe { sys::kiln_mod_fill_max_size(m, 1.0) }) }
    /// A part of the width, 0 to 1.
    fn fill_width_part(self, part: f32) -> Self { self.__c(|m| unsafe { sys::kiln_mod_fill_max_width(m, part) }) }
    fn fill_height_part(self, part: f32) -> Self { self.__c(|m| unsafe { sys::kiln_mod_fill_max_height(m, part) }) }
    /// Exactly this, whatever space it is given.
    fn required_size(self, width: impl Num, height: impl Num) -> Self {
        self.__c(|m| unsafe { sys::kiln_mod_required_size(m, width.num(), height.num()) })
    }
    /// At least this, unless something else sets its size.
    fn default_min_size(self, width: impl Num, height: impl Num) -> Self {
        self.__c(|m| unsafe { sys::kiln_mod_default_min_size(m, width.num(), height.num()) })
    }
    /// Its own size, placed so in the space it must fill.
    fn wrap_content(self, a: Alignment) -> Self { self.__c(|m| unsafe { sys::kiln_mod_wrap_content_size(m, a.c()) }) }
    /// The size of the [`stack`] it is in, without making that larger.
    fn match_parent(self) -> Self { self.__c(|m| unsafe { sys::kiln_mod_match_parent_size(m) }) }
    fn aspect_ratio(self, ratio: impl Num) -> Self { self.__c(|m| unsafe { sys::kiln_mod_aspect_ratio(m, ratio.num()) }) }
    /// In a row or column: its share of the space the others leave.
    fn weight(self, w: impl Num) -> Self { self.__c(|m| unsafe { sys::kiln_mod_weight(m, w.num(), true) }) }
    /// The same share at most: it may stay smaller.
    fn weight_at_most(self, w: impl Num) -> Self { self.__c(|m| unsafe { sys::kiln_mod_weight(m, w.num(), false) }) }
    fn offset(self, x: impl Num, y: impl Num) -> Self { self.__c(|m| unsafe { sys::kiln_mod_offset(m, x.num(), y.num()) }) }
    /// Its place in a [`stack`].
    fn align(self, a: Alignment) -> Self { self.__c(|m| unsafe { sys::kiln_mod_align_in_box(m, a.c()) }) }
    /// Its place across a [`row`], in place of the row's own.
    fn align_in_row(self, a: Align) -> Self { self.__c(|m| unsafe { sys::kiln_mod_align_in_row(m, a.c()) }) }
    /// Its place across a [`column`], in place of the column's own.
    fn align_in_column(self, a: Align) -> Self { self.__c(|m| unsafe { sys::kiln_mod_align_in_column(m, a.c()) }) }
    /// Lined up on `line` with its neighbours that use it.
    fn align_by(self, line: AlignmentLine) -> Self { self.__c(|m| unsafe { sys::kiln_mod_align_by(m, line.0) }) }

    fn background(self, color: Color) -> Self { self.__c(|m| unsafe { sys::kiln_mod_background(m, color, null()) }) }
    fn background_in(self, color: Color, shape: impl Into<Shape>) -> Self {
        let s = shape.into();
        self.__c(|m| unsafe { sys::kiln_mod_background(m, color, s.raw()) })
    }
    fn border(self, width: impl Num, color: Color) -> Self { self.__c(|m| unsafe { sys::kiln_mod_border(m, width.num(), color, null()) }) }
    fn border_in(self, width: impl Num, color: Color, shape: impl Into<Shape>) -> Self {
        let s = shape.into();
        self.__c(|m| unsafe { sys::kiln_mod_border(m, width.num(), color, s.raw()) })
    }
    /// Cuts what follows, touch effects included, to a shape.
    fn clip(self, shape: impl Into<Shape>) -> Self {
        let s = shape.into();
        self.__c(|m| unsafe { sys::kiln_mod_clip(m, s.raw()) })
    }
    /// Cut to round corners of `radius` dp.
    fn rounded(self, radius: impl Num) -> Self { self.clip(Shape::rounded(radius.num())) }
    /// Cut to a circle, or to round ends when it is longer than high.
    fn round(self) -> Self { self.clip(Shape::circle()) }
    fn shadow(self, elevation: impl Num, shape: impl Into<Shape>) -> Self {
        let s = shape.into();
        self.__c(|m| unsafe { sys::kiln_mod_shadow(m, elevation.num(), s.raw()) })
    }
    fn alpha(self, a: impl Num) -> Self { self.__c(|m| unsafe { sys::kiln_mod_alpha(m, a.num()) }) }
    fn rotate(self, degrees: impl Num) -> Self { self.__c(|m| unsafe { sys::kiln_mod_rotate(m, degrees.num()) }) }
    fn scale(self, s: impl Num) -> Self { let s = s.num(); self.scale_xy(s, s) }
    fn scale_xy(self, x: impl Num, y: impl Num) -> Self { self.__c(|m| unsafe { sys::kiln_mod_scale(m, x.num(), y.num()) }) }
    fn z_index(self, z: impl Num) -> Self { self.__c(|m| unsafe { sys::kiln_mod_z_index(m, z.num()) }) }
    /// Draws below the content.
    fn draw_behind(self, mut on_draw: impl FnMut(Draw) + 'static) -> Self {
        let c = move |d: Draw| on_draw(d);
        self.__c(|m| unsafe { sys::kiln_mod_draw_behind(m, c.into_callback()) })
    }
    /// `on_draw` draws the content itself with `Draw::draw_content`.
    fn draw_with_content(self, mut on_draw: impl FnMut(Draw) + 'static) -> Self {
        let c = move |d: Draw| on_draw(d);
        self.__c(|m| unsafe { sys::kiln_mod_draw_with_content(m, c.into_callback()) })
    }

    /// Pressed, or clicked by a keyboard or a screen reader.
    fn on_click(self, f: impl FnMut() + 'static) -> Self { self.__c(|m| unsafe { sys::kiln_mod_clickable(m, true, f.into_callback()) }) }
    fn vertical_scroll(self, state: ScrollState) -> Self { self.__c(|m| unsafe { sys::kiln_mod_vertical_scroll(m, state.0, true) }) }
    fn horizontal_scroll(self, state: ScrollState) -> Self { self.__c(|m| unsafe { sys::kiln_mod_horizontal_scroll(m, state.0, true) }) }
    /// Told of scrolling inside it before and after it happens.
    fn nested_scroll_connection(self, connection: impl Handle<sys::kiln_nested_scroll_connection>) -> Self {
        let mut keep = Keep::default();
        self.__c(|m| unsafe { sys::kiln_mod_nested_scroll_connection(m, connection.hold(&mut keep)) })
    }
    fn focus_requester(self, r: FocusRequester) -> Self { self.__c(|m| unsafe { sys::kiln_mod_focus_requester(m, r.0) }) }
    fn focusable(self) -> Self { self.__c(|m| unsafe { sys::kiln_mod_focusable(m, true) }) }
    /// `on_change(focused)` for the first focus target after it.
    fn on_focus_changed(self, on_change: impl FnMut(bool) + 'static) -> Self {
        self.__c(|m| unsafe { sys::kiln_mod_on_focus_changed(m, on_change.into_callback()) })
    }

    /// Where it is, after any move in the window.
    fn on_globally_positioned(self, mut f: impl FnMut(&LayoutCoordinates) + 'static) -> Self {
        let c = move |p: *const sys::kiln_layout_coordinates| f(&LayoutCoordinates(p));
        self.__c(|m| unsafe { sys::kiln_mod_on_globally_positioned(m, c.into_callback()) })
    }
    fn on_placed(self, mut f: impl FnMut(&LayoutCoordinates) + 'static) -> Self {
        let c = move |p: *const sys::kiln_layout_coordinates| f(&LayoutCoordinates(p));
        self.__c(|m| unsafe { sys::kiln_mod_on_placed(m, c.into_callback()) })
    }
    /// `f(width, height)` in px.
    fn on_size_changed(self, mut f: impl FnMut(i32, i32) + 'static) -> Self {
        let c = move |s: sys::kiln_int_size| f(s.width, s.height);
        self.__c(|m| unsafe { sys::kiln_mod_on_size_changed(m, c.into_callback()) })
    }
    /// `measure(scope, measurable, constraints)` measures and places what it wraps.
    fn measured_by(self, mut measure: impl FnMut(&Measure, Measurable, sys::kiln_int_constraints) -> MeasureResult + 'static) -> Self {
        let c = move |s: *mut sys::kiln_measure, m: *mut sys::kiln_measurable, k: sys::kiln_int_constraints| {
            measure(&Measure(s), Measurable(m), k).0
        };
        self.__c(|m| unsafe { sys::kiln_mod_layout(m, c.into_callback()) })
    }
    fn layout_id(self, id: &str) -> Self {
        let t = CStrBuf::new(id);
        self.__c(|m| unsafe { sys::kiln_mod_layout_id(m, t.ptr()) })
    }
    /// In the room between the left, top, right and bottom ruler; `fit_inside(Ruler::insets(..))`: in the room the
    /// system's insets leave, wherever the element is.
    fn fit_inside(self, [l, t, r, b]: [crate::Ruler; 4]) -> Self { self.__c(|m| unsafe { sys::kiln_mod_fit_inside(m, l.raw(), t.raw(), r.raw(), b.raw()) }) }
    /// In the room between its bounds and the first of the rulers that leaves some.
    fn fit_outside(self, [l, t, r, b]: [crate::Ruler; 4]) -> Self { self.__c(|m| unsafe { sys::kiln_mod_fit_outside(m, l.raw(), t.raw(), r.raw(), b.raw()) }) }
    fn test_tag(self, tag: &str) -> Self {
        let t = CStrBuf::new(tag);
        self.__c(|m| unsafe { sys::kiln_mod_test_tag(m, t.ptr()) })
    }
    /// What a screen reader says for it.
    fn describe(self, description: &str) -> Self {
        let t = CStrBuf::new(description);
        self.__c(|m| unsafe { sys::kiln_mod_content_description(m, t.ptr()) })
    }
}
impl Chain for Modifier { fn __modifier(&mut self) -> &mut Modifier { self } }

// --- Where things go ------------------------------------------------------------------------

/// A place along one side; `At` from -1 (start, top) to 1 (end, bottom).
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Align { Start, Center, End, At(f32) }
impl Align {
    pub(crate) fn c(self) -> f32 { match self { Align::Start => -1.0, Align::Center => 0.0, Align::End => 1.0, Align::At(v) => v } }
}

/// A place in a [`stack`]; `At` with both sides from -1 to 1.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Alignment { TopStart, TopCenter, TopEnd, CenterStart, Center, CenterEnd, BottomStart, BottomCenter, BottomEnd, At(f32, f32),
    /// From the left to the right, whichever way the text runs.
    AtAbsolute(f32, f32) }
impl Alignment {
    pub(crate) fn c(self) -> sys::kiln_alignment {
        use Alignment::*;
        let (horizontal, vertical) = match self {
            TopStart => (-1.0, -1.0), TopCenter => (0.0, -1.0), TopEnd => (1.0, -1.0),
            CenterStart => (-1.0, 0.0), Center => (0.0, 0.0), CenterEnd => (1.0, 0.0),
            BottomStart => (-1.0, 1.0), BottomCenter => (0.0, 1.0), BottomEnd => (1.0, 1.0),
            At(h, v) | AtAbsolute(h, v) => (h, v),
        };
        sys::kiln_alignment { horizontal, vertical, absolute: matches!(self, AtAbsolute(..)) }
    }
}

/// How the elements of a row or column share its length. `Gap(dp)`: that far apart.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Arrange { Start, Center, End, SpaceBetween, SpaceAround, SpaceEvenly, Gap(f32),
    /// The first from the left to the right, whichever way the text runs.
    Absolute(AbsoluteArrange),
    /// One of your own, from [`Arrange::by`].
    By(ArrangeRule) }
/// For [`Arrange::Absolute`].
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum AbsoluteArrange { Left, Center, Right, SpaceBetween, SpaceAround, SpaceEvenly, Gap(f32) }
/// An arrangement of your own; good in the content that made it.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct ArrangeRule(*const sys::kiln_arrangement_rule);
impl Arrange {
    /// `place(total, sizes, rtl, positions)` writes where each child starts, px. `spacing`: dp the
    /// layout keeps between children besides.
    pub fn by(spacing: impl Num, mut place: impl FnMut(i32, &[i32], bool, &mut [i32]) + 'static) -> Arrange {
        let place = move |total: i32, sizes: *const i32, count: i32, rtl: bool, positions: *mut i32| {
            if count > 0 {
                let n = count as usize;
                unsafe { place(total, std::slice::from_raw_parts(sizes, n), rtl, std::slice::from_raw_parts_mut(positions, n)) }
            }
        };
        Arrange::By(ArrangeRule(unsafe { sys::kiln_arrangement_by(spacing.num(), place.into_callback()) }.rule))
    }
    pub(crate) fn c(self) -> sys::kiln_arrangement {
        use sys::kiln_arrangement_kind::*;
        let (absolute, rule) = (matches!(self, Arrange::Absolute(_)), if let Arrange::By(r) = self { r.0 } else { null() });
        let (kind, spacing) = match self {
            Arrange::By(_) => (KILN_ARRANGE_START, 0.0),
            Arrange::Absolute(a) => match a {
                AbsoluteArrange::Left => (KILN_ARRANGE_START, 0.0), AbsoluteArrange::Center => (KILN_ARRANGE_CENTER, 0.0), AbsoluteArrange::Right => (KILN_ARRANGE_END, 0.0),
                AbsoluteArrange::SpaceBetween => (KILN_ARRANGE_SPACE_BETWEEN, 0.0), AbsoluteArrange::SpaceAround => (KILN_ARRANGE_SPACE_AROUND, 0.0),
                AbsoluteArrange::SpaceEvenly => (KILN_ARRANGE_SPACE_EVENLY, 0.0), AbsoluteArrange::Gap(dp) => (KILN_ARRANGE_SPACED_BY, dp),
            },
            Arrange::Start => (KILN_ARRANGE_START, 0.0), Arrange::Center => (KILN_ARRANGE_CENTER, 0.0), Arrange::End => (KILN_ARRANGE_END, 0.0),
            Arrange::SpaceBetween => (KILN_ARRANGE_SPACE_BETWEEN, 0.0), Arrange::SpaceAround => (KILN_ARRANGE_SPACE_AROUND, 0.0),
            Arrange::SpaceEvenly => (KILN_ARRANGE_SPACE_EVENLY, 0.0), Arrange::Gap(dp) => (KILN_ARRANGE_SPACED_BY, dp),
        };
        sys::kiln_arrangement { kind, spacing, align_bias: f32::NAN, absolute, rule }
    }
}

/// One of the theme's, or of a control's defaults.
impl From<*const sys::kiln_shape> for Shape { fn from(s: *const sys::kiln_shape) -> Shape { Shape::from_raw(s) } }
impl From<&Shape> for Shape { fn from(s: &Shape) -> Shape { s.clone() } }

// --- Layouts --------------------------------------------------------------------------------

element! {
    /// Elements side by side.
    Row row() |keep| { options: sys::kiln_row_options = init(sys::kiln_row_options_init), content: sys::kiln_fn = Default::default() }
    |s| sys::kiln_row(s.key, s.modifier.0, &s.options, s.content)
}
element! {
    /// Elements one below another.
    Column column() |keep| { options: sys::kiln_column_options = init(sys::kiln_column_options_init), content: sys::kiln_fn = Default::default() }
    |s| sys::kiln_column(s.key, s.modifier.0, &s.options, s.content)
}
element! {
    /// Elements on top of each other, the last in front (Compose's Box).
    Stack stack() |keep| { options: sys::kiln_box_options = init(sys::kiln_box_options_init), content: sys::kiln_fn = Default::default() }
    |s| sys::kiln_box(s.key, s.modifier.0, &s.options, s.content)
}
impl Row {
    /// Space between the elements, dp.
    pub fn gap(self, dp: impl Num) -> Self { self.arrange(Arrange::Gap(dp.num())) }
    pub fn arrange(mut self, a: Arrange) -> Self { self.options.horizontal_arrangement = a.c(); self }
    /// Where the elements sit across the row: the top, unless set.
    pub fn align_items(mut self, a: Align) -> Self { self.options.vertical_alignment = a.c(); self }
}
impl Column {
    /// Space between the elements, dp.
    pub fn gap(self, dp: impl Num) -> Self { self.arrange(Arrange::Gap(dp.num())) }
    pub fn arrange(mut self, a: Arrange) -> Self { self.options.vertical_arrangement = a.c(); self }
    /// Where the elements sit across the column: the start, unless set.
    pub fn align_items(mut self, a: Align) -> Self { self.options.horizontal_alignment = a.c(); self }
}
impl Stack {
    /// Where the elements sit: the top start, unless set.
    pub fn align_items(mut self, a: Alignment) -> Self { self.options.content_alignment = a.c(); self }
    pub fn center(self) -> Self { self.align_items(Alignment::Center) }
    /// Its elements are at least as large as it must be.
    pub fn propagate_min_size(mut self) -> Self { self.options.propagate_min_constraints = true; self }
}
macro_rules! content { ($($t:ty),*) => { $(impl $t {
    /// What it holds. The closure runs again when a state it reads changes.
    pub fn content(mut self, f: impl IntoCallback<sys::kiln_fn>) -> Self { put(&mut self.content, f.into_callback()); self }
})* } }
content!(Row, Column, Stack, Layout);

element! {
    /// Empty space.
    Spacer spacer() |keep| {} |s| sys::kiln_spacer(s.key, s.modifier.0)
}
element! {
    /// Content that is told the space it has, dp (a maximum may be infinite).
    StackWithConstraints stack_with_constraints(content: impl IntoCallback<sys::kiln_fn_constraints>) |keep| {
        options: sys::kiln_box_options = init(sys::kiln_box_options_init), content: sys::kiln_fn_constraints = content.into_callback() }
    |s| sys::kiln_box_with_constraints(s.key, s.modifier.0, &s.options, s.content)
}
impl StackWithConstraints {
    pub fn align_items(mut self, a: Alignment) -> Self { self.options.content_alignment = a.c(); self }
}
element! {
    /// A layout of your own: `measure(scope, children, constraints)` measures and places the content's elements.
    Layout layout(measure: impl FnMut(&Measure, &[Measurable], sys::kiln_int_constraints) -> MeasureResult + 'static) |keep| {
        content: sys::kiln_fn = Default::default(), measure: sys::kiln_fn_measure = measure_callback(measure) }
    |s| sys::kiln_layout(s.key, s.modifier.0, s.measure, s.content)
}
fn measure_callback(mut measure: impl FnMut(&Measure, &[Measurable], sys::kiln_int_constraints) -> MeasureResult + 'static) -> sys::kiln_fn_measure {
    (move |s: *mut sys::kiln_measure, m: *const *mut sys::kiln_measurable, n: usize, k: sys::kiln_int_constraints| {
        let children: Vec<Measurable> = (0..n).map(|i| Measurable(unsafe { *m.add(i) })).collect();
        measure(&Measure(s), &children, k).0
    }).into_callback()
}
element! {
    /// A drawing.
    Canvas canvas(on_draw: impl FnMut(Draw) + 'static) |keep| { on_draw: sys::kiln_fn_draw = draw_callback(on_draw) }
    |s| sys::kiln_canvas(s.key, s.modifier.0, s.on_draw)
}
fn draw_callback(mut on_draw: impl FnMut(Draw) + 'static) -> sys::kiln_fn_draw {
    (move |d: Draw| on_draw(d)).into_callback()
}

// A colour is a fill, a number of dp a breadth.
impl From<Color> for crate::StyleFill { fn from(c: Color) -> Self { crate::StyleFill::new().color(c) } }
impl From<f32> for crate::StyleBreadth { fn from(dp: f32) -> Self { crate::StyleBreadth::new().distance(dp) } }
impl From<crate::ContentScaleKind> for crate::ContentScaling { fn from(k: crate::ContentScaleKind) -> Self { crate::ContentScaling::new().kind(k) } }
impl From<i32> for crate::FontWeight { fn from(weight: i32) -> Self { crate::FontWeight::new().weight(weight) } }
impl From<i32> for crate::StyleBreadth { fn from(dp: i32) -> Self { crate::StyleBreadth::new().distance(dp) } }

// --- Text -----------------------------------------------------------------------------------

/// How text looks: what is not set comes from around it.
#[derive(Clone)]
pub struct TextStyle(sys::kiln_text_style_options, Option<RawTextStyle>);
impl TextStyle {
    pub fn new() -> Self { TextStyle(init(sys::kiln_text_style_options_init), None) }
    /// Starts from a style as C has it, one of the theme's: what is set here wins.
    pub fn from_raw(style: *const sys::kiln_text_style) -> Self {
        let mut s = TextStyle::new();
        s.base(style);
        s
    }
    fn base(&mut self, style: *const sys::kiln_text_style) {
        if style.is_null() { return; }
        let own = RawTextStyle(unsafe { sys::kiln_text_style_keep(style) });
        self.0.base = own.0;
        self.1 = Some(own);
    }
}
impl From<*const sys::kiln_text_style> for TextStyle { fn from(style: *const sys::kiln_text_style) -> Self { TextStyle::from_raw(style) } }
impl Default for TextStyle { fn default() -> Self { TextStyle::new() } }
/// A style as C has it, alive while this is.
pub struct RawTextStyle(pub(crate) *mut sys::kiln_text_style);
impl RawTextStyle {
    pub fn new(s: &TextStyle) -> Self { RawTextStyle(crate::lent!(kiln_text_style_keep, sys::kiln_text_style_of(&s.0))) }
    pub fn raw(&self) -> *const sys::kiln_text_style { self.0 }
}
impl Drop for RawTextStyle { fn drop(&mut self) { unsafe { sys::kiln_text_style_free(self.0) } } }

/// What can be set on text, and on a [`TextStyle`].
pub trait Styled: Sized {
    #[doc(hidden)]
    fn __style(&mut self) -> &mut TextStyle;
    /// All of a style's settings, in place of those so far: before `font_size` and the like.
    fn style(mut self, s: impl Into<TextStyle>) -> Self { *self.__style() = s.into(); self }
    /// sp: it grows with the text size chosen in the phone's settings.
    fn font_size(mut self, sp: impl Num) -> Self { self.__style().0.font_size_sp = sp.num(); self }
    /// 100 (thin) to 900 (black); 400 is regular.
    fn font_weight(mut self, w: i32) -> Self { self.__style().0.font_weight = w; self }
    fn bold(self) -> Self { self.font_weight(700) }
    fn italic(mut self) -> Self { self.__style().0.italic = sys::kiln_opt_bool { set: true, value: true }; self }
    fn color(mut self, c: Color) -> Self { self.__style().0.color = c; self }
    fn letter_spacing(mut self, sp: impl Num) -> Self { self.__style().0.letter_spacing_sp = sp.num(); self }
    fn line_height(mut self, sp: impl Num) -> Self { self.__style().0.line_height_sp = sp.num(); self }
    fn text_align(mut self, a: impl Into<sys::kiln_text_align>) -> Self { self.__style().0.text_align = a.into(); self }
    /// Behind the letters.
    fn text_background(mut self, c: Color) -> Self { self.__style().0.background = c; self }
    fn decoration(mut self, d: impl Into<sys::kiln_text_decoration>) -> Self { self.__style().0.decoration = d.into(); self }
    /// The letters filled with a gradient, in place of a colour.
    fn text_brush(self, b: impl Handle<sys::kiln_brush>) -> Self { self.details(crate::TextStyleDetails::new().brush(b)) }
    /// `font_family_serif()`, `font_family_system("..")` or `font_family_of(fonts)`.
    fn font_family(self, f: impl Into<crate::FontFamily>) -> Self { self.details(crate::TextStyleDetails::new().font_family(f)) }
    fn text_shadow(self, s: impl Into<crate::TextShadow>) -> Self { self.details(crate::TextStyleDetails::new().shadow(s)) }
    /// The rest of what a style can have; what `d` does not set stays as it is.
    fn details(mut self, d: impl Into<crate::TextStyleDetails>) -> Self {
        let mut keep = Keep::default();
        let s = self.__style();
        let with = unsafe { sys::kiln_text_style_add_details(s.0.base, keep.built(d)) };
        s.base(with);
        self
    }
}
impl Styled for TextStyle { fn __style(&mut self) -> &mut TextStyle { self } }

element! {
    /// Text with a style of its own; `m3::text` takes the theme's.
    Text text(text: impl Display) |keep| {
        text: *const std::ffi::c_char = keep.str(text.to_string()), style: TextStyle = TextStyle::new(),
        options: sys::kiln_basic_text_options = init(sys::kiln_basic_text_options_init) }
    |s| { let style = s.keep.style(s.style.clone()); sys::kiln_basic_text(s.key, s.text, s.modifier.0, style, &s.options) }
}
impl Styled for Text { fn __style(&mut self) -> &mut TextStyle { &mut self.style } }
impl Text {
    /// As large as fits: `text_auto_size_step_based`, `text_auto_size_by`.
    pub fn auto_size(mut self, sizes: *mut sys::kiln_text_auto_size) -> Self { self.options.auto_size = sizes; self }
    /// Asked for the colour at each drawing: a colour that moves does not run the content again.
    pub fn color_by(mut self, v: impl IntoCallback<sys::kiln_fn_to_color>) -> Self { put(&mut self.options.color_by, v.into_callback()); self }
}
element! {
    /// A place to write, with nothing drawn around it.
    TextField text_field(state: TextFieldState) |keep| {
        state: TextFieldState = state, style: TextStyle = TextStyle::new(), options: sys::kiln_basic_text_field_options = init(sys::kiln_basic_text_field_options_init) }
    |s| { s.options.text_style = s.keep.style(s.style.clone()); sys::kiln_basic_text_field(s.key, s.state.0, s.modifier.0, &s.options) }
}
impl Styled for TextField { fn __style(&mut self) -> &mut TextStyle { &mut self.style } }
impl TextField {
    pub fn enabled(mut self, on: bool) -> Self { self.options.enabled = on; self }
    pub fn read_only(mut self) -> Self { self.options.read_only = true; self }
    pub fn single_line(self) -> Self { self.line_limits(crate::text_field_line_limits_single_line()) }
    /// `text_field_line_limits_multi_line_with(min, max)`: as tall as its text, within these.
    pub fn line_limits(mut self, v: impl Into<crate::TextFieldLineLimits>) -> Self { self.options.line_limits = self.keep.built(v); self }
    pub fn cursor_color(self, c: Color) -> Self { self.cursor_brush(crate::brush_solid_color(c)) }
    pub fn cursor_brush(mut self, v: impl Handle<sys::kiln_brush>) -> Self { self.options.cursor_brush = v.hold(&mut self.keep); self }
    /// What changes or refuses the user's edits: `input_by`, `input_max_length` ...
    pub fn input_transformation(mut self, v: impl Handle<sys::kiln_input_transformation>) -> Self { self.options.input_transformation = v.hold(&mut self.keep); self }
    /// What is shown in place of the text: `output_by`.
    pub fn output_transformation(mut self, v: impl Handle<sys::kiln_output_transformation>) -> Self { self.options.output_transformation = v.hold(&mut self.keep); self }
    pub fn keyboard_options(mut self, v: impl Into<crate::KeyboardOptions>) -> Self { self.options.keyboard_options = self.keep.built(v); self }
    /// The keyboard's action key, or Enter in a single line; given the default action to call.
    pub fn on_keyboard_action(mut self, v: impl IntoCallback<sys::kiln_fn_fn>) -> Self { put(&mut self.options.on_keyboard_action, v.into_callback()); self }
    pub fn on_text_layout<R: Shown>(mut self, mut f: impl FnMut(&crate::TextLayout) -> R + 'static) -> Self {
        let c = move |l: *const sys::kiln_text_layout_result| f(&crate::TextLayout::of(l));
        put(&mut self.options.on_text_layout, c.into_callback());
        self
    }
    /// Draws around the text: given the field's inner part, which goes as the `content` of what is around it.
    /// [`crate::m3::text_field_decorator`] makes Material's.
    pub fn decorator(mut self, v: impl IntoCallback<sys::kiln_fn_fn>) -> Self { put(&mut self.options.decorator, v.into_callback()); self }
    pub fn interaction_source(mut self, v: impl Handle<sys::kiln_interaction_source>) -> Self { self.options.interaction_source = v.hold(&mut self.keep); self }
    pub fn scroll_state(mut self, v: ScrollState) -> Self { self.options.scroll_state = v.0; self }
    /// Misspelled words get a red line; a tap on one offers others.
    pub fn spell_check(mut self) -> Self { self.options.spell_check = true; self }
}

// --- Images and video -----------------------------------------------------------------------

element! {
    /// A picture of pixels, in its own size in px unless sized.
    Image image(bitmap: impl Handle<sys::kiln_image_bitmap>) |keep| {
        bitmap: *mut sys::kiln_image_bitmap = bitmap.hold(&mut keep), description: *const std::ffi::c_char = null(),
        options: sys::kiln_image_options = init(sys::kiln_image_options_init) }
    |s| sys::kiln_image(s.key, s.bitmap, s.description, s.modifier.0, &s.options)
}
macro_rules! pictures { ($($t:ident)*) => { $(impl $t {
    /// What a screen reader says for it; without one it is decoration.
    pub fn describe(mut self, d: &str) -> Self { self.description = self.keep.str(d); self }
    pub fn scale_to(mut self, s: impl Into<sys::kiln_content_scale>) -> Self { self.options.content_scale = s.into(); self }
    pub fn align_image(mut self, a: Alignment) -> Self { self.options.alignment = a.c(); self }
    pub fn image_alpha(mut self, a: f32) -> Self { self.options.alpha = a; self }
})* } }
pictures!(Image AsyncImage);

element! {
    /// An image loaded in the background: an https, content or file address, a path, or asset:///path.
    AsyncImage async_image(address: impl AsRef<str>) |keep| {
        address: *const std::ffi::c_char = keep.str(address), description: *const std::ffi::c_char = null(),
        options: sys::kiln_async_image_options = init(sys::kiln_async_image_options_init) }
    |s| sys::kiln_async_image(s.key, s.address, s.description, s.modifier.0, &s.options)
}
impl AsyncImage {
    /// A picture drawn while it loads.
    pub fn placeholder_image(mut self, b: impl Handle<sys::kiln_image_bitmap>) -> Self { self.options.placeholder = b.hold(&mut self.keep); self }
    /// A picture drawn when it cannot be loaded.
    pub fn error_image(mut self, b: impl Handle<sys::kiln_image_bitmap>) -> Self { self.options.error = b.hold(&mut self.keep); self }
    /// The largest circle in its middle.
    pub fn circle_crop(mut self) -> Self { self.options.circle_crop = true; self }
    /// Round corners in the picture itself, px of it.
    pub fn corner_radius(mut self, px: impl Num) -> Self { self.options.corner_radius = px.num(); self }
    /// Drawn while it loads.
    pub fn placeholder(mut self, c: Color) -> Self { self.options.placeholder_color = c; self }
    /// Drawn when it cannot be loaded.
    pub fn error(mut self, c: Color) -> Self { self.options.error_color = c; self }
    /// Fades in over `ms` when it was not in memory.
    pub fn crossfade(mut self, ms: i32) -> Self { self.options.crossfade_ms = ms; self }
    /// 0: loading, 1: loaded, 2: failed.
    pub fn on_state(mut self, f: impl FnMut(i32) + 'static) -> Self { put(&mut self.options.on_state, f.into_callback()); self }
}
/// An icon: one of [`icons`](crate::icons), or an SVG file of the app, [`svg!`](crate::svg).
#[derive(Clone, Copy)]
pub struct Icon(&'static str);
impl Icon {
    #[doc(hidden)]
    pub const fn new(zero_ended: &'static str) -> Self {
        assert!(!zero_ended.is_empty() && zero_ended.as_bytes()[zero_ended.len() - 1] == 0);
        Icon(zero_ended)
    }
    /// For the raw calls that take an image vector. It lasts as long as the app.
    pub fn vector(self) -> *const sys::kiln_image_vector { unsafe { sys::kiln_icon_vector(self.0.as_ptr().cast()) } }
}
/// An SVG file as an [`Icon`], the path as `include_str!` takes it: `const LOGO: Icon = svg!("../icons/logo.svg");`
#[macro_export]
macro_rules! svg { ($path:expr) => { $crate::Icon::new(concat!(include_str!($path), "\0")) }; }

element! {
    /// An icon in its own colours (black for [`icons`](crate::icons)) unless tinted, 24 dp unless
    /// sized. `m3::icon` takes the theme's colour.
    IconView icon(icon: Icon) |keep| { icon: Icon = icon, description: *const std::ffi::c_char = std::ptr::null(), tint: Color = UNSPECIFIED }
    |s| sys::kiln_icon(s.key, s.icon.0.as_ptr().cast(), s.description, s.modifier.0, s.tint)
}
impl IconView {
    pub fn tint(mut self, c: Color) -> Self { self.tint = c; self }
    /// What a screen reader says.
    pub fn describe(mut self, d: &str) -> Self { self.description = self.keep.str(d); self }
}
element! {
    /// An Android View: `factory(env, context)` returns a local reference to a new one.
    AndroidView android_view(factory: impl IntoCallback<sys::kiln_fn_view_factory>) |keep| {
        factory: sys::kiln_fn_view_factory = factory.into_callback(), options: sys::kiln_android_view_options = Default::default() }
    |s| sys::kiln_android_view(s.key, s.modifier.0, s.factory, &s.options)
}
element! {
    /// An Android View of a class with a (Context) constructor, such as "android.webkit.WebView".
    AndroidViewClass android_view_class(class_name: &str) |keep| {
        class: *const std::ffi::c_char = keep.str(class_name), options: sys::kiln_android_view_options = Default::default() }
    |s| sys::kiln_android_view_class(s.key, s.modifier.0, s.class, &s.options)
}
macro_rules! view { ($($t:ty),*) => { $(impl $t {
    /// `f(env, view)` after the View is made and after each time the content runs again.
    pub fn update(mut self, f: impl IntoCallback<sys::kiln_fn_view>) -> Self { put(&mut self.options.update, f.into_callback()); self }
    /// The View is kept with a reused lazy item and reset here.
    pub fn on_reset(mut self, f: impl IntoCallback<sys::kiln_fn_view>) -> Self { put(&mut self.options.on_reset, f.into_callback()); self }
    /// The View leaves for good.
    pub fn on_release(mut self, f: impl IntoCallback<sys::kiln_fn_view>) -> Self { put(&mut self.options.on_release, f.into_callback()); self }
    /// It is only looked at: touches go to what is behind it.
    pub fn ignores_touches(mut self) -> Self { self.options.ignores_touches = true; self }
})* } }
view!(AndroidView, AndroidViewClass);

// --- Animation ------------------------------------------------------------------------------


// --- Lazy lists: only the elements in view exist ----------------------------------------------

/// How a lazy grid's cross axis splits: so many slots, as many as fit at least so wide, or
/// slots of exactly that size (dp).
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Cells { Fixed(i32), Adaptive(f32), FixedSize(f32) }
impl Cells {
    fn c(self) -> sys::kiln_grid_cells {
        use sys::kiln_grid_cells_kind::*;
        match self {
            Cells::Fixed(count) => sys::kiln_grid_cells { kind: KILN_GRID_CELLS_FIXED, count, size: 0.0 },
            Cells::Adaptive(size) => sys::kiln_grid_cells { kind: KILN_GRID_CELLS_ADAPTIVE, count: 1, size },
            Cells::FixedSize(size) => sys::kiln_grid_cells { kind: KILN_GRID_CELLS_FIXED_SIZE, count: 1, size },
        }
    }
}
fn item_key(mut key: impl FnMut(i32) -> i64 + 'static) -> sys::kiln_fn_item_key { (move |i: i32| key_i64(key(i))).into_callback() }

/// The items of a lazy list.
pub struct Lazy(*mut sys::kiln_lazy);
impl Lazy {
    /// Items declared after this for which `kind(index)` is the same use each other's elements again.
    pub fn content_type<K: ToKey>(&self, mut kind: impl FnMut(i32) -> K + 'static) {
        unsafe { sys::kiln_lazy_content_type(self.0, (move |i: i32| kind(i).to_key()).into_callback()) }
    }
    pub fn item(&self, content: impl IntoCallback<sys::kiln_fn>) { unsafe { sys::kiln_lazy_item(self.0, null(), content.into_callback()) } }
    /// `count` items; `key(index)` gives each one's identity.
    pub fn items(&self, count: usize, key: impl FnMut(i32) -> i64 + 'static, content: impl IntoCallback<sys::kiln_fn_int>) {
        unsafe { sys::kiln_lazy_items(self.0, count as i32, item_key(key), content.into_callback()) }
    }
    /// An item that keeps its place and state among others by its key.
    pub fn item_keyed(&self, key: impl ToKey, content: impl IntoCallback<sys::kiln_fn>) { unsafe { sys::kiln_lazy_item(self.0, &key.to_key(), content.into_callback()) } }
    pub fn sticky_header_keyed(&self, key: impl ToKey, content: impl IntoCallback<sys::kiln_fn_int>) {
        unsafe { sys::kiln_lazy_sticky_header(self.0, &key.to_key(), content.into_callback()) }
    }
    /// Stays at the edge while the items after it scroll.
    pub fn sticky_header(&self, content: impl IntoCallback<sys::kiln_fn_int>) { unsafe { sys::kiln_lazy_sticky_header(self.0, null(), content.into_callback()) } }
}
/// The items of a lazy grid.
pub struct LazyGrid(*mut sys::kiln_lazy_grid);
impl LazyGrid {
    /// Items declared after this for which `kind(index)` is the same use each other's elements again.
    pub fn content_type<K: ToKey>(&self, mut kind: impl FnMut(i32) -> K + 'static) {
        unsafe { sys::kiln_lazy_grid_content_type(self.0, (move |i: i32| kind(i).to_key()).into_callback()) }
    }
    pub fn item(&self, content: impl IntoCallback<sys::kiln_fn>) { unsafe { sys::kiln_lazy_grid_item(self.0, null(), Default::default(), content.into_callback()) } }
    pub fn item_keyed(&self, key: impl ToKey, content: impl IntoCallback<sys::kiln_fn>) {
        unsafe { sys::kiln_lazy_grid_item(self.0, &key.to_key(), Default::default(), content.into_callback()) }
    }
    /// Across the whole line, and stays at the edge while the items after it scroll.
    pub fn sticky_header(&self, content: impl IntoCallback<sys::kiln_fn_int>) {
        unsafe { sys::kiln_lazy_grid_sticky_header(self.0, null(), content.into_callback()) }
    }
    pub fn sticky_header_keyed(&self, key: impl ToKey, content: impl IntoCallback<sys::kiln_fn_int>) {
        unsafe { sys::kiln_lazy_grid_sticky_header(self.0, &key.to_key(), content.into_callback()) }
    }
    /// An item across the whole line (a header).
    pub fn full_line_item(&self, content: impl IntoCallback<sys::kiln_fn>) {
        let span = |_: i32, _: i32, max_line_span: i32| max_line_span;
        unsafe { sys::kiln_lazy_grid_item(self.0, null(), span.into_callback(), content.into_callback()) }
    }
    /// `count` items; `key(index)` gives each one's identity.
    pub fn items(&self, count: usize, key: impl FnMut(i32) -> i64 + 'static, content: impl IntoCallback<sys::kiln_fn_int>) {
        unsafe { sys::kiln_lazy_grid_items(self.0, count as i32, item_key(key), Default::default(), content.into_callback()) }
    }
    /// Items with `span(index, max_current_line_span, max_line_span)` slots each.
    pub fn items_spanned(&self, count: usize, key: impl FnMut(i32) -> i64 + 'static, span: impl FnMut(i32, i32, i32) -> i32 + 'static,
                         content: impl IntoCallback<sys::kiln_fn_int>) {
        unsafe { sys::kiln_lazy_grid_items(self.0, count as i32, item_key(key), span.into_callback(), content.into_callback()) }
    }
}
/// The items of a staggered grid: each goes to the shortest lane.
pub struct StaggeredGrid(*mut sys::kiln_staggered_grid);
impl StaggeredGrid {
    /// Items declared after this for which `kind(index)` is the same use each other's elements again.
    pub fn content_type<K: ToKey>(&self, mut kind: impl FnMut(i32) -> K + 'static) {
        unsafe { sys::kiln_staggered_grid_content_type(self.0, (move |i: i32| kind(i).to_key()).into_callback()) }
    }
    pub fn item(&self, content: impl IntoCallback<sys::kiln_fn>) { unsafe { sys::kiln_staggered_grid_item(self.0, null(), false, content.into_callback()) } }
    pub fn item_keyed(&self, key: impl ToKey, content: impl IntoCallback<sys::kiln_fn>) {
        unsafe { sys::kiln_staggered_grid_item(self.0, &key.to_key(), false, content.into_callback()) }
    }
    /// An item across every lane (a header).
    pub fn full_line_item(&self, content: impl IntoCallback<sys::kiln_fn>) {
        unsafe { sys::kiln_staggered_grid_item(self.0, null(), true, content.into_callback()) }
    }
    /// `count` items; `key(index)` gives each one's identity.
    pub fn items(&self, count: usize, key: impl FnMut(i32) -> i64 + 'static, content: impl IntoCallback<sys::kiln_fn_int>) {
        unsafe { sys::kiln_staggered_grid_items(self.0, count as i32, item_key(key), Default::default(), content.into_callback()) }
    }
}

macro_rules! lazy { ($($(#[$doc:meta])* $name:ident $func:ident $(<$($g:ident),*>)? ($($a:ident: $at:ty),*) $c:ident $opt:ident $init:ident $scope:ident $cb:ident $state:ident;)*) => { $(
    element! {
        $(#[$doc])*
        $name $func($($a: $at,)* content: impl FnMut(&$scope) + 'static) |keep| {
            $($a: $at = $a,)* state: Option<$state> = None, options: sys::$opt = init(sys::$init),
            content: sys::$cb = { let mut content = content; (move |s| content(&$scope(s))).into_callback() } }
        |s| sys::$c(s.key, s.modifier.0, $(s.$a.c(),)* s.state.map_or(null_mut(), |s| s.0), &s.options, s.content)
    }
    impl $name {
        /// Where it is, to read and to move it by hand.
        pub fn state(mut self, state: $state) -> Self { self.state = Some(state); self }
        /// Space around the items, which scrolls with them.
        pub fn content_padding(mut self, all: impl Num) -> Self {
            let p = all.num();
            self.options.content_padding = sys::kiln_padding { start: p, top: p, end: p, bottom: p };
            self
        }
        pub fn content_padding_of(mut self, p: sys::kiln_padding) -> Self { self.options.content_padding = p; self }
        /// From the end, as a chat is.
        pub fn reversed(mut self) -> Self { self.options.reverse_layout = true; self }
        pub fn scrollable(mut self, by_touch: bool) -> Self { self.options.user_scroll_enabled = by_touch; self }
        /// How a fling goes on, instead of slowing down as the platform's do.
        pub fn fling_behavior(mut self, fling: impl Handle<sys::kiln_fling_behavior>) -> Self { self.options.fling_behavior = fling.hold(&mut self.keep); self }
        /// What happens at the ends, instead of the platform's stretch.
        pub fn overscroll(mut self, effect: impl Handle<sys::kiln_overscroll_effect>) -> Self { self.options.overscroll = effect.hold(&mut self.keep); self }
        /// Nothing happens at the ends.
        pub fn no_overscroll(mut self) -> Self { self.options.overscroll_enabled = false; self }
        /// How far beyond the ends items are kept ready (`lazy_cache_window`).
        pub fn cache_window(mut self, window: impl Handle<sys::kiln_lazy_layout_cache_window>) -> Self { self.options.cache_window = window.hold(&mut self.keep); self }
    }
)* } }
lazy! {
    /// A scrolling column of any number of items.
    LazyColumn lazy_column() kiln_lazy_column kiln_lazy_list_options kiln_lazy_list_options_init Lazy kiln_fn_lazy LazyListState;
    /// A scrolling row of any number of items.
    LazyRow lazy_row() kiln_lazy_row kiln_lazy_list_options kiln_lazy_list_options_init Lazy kiln_fn_lazy LazyListState;
    /// A grid that scrolls down.
    LazyGridView lazy_grid(columns: Cells) kiln_lazy_vertical_grid kiln_lazy_grid_options kiln_lazy_grid_options_init LazyGrid kiln_fn_lazy_grid LazyGridState;
    /// A grid that scrolls sideways.
    LazyGridRow lazy_grid_row(rows: Cells) kiln_lazy_horizontal_grid kiln_lazy_grid_options kiln_lazy_grid_options_init LazyGrid kiln_fn_lazy_grid LazyGridState;
    /// A grid that scrolls down, whose items have heights of their own.
    StaggeredGridView staggered_grid(columns: Cells) kiln_vertical_staggered_grid kiln_staggered_grid_options kiln_staggered_grid_options_init StaggeredGrid kiln_fn_staggered_grid StaggeredGridState;
    /// The same, sideways.
    StaggeredGridRow staggered_grid_row(rows: Cells) kiln_horizontal_staggered_grid kiln_staggered_grid_options kiln_staggered_grid_options_init StaggeredGrid kiln_fn_staggered_grid StaggeredGridState;
}
macro_rules! lazy_gap { ($($t:ty: |$o:ident, $g:ident| $set:block;)*) => { $(impl $t {
    /// Space between the items, dp.
    pub fn gap(mut self, dp: impl Num) -> Self { let ($o, $g) = (&mut self.options, dp.num()); $set; self }
})* } }
lazy_gap! {
    LazyColumn: |o, g| { o.has_arrangement = true; o.arrangement = Arrange::Gap(g).c(); };
    LazyRow: |o, g| { o.has_arrangement = true; o.arrangement = Arrange::Gap(g).c(); };
    LazyGridView: |o, g| { o.main_axis_arrangement = Arrange::Gap(g).c(); o.cross_axis_arrangement = Arrange::Gap(g).c(); };
    LazyGridRow: |o, g| { o.main_axis_arrangement = Arrange::Gap(g).c(); o.cross_axis_arrangement = Arrange::Gap(g).c(); };
    StaggeredGridView: |o, g| { o.main_axis_item_spacing = g; o.cross_axis_arrangement = Arrange::Gap(g).c(); };
    StaggeredGridRow: |o, g| { o.main_axis_item_spacing = g; o.cross_axis_arrangement = Arrange::Gap(g).c(); };
}
macro_rules! lazy_arrange { ($($t:ident)*; $($g:ident)*; $($s:ident)*) => {
    $(impl $t {
        /// How the items share the length while they do not fill it.
        pub fn arrange(mut self, a: Arrange) -> Self { self.options.has_arrangement = true; self.options.arrangement = a.c(); self }
    })*
    $(impl $g {
        /// The lines along the way it scrolls, and the slots across.
        pub fn arrange(mut self, along: Arrange, across: Arrange) -> Self {
            self.options.main_axis_arrangement = along.c();
            self.options.cross_axis_arrangement = across.c();
            self
        }
    })*
    $(impl $s {
        /// How the lanes share the space across.
        pub fn arrange(mut self, across: Arrange) -> Self { self.options.cross_axis_arrangement = across.c(); self }
    })*
} }
lazy_arrange! { LazyColumn LazyRow; LazyGridView LazyGridRow; StaggeredGridView StaggeredGridRow }
impl LazyColumn { pub fn align_items(mut self, a: Align) -> Self { self.options.alignment = a.c(); self } }
impl LazyRow { pub fn align_items(mut self, a: Align) -> Self { self.options.alignment = a.c(); self } }

/// An enum of kiln.h in the names of Rust.
macro_rules! named { ($($n:ident $c:ident { $($v:ident $k:ident),* })*) => { $(
    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    pub enum $n { $($v),* }
    impl From<$n> for sys::$c { fn from(v: $n) -> Self { match v { $($n::$v => sys::$c::$k),* } } }
    impl PartialEq<$n> for sys::$c { fn eq(&self, other: &$n) -> bool { *self == sys::$c::from(*other) } }
)* } }
named! {
    TextAlign kiln_text_align { Unspecified KILN_TEXT_ALIGN_UNSPECIFIED, Left KILN_TEXT_ALIGN_LEFT, Right KILN_TEXT_ALIGN_RIGHT, Center KILN_TEXT_ALIGN_CENTER, Justify KILN_TEXT_ALIGN_JUSTIFY, Start KILN_TEXT_ALIGN_START, End KILN_TEXT_ALIGN_END }
    TextOverflow kiln_text_overflow { Clip KILN_TEXT_OVERFLOW_CLIP, Ellipsis KILN_TEXT_OVERFLOW_ELLIPSIS, Visible KILN_TEXT_OVERFLOW_VISIBLE, StartEllipsis KILN_TEXT_OVERFLOW_START_ELLIPSIS, MiddleEllipsis KILN_TEXT_OVERFLOW_MIDDLE_ELLIPSIS }
    TextDecoration kiln_text_decoration { Unset KILN_TEXT_DECORATION_UNSET, None KILN_TEXT_DECORATION_NONE, Underline KILN_TEXT_DECORATION_UNDERLINE, LineThrough KILN_TEXT_DECORATION_LINE_THROUGH, Both KILN_TEXT_DECORATION_BOTH }
    MutatePriority kiln_mutate_priority { Default KILN_MUTATE_PRIORITY_DEFAULT, UserInput KILN_MUTATE_PRIORITY_USER_INPUT, PreventUserInput KILN_MUTATE_PRIORITY_PREVENT_USER_INPUT }
    WindowInsetsType kiln_window_insets_type { None KILN_INSETS_NONE, SystemBars KILN_INSETS_SYSTEM_BARS, StatusBars KILN_INSETS_STATUS_BARS, NavigationBars KILN_INSETS_NAVIGATION_BARS, CaptionBar KILN_INSETS_CAPTION_BAR, Ime KILN_INSETS_IME, DisplayCutout KILN_INSETS_DISPLAY_CUTOUT, SafeDrawing KILN_INSETS_SAFE_DRAWING, SafeGestures KILN_INSETS_SAFE_GESTURES, SafeContent KILN_INSETS_SAFE_CONTENT, SystemGestures KILN_INSETS_SYSTEM_GESTURES, MandatorySystemGestures KILN_INSETS_MANDATORY_SYSTEM_GESTURES, TappableElement KILN_INSETS_TAPPABLE_ELEMENT, Waterfall KILN_INSETS_WATERFALL }
    PlaceholderAlign kiln_placeholder_vertical_align { AboveBaseline KILN_PLACEHOLDER_ABOVE_BASELINE, Top KILN_PLACEHOLDER_TOP, Bottom KILN_PLACEHOLDER_BOTTOM, Center KILN_PLACEHOLDER_CENTER, TextTop KILN_PLACEHOLDER_TEXT_TOP, TextBottom KILN_PLACEHOLDER_TEXT_BOTTOM, TextCenter KILN_PLACEHOLDER_TEXT_CENTER }
    ContentScale kiln_content_scale { Fit KILN_CONTENT_SCALE_FIT, Crop KILN_CONTENT_SCALE_CROP, FillHeight KILN_CONTENT_SCALE_FILL_HEIGHT, FillWidth KILN_CONTENT_SCALE_FILL_WIDTH, Inside KILN_CONTENT_SCALE_INSIDE, None KILN_CONTENT_SCALE_NONE, FillBounds KILN_CONTENT_SCALE_FILL_BOUNDS }
    AlarmKind kiln_alarm_kind { ExactWhileIdle KILN_ALARM_EXACT_WHILE_IDLE, Exact KILN_ALARM_EXACT, AlarmClock KILN_ALARM_ALARM_CLOCK, Inexact KILN_ALARM_INEXACT, InexactWhileIdle KILN_ALARM_INEXACT_WHILE_IDLE, Window KILN_ALARM_WINDOW }
}
