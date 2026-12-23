//! Material 3: every component as an element (generated from kiln_m3.h into [`crate::material3`]),
//! and what makes the common ones shorter.
//!
//! ```ignore
//! m3::theme().content(move || {
//!     m3::scaffold().top_bar(|| m3::top_app_bar(|| m3::text("Notes"))).content(move |p| {
//!         column().padding_of(p).content(move || m3::button().label("Add").on_click(move || add()))
//!     })
//! });
//! ```
pub use crate::material3::*;
use crate::elements::{init, put, Styled, TextStyle};
use crate::{sys, Color, IntoCallback, __kiln_element as element};
use std::fmt::Display;

element! {
    /// Material's colours, text styles and shapes for what it holds: the light colours, unless set.
    Theme theme() |keep| { dark: bool = false, scheme: Option<sys::kiln_m3_color_scheme> = None, content: sys::kiln_fn = Default::default() }
    |s| {
        let scheme = s.scheme.unwrap_or_else(|| {
            let mut c = init(sys::kiln_m3_color_scheme_init);
            if s.dark { sys::kiln_m3_dark_color_scheme(s.key, Default::default(), &mut c) } else { sys::kiln_m3_light_color_scheme(s.key, Default::default(), &mut c) }
            c
        });
        let mut args = init(sys::kiln_m3_material_theme_args_init);
        args.color_scheme = &scheme;
        sys::kiln_m3_material_theme(s.key, &args, s.content);
    }
}
impl Theme {
    pub fn dark(mut self, on: bool) -> Self { self.dark = on; self }
    pub fn colors(mut self, scheme: sys::kiln_m3_color_scheme) -> Self { self.scheme = Some(scheme); self }
    pub fn content(mut self, f: impl IntoCallback<sys::kiln_fn>) -> Self { put(&mut self.content, f.into_callback()); self }
}

/// The theme's colours here.
#[track_caller]
pub fn colors() -> sys::kiln_m3_color_scheme { material_theme_color_scheme() }
/// The theme's text styles here: `m3::text("Title").style(m3::typography().headline_medium)`.
#[track_caller]
pub fn typography() -> sys::kiln_m3_typography { material_theme_typography() }
/// The theme's shapes here.
#[track_caller]
pub fn shapes() -> sys::kiln_m3_shapes { material_theme_shapes() }

/// A text as the content of what holds one.
macro_rules! label { ($($t:ident),* $(,)?) => { $(impl $t {
    pub fn label(self, text: impl Display) -> Self {
        let words = text.to_string();
        self.content(move || crate::m3::text(&words))
    }
})* } }
label!(Button, ElevatedButton, FilledTonalButton, OutlinedButton, TextButton, Fab, SmallFab, LargeFab);

element! {
    /// An icon in the colour of the text around it, 24 dp unless sized: `m3::icon(icons::SEARCH)`.
    IconView icon(icon: crate::Icon) |keep| { icon: crate::Icon = icon, description: *const std::ffi::c_char = std::ptr::null(), tint: Color = crate::UNSPECIFIED }
    |s| sys::kiln_m3_icon(s.key, s.icon.vector(), s.description, s.modifier.raw(), s.tint)
}
impl IconView {
    pub fn tint(mut self, c: Color) -> Self { self.tint = c; self }
    /// What a screen reader says.
    pub fn describe(mut self, d: &str) -> Self { self.description = self.keep.str(d); self }
}
macro_rules! iconed { ($($t:ident),* $(,)?) => { $(impl $t {
    /// An icon as its content; say what it does with `.describe("Close")`.
    pub fn icon(self, i: crate::Icon) -> Self { self.content(move || crate::m3::icon(i)) }
})* } }
iconed!(IconButton, FilledIconButton, FilledTonalIconButton, OutlinedIconButton, Fab, SmallFab, LargeFab);

impl Text {
    pub fn bold(self) -> Self { let mut w = init(sys::kiln_font_weight_init); w.weight = 700; self.font_weight(w) }
}
impl TextStyle {
    /// One of the theme's text styles with settings of your own: `m3::text(t).style(TextStyle::new().bold())`.
    pub fn sized(sp: impl crate::Num) -> Self { TextStyle::new().font_size(sp) }
}

/// What a snackbar says: `host.show_visuals(SnackbarVisuals::new("Deleted").action_label("Undo"), |result| ..)`.
#[derive(Clone, Debug, PartialEq)]
pub struct SnackbarVisuals { pub message: String, pub action_label: Option<String>, pub with_dismiss_action: bool, pub duration: SnackbarDuration }
impl SnackbarVisuals {
    pub fn new(message: impl Display) -> Self {
        SnackbarVisuals { message: message.to_string(), action_label: None, with_dismiss_action: false, duration: SnackbarDuration::Short }
    }
    pub fn action_label(mut self, v: impl Display) -> Self { self.action_label = Some(v.to_string()); self }
    pub fn with_dismiss_action(mut self, v: bool) -> Self { self.with_dismiss_action = v; self }
    pub fn duration(mut self, v: SnackbarDuration) -> Self { self.duration = v; self }
    pub(crate) fn of(c: &sys::kiln_m3_snackbar_visuals) -> Self {
        SnackbarVisuals { message: crate::from_c(c.message), action_label: crate::from_c_opt(c.action_label), with_dismiss_action: c.with_dismiss_action, duration: c.duration.into() }
    }
}
impl crate::elements::Built for SnackbarVisuals {
    type C = sys::kiln_m3_snackbar_visuals;
    fn parts(self) -> (Self::C, crate::elements::Keep) {
        let mut keep = crate::elements::Keep::default();
        let mut c = init(sys::kiln_m3_snackbar_visuals_init);
        c.message = keep.str(&self.message);
        if let Some(label) = &self.action_label { c.action_label = keep.str(label); }
        c.with_dismiss_action = self.with_dismiss_action;
        c.duration = self.duration.into();
        (c, keep)
    }
}
