// The screens of AdaptiveScreen.h in Rust.
use kiln::adaptive::{ScreenMethods, *};
use kiln::*;

#[track_caller]
fn label(s: impl std::fmt::Display, tag: &str) { text(s.to_string()).test_tag(tag); }
#[track_caller]
fn button(tag: &'static str, click: impl FnMut() + 'static) { text(tag).test_tag(tag).on_click(click); }

fn suite() {
    let state = remember_suite_state();
    let tab = remember_state(String::from("home"));
    suite_scaffold().state(state).items(move || {
        for name in ["home", "saved"] {
            key(key_text(name), move || { suite_item(tab.get() == name).test_tag(name).label(move || text(name)).on_click(move || tab.set(name.into())); });
        }
        suite_item(false).test_tag("off").enabled(false).selected_icon_color(argb(0xff112233)).label(|| text("off")).on_click(move || tab.set("off".into()));
    }).action(|| label("new", "action")).content(move || {
        column().content(move || {
            let w = current_window();
            label(format!("{}, {} high, {}, {} hinges", if w.width == SizeClass::Expanded { "wide" } else { "narrow" }, if w.height == SizeClass::Medium { "medium" } else { "?" },
                if current_suite_type() == SuiteType::Rail { "rail" } else { "bar" }, w.hinges), "window");
            with_hinge().hinge(Hinge::new().bounds((0, 390, 400, 410)).is_half_open(true).is_separating(true)).content(|| {
                let folded = current_window();
                let s = remember_state(String::new());
                each_hinge(move |h| s.set(format!("{} at {}{}{}", if h.is_vertical { "down" } else { "across" }, h.bounds.top, if h.is_half_open { ", half open" } else { "" },
                    if h.is_separating { ", separating" } else { "" })));
                label(format!("{}, {} hinges, {}", if folded.is_tabletop { "on a table" } else { "flat" }, folded.hinges, s.get()), "folded");
            });
            label(format!("{}, {}", tab.get(), if state.is_shown() { "shown" } else { "hidden" }), "chosen");
            button("hide", move || state.toggle());
        });
    });
}

fn panes() {
    let p = remember_list_panes_with(PanesOptions::new().extra(Adapt::new().kind(NoRoom::Levitate).alignment(Alignment::Center)).anchors([Anchor::new().at(0.25), Anchor::new().at(0.5)]));
    let said = remember_state(String::new());
    column().content(move || {
        let state = |pane: Pane| format!("{:?}", PaneState::from(p.state(pane))).to_lowercase();
        label(format!("{} columns, at {}, main {}, side {}, extra {}, anchor {}", p.columns(), format!("{:?}", Pane::from(p.pane())).to_lowercase(), state(Pane::Main), state(Pane::Side),
            state(Pane::Extra), p.anchor()), "now");
        button("open 7", move || p.go_with(Pane::Main, Some("7")));
        button("half", move || p.move_to_anchor(1));
        button("more", move || p.go(Pane::Extra));
        button("back", move || said.set(if p.go_back() { "went back" } else { "nowhere to go" }.into()));
        label(said.get(), "said");
        panes_layout(p).side_look(PaneLook::new().width(300)).handle(|| stack().size(4, 40).test_tag("line"))
            .side(|| text("list").fill_width().test_tag("list"))
            .main(move || label(p.content(Pane::Main).map_or("no note".into(), |id| format!("note {id}")), "note"))
            .extra(|| label("extra", "extra"));
    });
}

fn screens() {
    let stack = remember_back_stack(&["home"]);
    let picked = remember_state(String::from("nothing"));
    let gone = remember_state(String::new());
    let ended = remember_state(false);
    on_result(stack, "colour", move |v| picked.set(v.into()));
    column().content(move || {
        label(format!("{} ({}){}", stack.keys().join(" "), stack.count(), if ended.get() { ", at its end" } else { "" }), "stack");
        label(gone.get(), "gone");
        button("several", move || stack.set(&["home", "a", "b"]));
        button("replace", move || stack.replace_top("c"));
        button("to home", move || { stack.pop_to("home"); ended.set(!stack.pop() && stack.top() == "home" && stack.has("home")); });
        display(stack, move |screen| {
            let name = screen.key();
            match name.as_str() {
                "home" => screen.content(move || {
                    column().content(move || {
                        label(format!("in a frame: home, {} picked", picked.get()), "home");
                        button("to note", move || stack.push("note/7"));
                        button("ask", move || stack.push("ask"));
                    });
                }),
                "ask" => { screen.dialog(); screen.content(|| label("sure?", "sure")); }
                note if note.starts_with("note/") => {
                    let id = note[5..].to_string();
                    screen.transition(fade_in(), fade_out());
                    screen.content(move || {
                        let id = id.clone();
                        column().content(move || {
                            label(format!("note {id}"), "screen");
                            button("pick", move || { stack.send_result("colour", "red"); stack.pop(); });
                        });
                    });
                }
                _ => screen.content(move || text(&name).test_tag(&format!("screen {name}"))),
            }
        }).on_removed(move |id| gone.set(id.into()))
            .around(|inner| { kiln::stack().content(move || inner.show()); })
            .together(|count, _| if count == 3 { 2 } else { 1 })
            .arrange(|all| {
                column().content(move || {
                    label(format!("{} together: {} and {}", all.count(), all.key(0), all.key(1)), "together");
                    for i in 0..all.count() { all.show(i); }
                });
            });
    });
}

fn screens_as_panes() {
    let stack = remember_back_stack(&["notes"]);
    display(stack, move |screen| {
        if screen.key() == "notes" {
            screen.list_pane_with("", || label("pick one", "placeholder"));
            screen.pane_size(Some(280.0));
            screen.content(move || text("notes").fill_width().test_tag("list").on_click(move || stack.push("note/3")));
        } else {
            screen.detail_pane();
            screen.content(|| label("note 3", "note"));
        }
    }).list_panes(true).drag_handle(false);
}

fn supporting() {
    let stack = remember_back_stack(&["video"]);
    let p = remember_supporting_panes_with(PanesOptions::new().columns(1).rows(2));
    column().content(move || {
        label(format!("1000 wide: main {}, side {}", if p.is_shown(Pane::Main) { "expanded" } else { "?" }, if p.state(Pane::Side) == PaneState::Reflowed { "reflowed" } else { "?" }), "sides");
        display(stack, move |screen| {
            if screen.key() == "video" {
                screen.main_pane();
                screen.content(move || button("video", move || stack.push("related")));
            } else {
                screen.supporting_pane();
                screen.content(|| label("related", "related"));
            }
        }).supporting_panes(true).shared_screens(true).panes(PanesOptions::new().column_gap(8));
    });
}

fn links() {
    let patterns = ["https://example.com/note/new", "https://example.com/note/{id}?tab={tab}"];
    column().content(move || {
        let a = match_link("https://example.com/note/7?tab=a&tab=b", &patterns);
        label(format!("{} id {}, tabs {}", a.index(), a.argument("id").unwrap_or("?".into()), a.arguments("tab").join(" ")), "link");
        label(match_link("https://example.com/note/new", &patterns).index(), "exact");
        let none = match_link("https://example.org", &patterns);
        label(format!("{}, {}", none.index(), none.argument("id").unwrap_or("nothing".into())), "none");
    });
}

#[no_mangle]
pub extern "C" fn rust_adaptive_screens(part: i32) {
    match part { 0 => suite(), 1 => panes(), 2 => screens(), 3 => screens_as_panes(), 5 => supporting(), _ => links() }
}
