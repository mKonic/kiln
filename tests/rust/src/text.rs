//! The screen of capi/TextScreen.h in Rust.
use kiln::*;

#[no_mangle]
pub extern "C" fn rust_text_screen() {
    column().width(400).content(|| {
        let code = remember_text_field_state("");
        text_field(code).single_line().test_tag("code").input_transformation(input_transformation_then(
            input_all_caps(),
            input_transformation_then(input_by(|e| if e.text().contains(|c: char| c.is_ascii_digit()) { e.revert() }), input_max_length(6)),
        ));
        let at = code.selection();
        text(format!("{}, cursor {} {}", code.text(), at.start, at.end)).test_tag("code is");
        text(code.selected_text()).test_tag("selected in code");
        text(format!("undo {}, redo {}", code.can_undo(), code.can_redo())).test_tag("can");

        let plain = remember_text_field_state("");
        text_field(plain).test_tag("plain").input_transformation(input_by_value(|_, proposed| proposed.replace('-', "")));
        text(plain.text()).test_tag("plain is");

        let card = remember_text_field_state("");
        let shown = remember_state(0);
        text_field(card).test_tag("card").line_limits(text_field_line_limits_multi_line(1, 2))
            .output_transformation(output_by(|e| if e.length() > 4 { e.insert(4, " ") }))
            .on_text_layout(move |l| shown.set(l.line_end(0, false)));
        text(format!("{}, {} shown", card.text(), shown.get())).test_tag("card is");

        let edited = remember_state(String::new());
        text("Edit").test_tag("edit").on_click(move || code.edit(move |e| {
            e.insert(0, "<");
            e.append(">!");
            e.remove(3..4);
            e.select(1..3);
            let first = e.change_at(0);
            edited.set(format!("{} was {}, {} changes, 1st {} {}", e.text(), e.original_text(), e.change_count(), first.start, first.end));
        }));
        text(edited.get()).test_tag("edited");
        text("Undo").test_tag("undo").on_click(move || code.undo());
        text("Redo").test_tag("redo").on_click(move || code.redo());
        text("Forget").test_tag("forget").on_click(move || { code.clear(); code.clear_undo_history(); });

        let selection = remember_selection_state();
        let shouted = remember_state(String::new());
        selection_container_by_state(selection).content(|| {
            column().content(|| {
                text("One two");
                disable_selection().content(|| text("Not this"));
                text("Three");
            });
        }).text_menu_items(move |menu| {
            let t = menu.selected_text().unwrap_or_default();
            menu.item(format!("Shout {t}"), move || shouted.set(t.to_uppercase()));
        }).filter_text_menu(|kind, _| kind != TextMenuItemKind::SelectAll);
        text(selection.selected_text().replace('\n', "/")).test_tag("selection");
        text("Select").test_tag("select").on_click(move || selection.select_all());
        text("Unselect").test_tag("unselect").on_click(move || selection.clear());
        text(shouted.get()).test_tag("shouted");

        let went = remember_state(String::new());
        annotated_text(&AnnotatedString::from_html_with("Read <a href=\"https://a.example\">this</a> <b>now</b>", TextStyle::new().decoration(sys::kiln_text_decoration::KILN_TEXT_DECORATION_UNDERLINE),
            move |address| went.set(address.to_string()))).test_tag("html");
        text(went.get()).test_tag("went");

        let noted = TextBuilder::new().text("On ").annotated("user", "7", |b| b.text("someone")).build();
        let who = |at| noted.annotation("user", at).unwrap_or("none".into());
        text(format!("{} {}, {} long", who(4), who(0), noted.length())).test_tag("noted");
        annotated_text(&TextBuilder::new().paragraph(TextStyle::new().text_align(sys::kiln_text_align::KILN_TEXT_ALIGN_CENTER), |b| b.text("Buy"))
            .bullet(|b| b.append(&TextBuilder::new().text("fruit").build()))
            .bullet(|b| b.bullet(|c| c.text("apples"))).build()).test_tag("list");

        text("Fancy").test_tag("fancy").font_size(18).font_family(font_family_serif())
            .text_brush(brush_linear_gradient(&[argb(0xFFFF0000), argb(0xFF0000FF)], (0, 0), (100, 0)))
            .text_shadow(TextShadow::new().blur_radius(3))
            .details(TextStyleDetails::new().font_features("tnum").baseline_shift(0.5).hyphens(Hyphens::Auto)
                .line_break(line_break_paragraph()).indent(TextIndent::new().first_line(20)));
    });
}
