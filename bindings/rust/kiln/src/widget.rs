//! Home screen widgets. Their elements are drawn by the launcher, so they have settings of their own
//! and not those of [`Chain`](crate::Chain).
pub use crate::widget_api::*;
use crate::sys;

impl From<Role> for Paint { fn from(r: Role) -> Self { Paint::new().role(r) } }
impl From<sys::kiln_color> for Paint { fn from(c: sys::kiln_color) -> Self { Paint::new().color(c) } }
/// A colour for the day and one for the night.
impl From<(sys::kiln_color, sys::kiln_color)> for Paint { fn from((day, night): (sys::kiln_color, sys::kiln_color)) -> Self { Paint::new().color(day).night(night) } }
/// A drawable of the app.
impl From<&str> for Picture { fn from(name: &str) -> Self { Picture::new().drawable(name) } }
/// The bytes of a PNG, JPEG or WebP.
impl From<&[u8]> for Picture { fn from(bytes: &[u8]) -> Self { Picture::new().bytes(bytes) } }
/// What a tap runs: an action by name.
impl From<&str> for Tap { fn from(action: &str) -> Self { Tap::new().action(action) } }
