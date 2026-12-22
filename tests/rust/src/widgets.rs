// The widgets of WidgetsScreen.h in Rust.
use kiln::widget::*;
use kiln::Alignment;

const WHITE: u64 = kiln::argb(0xffffffff);
const BLACK: u64 = kiln::argb(0xff000000);

fn notes() {
    scaffold().title_bar(|| {
        title_bar("ic_note", "Notes").icon_color(Role::Primary).color(Role::OnSurface).font("serif").content(|| {
            circle_icon_button("ic_add").description("Add").tap("add").no_background(true);
        });
    }).content(|| {
        column().fill_width(true).background(Role::Surface).align(Alignment::Center).content(|| {
            text(format!("{} {} {}x{} {} {} of {}", name(), id(), width(), height(), state_text("note").unwrap_or("none".into()), state_number("count").unwrap_or(0),
                launcher_number("columns").unwrap_or(0)))
                .color(Role::Primary).font_size(18).font_weight(FontWeight::Bold).italic(true).text_align(TextSide::Center).underline(true).font("monospace").max_lines(1);
            row().fill_width(true).height(48).padding_x(12).padding_y(8).background((WHITE, BLACK)).corner_radius(16).align(Alignment::CenterStart).content(|| {
                text("plain").expand(true);
                button("Bump").click_key("bump").on_click(|| {
                    let s = format!("{} {} {}", name(), id(), width());
                    change_state(name(), id(), move |p| p.set_text("bumped", &s));
                });
                button("Off").tap(Tap::new().link("app://notes").values([TapValue::new().name("from").text("widget"), TapValue::new().name("n").number(7)]))
                    .enabled(false).background(Paint::new().resource("my_color")).max_lines(1);
            });
            image(&[1u8, 2, 3][..]).description("a picture").width(40).tap(Tap::new().service("app.Sync").foreground_service(true)).ripple("my_ripple")
                .scale(PictureScale::Crop).tint(kiln::argb(0xff00ff00)).alpha(0.5);
            linear_progress().progress(0.25).color(kiln::argb(0xff112233));
            circular_progress();
            check_box(true).label("check").tap(Tap::new().action("add").values([TapValue::new().name("fast").flag(true), TapValue::new().name("by").real(1.5)]));
            switch(false).label("switch").click_key("switch").checked_color(kiln::argb(0xff010101)).on_change(|on| {
                change_state(name(), id(), move |p| p.set_text("bumped", if on { "switch on" } else { "switch off" }));
            });
            column().radio_group(true).content(|| {
                radio_button(true).label("one").tap(Tap::new().broadcast("app.PICK").receiver("app.Receiver"));
            });
            theme().primary(kiln::argb(0xffaa0000)).content(|| {
                filled_button("Go").tap(Tap::new().open_app(true)).icon("ic_go").max_lines(2);
                outline_button("Out").tap("add");
                square_icon_button("ic_go").description("Go").tap("add");
            });
            layout("my_layout").container("my_view").content(|| spacer().width(8).height(8));
            lazy_column().fill_height(true).align(Alignment::TopEnd).enter_animation("slide").content(|list| {
                list.item(|| text("first"));
                list.item_with_id(5, || text("fifth"));
                list.items_with_ids(2, |i| 100 + i as i64, |i| text(format!("item {i}")));
            });
            lazy_grid(3).content(|list| list.items(2, |i| text(i)));
            adaptive_grid(80).content(|list| list.items(1, |_| text("z")));
        });
    });
}

#[no_mangle]
pub extern "C" fn rust_widgets() {
    register_widget_with("notes", notes, Definition::new().sizes(Sizes::Responsive).responsive_sizes(&[size(100.0, 100.0), size(250.0, 100.0)]).immediate(true).error_layout("my_error")
        .on_load(|l| {
            let s = format!("{} {}", l.name(), l.id());
            change_state_with("loads", 90, move |p| p.set_text("loaded", &s), move |_| l.ready());
        })
        .on_delete(|id| change_state("notes", 90, move |p| p.set_text("gone", id)))
        .preview(|category| text(format!("Notes, in category {category}"))));
    register_widget_with("broken", || lazy_grid(6).content(|_| {}), Definition::new().on_error(|why| {
        let why = why.to_string();
        change_state("broken", 90, move |p| p.set_text("why", &why))
    }));
    register_widget_with("failing", || { text("some"); fail("no notes"); }, Definition::new().stateless(true));
    register_action("add", |run| {
        let s = format!("{} {}{} {} {} {}", run.widget(), run.id(), if run.flag("fast") == Some(true) { " fast" } else { "" }, run.real("by").unwrap_or(0.0),
            match run.is_checked() { Some(true) => "checked", Some(false) => "unchecked", None => "neither" }, if run.number("n").is_some() { "a number" } else { "no number" });
        run.change_state(move |p| { p.set_text("note", &s); p.set_number("count", p.number("count") + 1); });
    });
    register_action("ask", |run| {
        let mut all: Vec<String> = ids(run.widget()).iter().map(|i| i.to_string()).collect();
        let sizes = std::rc::Rc::new(std::cell::RefCell::new(String::new()));
        let s = sizes.clone();
        each_size(1, move |w: f32, h: f32| *s.borrow_mut() += &format!(" {w}x{h}"));
        all.push(String::new());
        let said = format!("{},{}, ", all.join(" ").trim_end(), sizes.borrow());
        run.finish_later();
        request_pin_with(run.widget(), PinOptions::new().preview(size(100.0, 50.0)).link("app://placed"), move |ok| {
            let said = said.clone() + if ok { "placed" } else { "not placed" };
            run.change_state(move |p| p.set_text("asked", &said));
            run.finish();
        });
    });
    register_action("refresh", |run| {
        update_all(run.widget());
        update_if(run.widget(), |p| p.number("count") == 9);
        let (w, id) = (run.widget(), run.id());
        show_previews_with(run.widget(), &[1], move |ok| change_state(&w, id, move |p| p.set_text("shown", if ok { "shown" } else { "refused" })));
    });
}
fn size(width: f32, height: f32) -> kiln::sys::kiln_size { kiln::sys::kiln_size { width, height } }
