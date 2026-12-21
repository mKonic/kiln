//! The screen of capi/LanguageScreen.h in Rust.
use kiln::*;

#[no_mangle]
pub extern "C" fn rust_language_screen() {
    column().size(300, 700).content(|| {
        spacer().size(10, 1).test_tag("ten");
        let layout = remember_state(String::new());
        let rich = TextBuilder::new().text("Read the ").link("https://example.com", "guide").text(", ")
            .styled(TextStyle::new().bold().text_background(argb(0xFFFFFF00)), |b| b.text("now"))
            .text(" ").inline_content("star", Some("*")).build();
        annotated_text(&rich).font_size(12).single_line().test_tag("rich")
            .inline_content("star", 12, 12, sys::kiln_placeholder_vertical_align::KILN_PLACEHOLDER_TEXT_CENTER, |_| spacer().size(12, 12).test_tag("star"))
            .on_text_layout(move |l| layout.set(format!("{} line, {} long", l.line_count(), l.line_end(0, false))));
        text(layout.get()).test_tag("lines");

        let picture = ImageBitmap::from_pixels(2, 1, &[0xFFFF0000, 0xFF00FF00]).unwrap();
        image(&picture).size(30, 15).scale_to(sys::kiln_content_scale::KILN_CONTENT_SCALE_FILL_BOUNDS).test_tag("picture");
        text(format!("{}x{}", picture.width(), picture.height())).test_tag("picture size");
        assert!(ImageBitmap::decode(b"no picture").is_none());

        let insets = WindowInsets::fixed(10.0, 0.0, 5.0, 0.0);
        spacer().test_tag("inset").window_insets_padding(&insets);
        spacer().test_tag("cut").window_insets_padding(insets.exclude(&insets.only(sides::LEFT)));

        let drawn = remember_state(String::new());
        canvas(move |d| {
            let (w, h) = d.size();
            drawn.set(format!("{}x{}", w / d.density(), h / d.density()));
            d.draw_image(&picture, 1.0, 1.0, 0.5);
            let mut p = Path::new();
            p.arc_to(0.0, 0.0, 10.0, 10.0, 0.0, 90.0, true).add_round_rect(0.0, 0.0, 9.0, 9.0, 2.0);
            d.draw_path(&p, argb(0xFF0000FF), Some(&stroke(2.0)));
        }).size(40, 20).clip(Shape::cut_corners(1.0, 2.0, 3.0, 4.0));
        text(drawn.get()).test_tag("drawn");

        let asked = remember_state(String::new());
        layout_of_twice(asked);
        text(asked.get()).test_tag("intrinsic");

        let (list, pages) = (remember_lazy_list_state_at(50, 0), remember_pager_state(1, || 3));
        lazy_column(|s| s.items(1000, |i| i as i64, |i| text(format!("Row {i}")).height(20))).state(list).size(100, 60);
        text(match list.scrollable().indicator() { Some(i) if i.scroll_offset() > 0 && i.viewport_size() > 0 => "scrolled", _ => "not" }).test_tag("bar");
        horizontal_pager(pages, |i| text(format!("Page {i}"))).size(100, 20).gap(4);
        lazy_grid(Cells::Fixed(2), |s| {
            s.sticky_header_keyed("top", |_| text("Stays"));
            s.item_keyed("one", || text("One"));
        }).state(remember_lazy_grid_state()).size(100, 40);
        text(format!("list {}, page {}", list.first_visible_item_index(), pages.current_page())).test_tag("at");

        let wide = remember_state(false);
        let press = remember_interaction_source();
        spacer().size(animate_dp_with(if wide.get() { 40.0 } else { 20.0 }, tween(100)), 5).hoverable(press).test_tag("grows");
        text(if press.is_hovered() { "Went" } else { "Go" }).test_tag("go").on_click(move || {
            list.scroll_to_item(500, 0);
            pages.animate_scroll_to_page(2);
            wide.set(true);
        })
    });
}

/// Twice as wide as what is in it.
fn layout_of_twice(asked: State<String>) {
    layout(move |s, children, c| {
        let width = children[0].max_intrinsic_width(c.max_height);
        asked.set(format!("asked {}", width as f32 / s.density()));
        let p = children[0].measure(c);
        s.layout(p.width() * 2, p.height(), move |at| at.place_relative(p, 0, 0))
    }).test_tag("own layout").content(|| spacer().size(10, 4).test_tag("in it"));
}
