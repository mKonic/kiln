//! The screen of capi/LayoutScreen.h in Rust.
use kiln::*;
use kiln::sys::{kiln_int_constraints, kiln_intrinsic_size, kiln_offset};

fn exactly(w: i32, h: i32) -> kiln_int_constraints { kiln_int_constraints { min_width: w, max_width: w, min_height: h, max_height: h } }
fn up_to(w: i32, h: i32) -> kiln_int_constraints { kiln_int_constraints { min_width: 0, max_width: w, min_height: 0, max_height: h } }

/// Children side by side, as wide as their share of what there is; its line is 30 px down.
fn shares(line: AlignmentLine) {
    layout_by_rules().align_by(line).width_intrinsic(kiln_intrinsic_size::KILN_INTRINSIC_SIZE_MAX).test_tag("rules")
        .rules(LayoutRules::new()
            .max_intrinsic_width(|_, _| 300)
            .measure(move |s, children, c| {
                let children: Vec<_> = (0..children.count()).map(|i| children.at(i)).collect();
                let all: f32 = children.iter().map(|m| m.layout_float("share", 1)).sum();
                let placed: Vec<_> = children.iter()
                    .map(|m| m.measure(exactly((c.max_width as f32 * m.layout_float("share", 1) / all).round() as i32, 40)))
                    .collect();
                s.layout(c.max_width, 40, move |p| {
                    let mut x = 0;
                    for child in &placed { p.place(*child, x, 0); x += child.width(); }
                }).line(line, 30)
            }))
        .content(|| {
            spacer().layout_float("share", 1).test_tag("one");
            spacer().layout_float("share", 2).test_tag("two");
        });
}

fn rulers() {
    let (edge, end) = (Ruler::vertical("edge"), Ruler::vertical("end"));
    layout(move |s, children, _| {
        let all = children[0].measure(exactly(300, 60));
        s.layout(300, 60, move |p| p.place(all, 0, 0)).ruler(edge, 70).ruler(end, 150)
    }).test_tag("rulers").content(move || {
        column().content(move || {
            layout(move |s, children, _| {
                let dot = children[0].measure(exactly(10, 10));
                s.layout(300, 10, move |p| p.place_at(dot, p.ruler(edge, 0) as i32, 0, 1))
            }).content(|| { spacer().test_tag("ruled"); });
            stack().measured_by(|s, m, _| {
                let wide = m.measure(exactly(300, 10));
                s.layout(300, 10, move |p| p.place(wide, 0, 0))
            }).fit_inside([edge, Ruler::none(), end, Ruler::none()]).test_tag("inside");
            let said = remember_state("?".to_string());
            text(said.get()).test_tag("fallback").measured_by(move |s, m, c| {
                let words = m.measure(c);
                s.layout(words.width(), words.height(), move |p| {
                    said.set(format!("{}", p.ruler(Ruler::vertical("nobody has it"), -1)));
                    p.place(words, 0, 0);
                })
            });
        });
    });
}

fn slots() {
    let state = remember_slot_state_with(1);
    launched_effect(&[1], move |_| state.prepare("extra", || { spacer().size(1, 1).test_tag("prepared"); }));
    subcompose_layout_by_state(state, |s, slots, c| {
        let title = slots.compose("title", || { text("A title").test_tag("title"); }).at(0).measure(up_to(c.max_width, c.max_height));
        let line = slots.compose("line", || { spacer().test_tag("underline"); }).at(0).measure(exactly(title.width(), 4));
        let extra = slots.compose("extra", || { spacer().size(1, 1).test_tag("prepared"); }).at(0).measure(up_to(9, 9));
        s.layout(title.width(), title.height() + 4, move |p| {
            p.place(title, 0, 0);
            p.place(line, 0, title.height());
            p.place(extra, 0, 0);
        })
    });
}

fn lazy() {
    let first = remember_state(0);
    let extras = remember_lazy_extras();
    lazy_layout_extended(extras, move |s, items, _| {
        let shown: Vec<_> = (first.get()..50).take(3).map(|i| items.compose(i).at(0).measure(exactly(200, 40))).collect();
        for i in 0..extras.pinned_count() { items.compose(extras.pinned_index(i)).at(0).measure(exactly(200, 40)); }
        s.layout(200, 100, move |p| {
            let (p, shown) = (*p, shown.clone());
            p.scrolled(move || for (i, it) in shown.iter().enumerate() { p.place(*it, 0, i as i32 * 40) })
        })
    }).items(LazyLayoutItems::new().count(50).item_key(|i| i + 1000).item(|i| { spacer().test_tag(&format!("item {i}")); }));
    text("Further").test_tag("further").on_click(move || {
        extras.prefetch(20);
        extras.prefetch_measured(21, exactly(200, 40));
        extras.cancel_prefetch(20);
        first.set(20);
    });
}

fn on_the_way() {
    let away = remember_state(false);
    let whereabouts = remember_state(String::new());
    let place = remember_moving_target();
    lookahead_layout().content(move |area| {
        let x = if away.get() { 200 } else { 0 };
        let at = move |s: &Measure, m: Measurable, _: kiln_int_constraints| {
            let it = m.measure(exactly(50, 20));
            s.layout(300, 20, move |p| p.place(it, x, 0))
        };
        // By hand: placed by how far it still is from where it will be.
        let now = move |target: kiln_offset| place.position_with((target.x, target.y), tween_with(100, 0, Easing::Linear));
        spacer().measured_by(at)
            .approach_layout(area, Approach::new()
                .is_placing(move |target| { now(target); !place.is_idle() })
                .measure(move |s, m, c, _, _| {
                    let it = m.measure(c);
                    s.layout(it.width(), it.height(), move |p| match (area.target_position(*p), area.current_position(*p)) {
                        (Some(target), Some(current)) => p.place(it, (now(target).x - current.x).round() as i32, 0),
                        _ => p.place(it, 0, 0),
                    })
                }))
            .on_rect_changed(move |r| {
                let w = r.in_window();
                whereabouts.set(format!("{} x {} at {}, seen {}", w.right - w.left, w.bottom - w.top, w.left, r.visible_fraction()));
            })
            .test_tag("moving");
        // The same, ready made.
        spacer().measured_by(at)
            .animate_bounds_in_lookahead_with(area, Modifier::new(), |_, _| tween_with(100, 0, Easing::Linear), false)
            .test_tag("sliding");
    });
    text("Move").test_tag("move").on_click(move || away.set(!away.get()));
    text(whereabouts.get()).test_tag("where");
}

// What a list, a grid and a pager have on the screen.
fn listed(s: *mut sys::kiln_shown_items) -> String {
    let mut out = String::new();
    for i in 0..s.count() {
        let (at, size) = (s.position(i), s.size_of(i));
        out += &format!("{} at {} {} of {}x{}, ", s.index(i), at.x, at.y, size.width, size.height);
    }
    out + &format!("of {}", s.total())
}
fn shown(pages: PagerState) {
    let list = remember_lazy_list_state();
    let grid = remember_lazy_grid_state();
    lazy_column(|s| s.items(30, |i| i as i64, |_| spacer().size(10, 20))).state(list).size(100, 50);
    lazy_grid(Cells::Fixed(2), |s| s.items(7, |i| i as i64, |_| spacer().size(10, 20))).state(grid).size(100, 30);
    text(listed(lazy_list_state_shown_items(list))).test_tag("in the list").on_click(move || list.scroll_to_item(5, 10));
    let cells = lazy_grid_state_shown_items(grid);
    text(format!("{} cells, last in {} {}", cells.count(), cells.row(cells.count() - 1), cells.column(cells.count() - 1))).test_tag("in the grid");
    let paged = pager_state_shown_items(pages);
    text(format!("{} wide, of {}", paged.size_of(0).width, paged.total())).test_tag("in the pager");
}

#[no_mangle]
pub extern "C" fn rust_layout_screen() {
    column().fill().content(|| {
        let middle = AlignmentLine::horizontal("middle", false);
        row().content(move || {
            shares(middle);
            layout(move |s, _, _| s.layout(20, 20, |_| {}).line(middle, 10)).align_by(middle).test_tag("beside");
        });
        layout(|s, children, _| {
            let it = children[0].measure(exactly(20, 10));
            s.layout(100, 10, move |p| place_in_layer(p.clone(), it, 5, 0, |l| l.translation_x = 7.0))
        }).test_tag("layers").content(|| { spacer().test_tag("layered"); });
        rulers();
        slots();
        lazy();
        on_the_way();
        let pages = remember_pager_state(0, || 3);
        horizontal_pager(pages, |page| { spacer().fill_width().height(8).test_tag(&format!("page {page}")); })
            .page_size_by(|available, _| available / 3).snap(0, 0.3).snap_position(1).align_pages(-1).page_key(|page| page + 5)
            .measured_by(|s, m, _| {
                let it = m.measure(exactly(300, 10));
                s.layout(300, 10, move |p| p.place(it, 0, 0))
            }).test_tag("pager");
        shown(pages);
    });
}
