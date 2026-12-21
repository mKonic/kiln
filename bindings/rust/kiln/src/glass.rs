//! Glass: controls that float over the content as pieces of glass (docs/glass.md). For the `glass`
//! feature of this crate:
//!
//! ```toml
//! kiln = { path = "...", features = ["glass"] }
//! ```
//!
//! ```ignore
//! glass::button().tint(ACCENT).label("Save").on_click(move || save());
//! ```
//!
//! All controls show the value they are given and report what the user asks for. What is not here
//! is in [`crate::glass_api`], every function of kiln_glass.h.

use crate::elements::{init, put, Arrange, Color, Num};
use crate::{glass_api as api, sys, Chain, Icon, IntoCallback, __kiln_element as element};
use std::fmt::Display;
use std::ops::{Deref, DerefMut, RangeInclusive};
use std::ptr::{null, null_mut};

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
    pub fn get(&self) -> sys::kiln_color { api::InkMethods::get(self.0) }
}
#[track_caller]
pub fn remember_ink(style: Style) -> Ink { Ink(api::remember_ink(&style.c())) }

/// Glass drawn behind an element's content: after the settings that size it.
pub trait Glass: Chain {
    #[track_caller]
    fn glass(self, style: Style, corners: Corners) -> Self {
        let (shape, key) = (corners.c(), crate::here());
        let c = style.c();
        self.__c(|m| unsafe { sys::kiln_glass_glass(key, m, &c, &shape) }.cast_mut())
    }
    /// The same; `ink` learns what is behind it.
    #[track_caller]
    fn glass_with_ink(self, style: Style, corners: Corners, ink: Ink) -> Self {
        let (shape, key) = (corners.c(), crate::here());
        let c = style.c();
        self.__c(|m| unsafe { sys::kiln_glass_glass_source(key, m, &c, &shape, null_mut(), ink.0) }.cast_mut())
    }
    /// Draws the glass inside it together: much faster than each on its own, and pieces closer
    /// than `spacing` dp flow into one another (0: never).
    #[track_caller]
    fn glass_group(self, spacing: impl Num) -> Self {
        let key = crate::here();
        self.__c(|m| unsafe { sys::kiln_glass_group(key, m, spacing.num()) }.cast_mut())
    }
}
impl<T: Chain> Glass for T {}

/// The glass of a control.
pub trait Glassy: Sized {
    #[doc(hidden)]
    fn __glass(&mut self) -> &mut Style;
    /// All of a style's settings, in place of those so far.
    fn style(mut self, s: Style) -> Self { *self.__glass() = s; self }
    fn look(mut self, look: Look) -> Self { self.__glass().look = Some(look); self }
    /// Coloured glass, for the one action that matters most.
    fn tint(mut self, c: Color) -> Self { self.__glass().tint = c; self }
}
macro_rules! glassy { ($($t:ty),*) => { $(impl Glassy for $t { fn __glass(&mut self) -> &mut Style { &mut self.style } })* } }
glassy!(Button, ButtonGroup, TabBar, Menu, Sheet);
macro_rules! content { ($($t:ty),*) => { $(impl $t {
    pub fn content(mut self, f: impl IntoCallback<sys::kiln_fn>) -> Self { put(&mut self.content, f.into_callback()); self }
})* } }
content!(Theme, Accent, Button, ButtonGroup, Toolbar, Menu, Sheet);

element! {
    /// The look of all glass in its content.
    Theme theme(look: Look) |keep| { look: Look = look, dark: sys::kiln_opt_bool = Default::default(), strength: f32 = 0.0, content: sys::kiln_fn = Default::default() }
    |s| sys::kiln_glass_theme(s.key, &s.look.0, s.dark, s.strength, s.content)
}
impl Theme {
    /// Dark or light glass, whatever the system shows.
    pub fn dark(mut self, on: bool) -> Self { self.dark = sys::kiln_opt_bool { set: true, value: on }; self }
    /// From 0, the look as it is, through frosted at a half to 1, not see-through: a setting for
    /// the app's users.
    pub fn strength(mut self, s: impl Num) -> Self { self.strength = s.num(); self }
}
element! {
    /// The colour of what is chosen or on, in its content.
    Accent accent(color: Color) |keep| { color: Color = color, content: sys::kiln_fn = Default::default() }
    |s| sys::kiln_glass_local_accent_provide(s.key, s.color, s.content)
}
/// The colour to draw with inside a part: what reads on its glass.
#[track_caller]
pub fn content_color() -> Color { api::local_content_color_current() }

element! {
    /// Text in [`content_color`].
    Text text(text: impl Display) |keep| { text: *const std::ffi::c_char = keep.str(text.to_string()), size: f32 = 16.0, bold: bool = false }
    |s| sys::kiln_glass_text(s.key, s.text, s.size, s.bold, s.modifier.raw())
}
impl Text {
    pub fn font_size(mut self, sp: impl Num) -> Self { self.size = sp.num(); self }
    pub fn bold(mut self) -> Self { self.bold = true; self }
}
element! {
    /// At least 48 dp each way. Inside a [`button_group`] it has no glass of its own.
    Button button() |keep| {
        on_click: sys::kiln_fn = Default::default(), style: Style = Style::new().interactive(), corners: Corners = Corners::Pill,
        options: sys::kiln_glass_button_options = init(sys::kiln_glass_button_options_init), content: sys::kiln_fn = Default::default() }
    |s| {
        let (style, shape) = (s.style.c(), s.corners.c());
        s.options.style = &style;
        s.options.shape = &shape;
        sys::kiln_glass_button(s.key, s.on_click, s.content, s.modifier.raw(), &s.options)
    }
}
impl Button {
    pub fn on_click(mut self, f: impl FnMut() + 'static) -> Self { put(&mut self.on_click, f.into_callback()); self }
    /// A text as its content.
    pub fn label(self, text: impl Display) -> Self {
        let words = text.to_string();
        self.content(move || crate::glass::text(&words).bold())
    }
    /// An icon as its content.
    pub fn icon(self, i: Icon) -> Self { self.content(move || crate::icon(i).tint(content_color())) }
    /// What a screen reader says, for a button without text.
    pub fn describe(mut self, d: &str) -> Self { self.options.label = self.keep.str(d); self }
    pub fn enabled(mut self, on: bool) -> Self { self.options.enabled = on; self }
    pub fn corners(mut self, c: Corners) -> Self { self.corners = c; self }
}
element! {
    /// Buttons side by side on one piece of glass.
    ButtonGroup button_group() |keep| { style: Style = Style::new(), content: sys::kiln_fn = Default::default() }
    |s| { let style = s.style.c(); sys::kiln_glass_button_group(s.key, s.content, s.modifier.raw(), &style) }
}
element! {
    /// A row of buttons and groups over the top or bottom of a screen, apart unless set.
    Toolbar toolbar() |keep| { arrange: Arrange = Arrange::SpaceBetween, content: sys::kiln_fn = Default::default() }
    |s| sys::kiln_glass_toolbar(s.key, s.content, s.modifier.raw(), s.arrange.c())
}
impl Toolbar { pub fn arrange(mut self, a: Arrange) -> Self { self.arrange = a; self } }

/// An icon where glass draws one in its own colour: `Tab::new("Home", icons::HOME)`.
impl IntoCallback<sys::kiln_glass_fn_color> for Icon {
    fn into_callback(self) -> sys::kiln_glass_fn_color { (move |c: Color| crate::icon(self).tint(c)).into_callback() }
}
/// The tabs of a [`tab_bar`]: each a label, and its icon or what draws one in the colour given.
pub struct Tab { label: String, icon: sys::kiln_glass_fn_color }
impl Tab {
    pub fn new(label: &str, icon: impl IntoCallback<sys::kiln_glass_fn_color>) -> Self { Tab { label: label.into(), icon: icon.into_callback() } }
}
element! {
    /// The chosen tab's mark lifts into a drop of glass while it moves and can be dragged along.
    TabBar tab_bar(selected: usize, tabs: Vec<Tab>) |keep| {
        selected: i32 = selected as i32, on_select: sys::kiln_fn_int = Default::default(), style: Style = Style::new(),
        tabs: Vec<sys::kiln_glass_tab> = tabs.into_iter().map(|t| {
            let mut c = init(sys::kiln_glass_tab_init);
            c.label = keep.str(&t.label);
            c.icon = t.icon;
            c
        }).collect() }
    |s| { let style = s.style.c(); sys::kiln_glass_tab_bar(s.key, s.selected, s.on_select, s.tabs.as_ptr(), s.tabs.len(), s.modifier.raw(), &style) }
}
impl TabBar { pub fn on_select(mut self, f: impl FnMut(i32) + 'static) -> Self { put(&mut self.on_select, f.into_callback()); self } }

element! {
    Switch switch(checked: bool) |keep| { checked: bool = checked, on_change: sys::kiln_fn_bool = Default::default(), enabled: bool = true }
    |s| sys::kiln_glass_switch(s.key, s.checked, s.on_change, s.modifier.raw(), s.enabled)
}
impl Switch {
    pub fn on_change(mut self, f: impl FnMut(bool) + 'static) -> Self { put(&mut self.on_change, f.into_callback()); self }
    pub fn enabled(mut self, on: bool) -> Self { self.enabled = on; self }
}
element! {
    /// From 0 to 1, unless set.
    Slider slider(value: f32) |keep| { value: f32 = value, on_change: sys::kiln_fn_float = Default::default(), options: sys::kiln_glass_slider_options = init(sys::kiln_glass_slider_options_init) }
    |s| sys::kiln_glass_slider(s.key, s.value, s.on_change, s.modifier.raw(), &s.options)
}
impl Slider {
    pub fn on_change(mut self, f: impl FnMut(f32) + 'static) -> Self { put(&mut self.on_change, f.into_callback()); self }
    /// The finger left it.
    pub fn on_change_finished(mut self, f: impl FnMut() + 'static) -> Self { put(&mut self.options.on_value_change_finished, f.into_callback()); self }
    pub fn range(mut self, r: RangeInclusive<f32>) -> Self { (self.options.start, self.options.end) = (*r.start(), *r.end()); self }
    pub fn enabled(mut self, on: bool) -> Self { self.options.enabled = on; self }
}
element! {
    /// `anchor` (a [`button`]) turns into the menu while `expanded`, and back.
    Menu menu(expanded: bool, anchor: impl IntoCallback<sys::kiln_fn>) |keep| {
        expanded: bool = expanded, anchor: sys::kiln_fn = anchor.into_callback(), on_dismiss: sys::kiln_fn = Default::default(), style: Style = Style::new(),
        options: sys::kiln_glass_menu_options = init(sys::kiln_glass_menu_options_init), content: sys::kiln_fn = Default::default() }
    |s| {
        let style = s.style.c();
        s.options.style = &style;
        sys::kiln_glass_menu(s.key, s.expanded, s.on_dismiss, s.anchor, s.content, s.modifier.raw(), &s.options)
    }
}
impl Menu {
    /// A press outside it, back, or a chosen item.
    pub fn on_dismiss(mut self, f: impl FnMut() + 'static) -> Self { put(&mut self.on_dismiss, f.into_callback()); self }
    pub fn menu_width(mut self, dp: impl Num) -> Self { self.options.width = dp.num(); self }
    pub fn corner(mut self, dp: impl Num) -> Self { self.options.corner = dp.num(); self }
}
element! {
    /// Closes the menu once clicked.
    MenuItem menu_item(text: impl Display) |keep| {
        text: *const std::ffi::c_char = keep.str(text.to_string()), on_click: sys::kiln_fn = Default::default(), icon: sys::kiln_glass_fn_color = Default::default(),
        destructive: bool = false, enabled: bool = true }
    |s| sys::kiln_glass_menu_item(s.key, s.text, s.on_click, s.icon, s.destructive, s.enabled)
}
impl MenuItem {
    pub fn on_click(mut self, f: impl FnMut() + 'static) -> Self { put(&mut self.on_click, f.into_callback()); self }
    /// An icon, or what draws one in the colour given.
    pub fn icon(mut self, f: impl IntoCallback<sys::kiln_glass_fn_color>) -> Self { put(&mut self.icon, f.into_callback()); self }
    /// Red: it takes something away.
    pub fn destructive(mut self) -> Self { self.destructive = true; self }
    pub fn enabled(mut self, on: bool) -> Self { self.enabled = on; self }
}
element! {
    /// A panel from the bottom, over a dimmed app. Dragging it down, a press outside it and back
    /// ask to dismiss it.
    Sheet sheet(visible: bool) |keep| {
        visible: bool = visible, on_dismiss: sys::kiln_fn = Default::default(), style: Style = Style::new(),
        options: sys::kiln_glass_sheet_options = init(sys::kiln_glass_sheet_options_init), content: sys::kiln_fn = Default::default() }
    |s| {
        let style = s.style.c();
        s.options.style = &style;
        sys::kiln_glass_sheet(s.key, s.visible, s.on_dismiss, s.content, &s.options)
    }
}
impl Sheet {
    pub fn on_dismiss(mut self, f: impl FnMut() + 'static) -> Self { put(&mut self.on_dismiss, f.into_callback()); self }
    pub fn corner(mut self, dp: impl Num) -> Self { self.options.corner = dp.num(); self }
}
