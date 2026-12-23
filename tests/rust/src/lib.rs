//! Content written with the kiln crate, which tests/RustTests.cpp shows and touches.
mod drawing;
mod motion;
mod parts;
mod screen;
mod input;
mod layout;
mod looks;
mod detail;
mod extras;
mod scroll;
mod platform;
mod state;
mod style;
mod system;
mod text;
mod window;
mod widgets;
mod adaptive;
mod camera;
mod media;
mod words;

use kiln::glass::{self, Look};
use kiln::*;
use std::rc::Rc;
use std::sync::atomic::{AtomicI32, Ordering::Relaxed};

static CLICKS: AtomicI32 = AtomicI32::new(0);
static DROPPED: AtomicI32 = AtomicI32::new(0);
#[no_mangle]
pub extern "C" fn rust_clicks() -> i32 { CLICKS.swap(0, Relaxed) }
#[no_mangle]
pub extern "C" fn rust_dropped() -> i32 { DROPPED.swap(0, Relaxed) }

/// Order, settings, a state, and what a closure may end with.
#[no_mangle]
pub extern "C" fn rust_elements() {
    let count = remember_state(0i64);
    column().test_tag("column").width(200).padding(10).gap(6).align_items(Align::End).content(move || {
        text(format!("Count {}", count.get())).font_size(20).bold().test_tag("count");
        for i in 0..3 {
            key(key_i64(i), move || spacer().size(10 + 10 * i as i32, 4).test_tag(&format!("bar{i}")));
        }
        if count.get() > 0 { text("More than none").max_lines(1); }
        text("Add").test_tag("add").on_click(move || count.set(count.get() + 1))
    });
}

struct Token;
impl Drop for Token { fn drop(&mut self) { DROPPED.fetch_add(1, Relaxed); } }

/// A callback set twice: the first is released, the last one runs.
#[no_mangle]
pub extern "C" fn rust_replaced_callback() {
    let token = Rc::new(Token);
    m3::theme().content(move || {
        let token = token.clone();
        m3::button().test_tag("button").label("Old").label("New")
            .on_click(move || { let _held = &token; CLICKS.fetch_add(100, Relaxed); })
            .on_click(|| { CLICKS.fetch_add(1, Relaxed); })
    });
}

/// What settings point to (shapes, colours, strings) lives until the element shows.
#[no_mangle]
pub extern "C" fn rust_material() {
    let on = remember_state(false);
    let field = remember_text_field_state("typed");
    m3::theme().dark(true).content(move || {
        m3::scaffold().top_bar(|| m3::top_app_bar(|| m3::text("Title"))).content(move |space| {
            column().padding_of(space).content(move || {
                let mut colors = m3::button_default_colors();
                colors.container_color = argb(0xFF204060);
                m3::button().colors(colors).shape(Shape::rounded(4.0)).label(String::from("Coloured")).on_click(move || on.set(true)).test_tag("coloured");
                m3::checkbox(on.get()).on_checked_change(move |v| on.set(v)).test_tag("check");
                m3::outlined_text_field(field).label(|_| m3::text("Name")).test_tag("field");
                m3::text(if on.get() { "on" } else { "off" }).font_size(18).bold().max_lines(2).test_tag("state")
            })
        })
    });
}

#[no_mangle]
pub extern "C" fn rust_lists() {
    column().size(200, 400).content(|| {
        lazy_column(|s| {
            s.item(|| text("Head"));
            s.items(1000, |i| i as i64, |i| text(format!("Row {i}")).height(40));
        }).weight(1).gap(4).content_padding(8).test_tag("list");
        lazy_grid(Cells::Fixed(2), |s| {
            s.full_line_item(|| text("Grid"));
            s.items(100, |i| i as i64, |i| text(format!("Cell {i}")).height(40));
        }).weight(1).gap(4)
    });
}

#[no_mangle]
pub extern "C" fn rust_glass() {
    let open = remember_state(false);
    let tab = remember_state(0i64);
    glass::theme(Look::soft()).dark(true).strength(0.2).content(move || {
        stack().size(300, 500).glass_group(0).content(move || {
            glass::menu(open.get(), move || glass::button().label("More").on_click(move || open.set(true))).on_dismiss(move || open.set(false)).content(|| {
                glass::menu_item("Share").on_click(|| { CLICKS.fetch_add(1, Relaxed); })
            });
            glass::tab_bar(tab.get() as usize, vec![glass::Tab::new("One", |_| ()), glass::Tab::new("Two", |_| ())])
                .on_select(move |i| tab.set(i as i64)).align(Alignment::BottomCenter).tint(argb(0xFFE8863A));
            glass::text(format!("Tab {}", tab.get())).font_size(12).bold().align(Alignment::Center)
        })
    });
}

const LOGO: Icon = svg!("../../icons/logo.svg");
#[no_mangle]
pub extern "C" fn rust_icons() {
    m3::theme().content(|| {
        row().content(|| {
            icon(icons::SEARCH).test_tag("search").describe("Search");
            icon(icons::_10K_FILLED).tint(argb(0xFF00FF00)).size(48, 48).test_tag("large");
            icon(LOGO).test_tag("logo");
            m3::icon_button().icon(icons::CLOSE).on_click(|| { CLICKS.fetch_add(1, Relaxed); }).test_tag("close");
            m3::icon(icons::ARROW_BACK).describe("Back");
            glass::button().icon(icons::ADD).describe("Add").on_click(|| { CLICKS.fetch_add(10, Relaxed); });
            glass::tab_bar(0, vec![glass::Tab::new("Home", icons::HOME_FILLED)]).width(100);
            text("end").test_tag("end")
        })
    });
}
