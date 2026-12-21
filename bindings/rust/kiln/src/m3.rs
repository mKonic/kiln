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
use crate::{sys, IntoCallback, __kiln_element as element};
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

/// A text as the content of what holds one.
macro_rules! label { ($($t:ident),* $(,)?) => { $(impl $t {
    pub fn label(self, text: impl Display) -> Self {
        let words = text.to_string();
        self.content(move || crate::m3::text(&words))
    }
})* } }
label!(Button, ElevatedButton, FilledTonalButton, OutlinedButton, TextButton, FloatingActionButton, SmallFloatingActionButton, LargeFloatingActionButton);

impl Text {
    pub fn bold(self) -> Self { let mut w = init(sys::kiln_font_weight_init); w.weight = 700; self.font_weight(w) }
}
impl TextStyle {
    /// One of the theme's text styles with settings of your own: `m3::text(t).style(TextStyle::new().bold())`.
    pub fn sized(sp: impl crate::Num) -> Self { TextStyle::new().font_size(sp) }
}
