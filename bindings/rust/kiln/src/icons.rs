//! Google's Material Symbols: every name on <https://fonts.google.com/icons>, and the same
//! `_FILLED`; one that starts with a digit has a `_` before it. Only the ones an app uses end up in
//! it. For drawings of your own, [`svg!`](crate::svg).
//!
//! ```ignore
//! icon(icons::SEARCH).tint(color).size(32, 32);
//! m3::icon_button().icon(icons::FAVORITE_FILLED).on_click(|| like());
//! ```
use crate::Icon;

include!(concat!(env!("OUT_DIR"), "/icons.rs"));
