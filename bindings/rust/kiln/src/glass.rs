//! Glass: controls that float over the content as pieces of glass (docs/glass.md). For the `glass`
//! feature of this crate:
//!
//! ```toml
//! kiln = { path = "...", features = ["glass"] }
//! ```
//!
//! All controls show the value they are given and report what the user asks for. What is not here
//! is in [`crate::glass_api`], every function of kiln_glass.h.

use crate::{glass_api as api, sys, CStrBuf, IntoCallback, Modifier};
use std::ops::{Deref, DerefMut};
use std::ptr::null;

/// What glass looks like, in numbers (`edge`, `bend`, `blur`, ...: GlassLook in Glass.h). Start
/// from one and change what you like: `let mut look = Look::clear(); look.edge = 20.0;`
#[derive(Clone, Copy)]
pub struct Look(sys::kiln_glass_look);
impl Look {
    /// Clear, with a gentle edge that keeps what is behind readable.
    #[track_caller]
    pub fn clear() -> Self { Look(api::look_clear()) }
    /// Clear, with a rim that curls like a thick drop's: for small things without text.
    #[track_caller]
    pub fn r#drop() -> Self { Look(api::look_drop()) }
    /// Clear, softened a little so that text on it has less to compete with.
    #[track_caller]
    pub fn soft() -> Self { Look(api::look_soft()) }
    /// Blurred and evened out: black (dark: white) text on it is readable over anything.
    #[track_caller]
    pub fn frosted(dark: bool) -> Self { Look(api::look_frosted(dark)) }
}
impl Default for Look { fn default() -> Self { Look::clear() } }
impl Deref for Look { type Target = sys::kiln_glass_look; fn deref(&self) -> &Self::Target { &self.0 } }
impl DerefMut for Look { fn deref_mut(&mut self) -> &mut Self::Target { &mut self.0 } }

/// One piece's look, colour and touch response.
#[derive(Clone, Copy)]
pub struct Style {
    /// None: the look of the theme.
    pub look: Option<Look>,
    /// 0: none.
    pub tint: sys::kiln_color,
    /// Grows, follows the finger a little and lights up under it.
    pub interactive: bool,
    /// A piece that turns invisible or visible fades.
    pub visible: bool,
}
impl Default for Style { fn default() -> Self { Style { look: None, tint: 0, interactive: false, visible: true } } }
impl Style {
    pub fn new() -> Self { Style::default() }
    /// Glass that is not there.
    pub fn none() -> Self { Style { visible: false, ..Style::default() } }
    pub fn look(self, look: Look) -> Self { Style { look: Some(look), ..self } }
    /// Coloured glass, for the one action that matters most.
    pub fn tint(self, color: sys::kiln_color) -> Self { Style { tint: color, ..self } }
    pub fn interactive(self) -> Self { Style { interactive: true, ..self } }

    // Valid while self is. (Not a closure to call with it: a control's key is its caller's line,
    // which a closure hides.)
    fn c(&self) -> sys::kiln_glass_style {
        let mut c: sys::kiln_glass_style = Default::default();
        unsafe { sys::kiln_glass_style_init(&mut c) };
        c.look = self.look.as_ref().map_or(null(), |l| &l.0);
        if self.tint != 0 { c.tint = self.tint; }
        c.interactive = self.interactive;
        c.visible = self.visible;
        c
    }
}

/// The corners of a piece.
#[derive(Clone, Copy)]
pub enum Corners {
    /// Round ends.
    Pill,
    /// Every corner's radius, dp.
    Rounded(f32),
    /// top start, top end, bottom end, bottom start.
    Each(f32, f32, f32, f32),
}
impl Corners {
    fn c(self) -> sys::kiln_corner_shape {
        let mut c: sys::kiln_corner_shape = Default::default();
        unsafe { sys::kiln_corner_shape_init(&mut c) };
        let (a, b, d, e) = match self {
            Corners::Pill => { c.percent = 50.0; return c; }
            Corners::Rounded(r) => (r, r, r, r),
            Corners::Each(a, b, d, e) => (a, b, d, e),
        };
        (c.top_start, c.top_end, c.bottom_end, c.bottom_start) = (a, b, d, e);
        c
    }
}

/// Black or white, whichever reads on the glass over what is behind it now.
#[derive(Clone, Copy)]
pub struct Ink(*mut sys::kiln_glass_ink);
impl Ink {
    /// Content that asks runs again when it changes.
    pub fn get(&self) -> sys::kiln_color { api::ink_get(self.0) }
}
#[track_caller]
pub fn remember_ink(style: &Style) -> Ink { Ink(api::remember_ink(&style.c())) }

/// Glass drawn behind an element's content: after the modifiers that size it.
pub trait GlassModifier {
    fn glass(self, style: &Style, corners: Corners) -> Self;
    /// The same; `ink` learns what is behind it.
    fn glass_with_ink(self, style: &Style, corners: Corners, ink: Ink) -> Self;
    /// Draws the glass inside it together: much faster than each on its own, and pieces closer
    /// than `spacing` dp flow into one another.
    fn glass_group(self, spacing: f32) -> Self;
}
impl GlassModifier for Modifier {
    #[track_caller]
    fn glass(self, style: &Style, corners: Corners) -> Self {
        let shape = corners.c();
        Modifier(api::glass(self, &style.c(), &shape).cast_mut())
    }
    #[track_caller]
    fn glass_with_ink(self, style: &Style, corners: Corners, ink: Ink) -> Self {
        let shape = corners.c();
        Modifier(api::glass_source(self, &style.c(), &shape, std::ptr::null_mut(), ink.0).cast_mut())
    }
    #[track_caller]
    fn glass_group(self, spacing: f32) -> Self { Modifier(api::group(self, spacing).cast_mut()) }
}

/// The look of all glass in `content`. `dark` None follows the system. `strength` goes from 0, the
/// look as it is, through frosted at a half to 1, not see-through: a setting for the app's users.
#[track_caller]
pub fn theme(look: Look, dark: Option<bool>, strength: f32, content: impl FnMut() + 'static) {
    let d = sys::kiln_opt_bool { set: dark.is_some(), value: dark.unwrap_or(false) };
    api::theme(&look.0, d, strength, content);
}
/// The colour of what is chosen or on, in `content`.
#[track_caller]
pub fn accent(color: sys::kiln_color, content: impl FnMut() + 'static) { api::local_accent_provide(color, content) }
/// The colour to draw with inside a part: what reads on its glass.
#[track_caller]
pub fn content_color() -> sys::kiln_color { api::local_content_color_current() }

/// Text in [`content_color`].
#[track_caller]
pub fn text(text: &str, size: f32, bold: bool, modifier: Modifier) { api::text(text, size, bold, modifier) }

pub struct ButtonOptions {
    pub style: Style,
    pub corners: Corners,
    pub enabled: bool,
    /// What accessibility reads, for a button without text.
    pub label: String,
}
impl Default for ButtonOptions {
    fn default() -> Self { ButtonOptions { style: Style::new().interactive(), corners: Corners::Pill, enabled: true, label: String::new() } }
}
/// At least 48 dp each way. Inside a [`button_group`] it has no glass of its own.
#[track_caller]
pub fn button(on_click: impl FnMut() + 'static, modifier: Modifier, options: &ButtonOptions, content: impl FnMut() + 'static) {
    let (shape, label) = (options.corners.c(), CStrBuf::new(&options.label));
    let s = options.style.c();
    let mut c: sys::kiln_glass_button_options = Default::default();
    unsafe { sys::kiln_glass_button_options_init(&mut c) };
    c.style = &s;
    c.shape = &shape;
    c.enabled = options.enabled;
    c.label = label.ptr();
    api::button(on_click, content, modifier, &c);
}
/// Buttons side by side on one piece of glass.
#[track_caller]
pub fn button_group(modifier: Modifier, style: &Style, content: impl FnMut() + 'static) {
    api::button_group(content, modifier, &style.c())
}
/// A row of buttons and groups over the top or bottom of a screen. `arrangement` None: apart.
#[track_caller]
pub fn toolbar(modifier: Modifier, arrangement: Option<sys::kiln_arrangement>, content: impl FnMut() + 'static) {
    let apart = sys::kiln_arrangement { kind: sys::kiln_arrangement_kind::KILN_ARRANGE_SPACE_BETWEEN, spacing: 0.0, align_bias: f32::NAN };
    api::toolbar(content, modifier, arrangement.unwrap_or(apart))
}

/// A tab: its label, and what draws its icon in the colour given, about 24 dp.
pub struct Tab { label: String, icon: sys::kiln_glass_fn_color }
impl Tab {
    pub fn new(label: &str, icon: impl FnMut(sys::kiln_color) + 'static) -> Self { Tab { label: label.into(), icon: icon.into_callback() } }
}
/// The chosen tab's mark lifts into a drop of glass while it moves and can be dragged along.
#[track_caller]
pub fn tab_bar(selected: usize, on_select: impl FnMut(i32) + 'static, tabs: Vec<Tab>, modifier: Modifier, style: &Style) {
    let labels: Vec<_> = tabs.iter().map(|t| CStrBuf::new(&t.label)).collect();
    let tabs: Vec<_> = tabs.into_iter().zip(&labels).map(|(t, label)| {
        let mut c: sys::kiln_glass_tab = Default::default();
        unsafe { sys::kiln_glass_tab_init(&mut c) };
        c.label = label.ptr();
        c.icon = t.icon;
        c
    }).collect();
    api::tab_bar(selected as i32, on_select, &tabs, modifier, &style.c())
}

#[track_caller]
pub fn switch(checked: bool, on_change: impl FnMut(bool) + 'static, modifier: Modifier, enabled: bool) {
    api::r#switch(checked, on_change, modifier, enabled)
}
#[track_caller]
pub fn slider(value: f32, on_change: impl FnMut(f32) + 'static, modifier: Modifier, range: std::ops::RangeInclusive<f32>) {
    let mut c: sys::kiln_glass_slider_options = Default::default();
    unsafe { sys::kiln_glass_slider_options_init(&mut c) };
    (c.start, c.end) = (*range.start(), *range.end());
    api::slider(value, on_change, modifier, &c)
}

/// `anchor` (a [`button`]) turns into the menu while `expanded`, and back.
#[track_caller]
pub fn menu(expanded: bool, on_dismiss: impl FnMut() + 'static, modifier: Modifier, style: &Style, width: f32,
            anchor: impl FnMut() + 'static, content: impl FnMut() + 'static) {
    let s = style.c();
    let mut c: sys::kiln_glass_menu_options = Default::default();
    unsafe { sys::kiln_glass_menu_options_init(&mut c) };
    c.style = &s;
    c.width = width;
    api::menu(expanded, on_dismiss, anchor, content, modifier, &c)
}
/// Closes the menu once clicked.
#[track_caller]
pub fn menu_item(text: &str, destructive: bool, on_click: impl FnMut() + 'static, icon: impl FnMut(sys::kiln_color) + 'static) {
    api::menu_item(text, on_click, icon, destructive, true)
}
/// A panel from the bottom, over a dimmed app. Dragging it down, a press outside it and back ask
/// to dismiss it.
#[track_caller]
pub fn sheet(visible: bool, on_dismiss: impl FnMut() + 'static, style: &Style, content: impl FnMut() + 'static) {
    let s = style.c();
    let mut c: sys::kiln_glass_sheet_options = Default::default();
    unsafe { sys::kiln_glass_sheet_options_init(&mut c) };
    c.style = &s;
    api::sheet(visible, on_dismiss, content, &c)
}
