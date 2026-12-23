//! The screen of capi/StateScreen.h in Rust.
use kiln::*;

#[derive(Clone, PartialEq)]
struct Theme { name: &'static str, size: i32 }
impl Value for Theme {}
#[derive(Clone, PartialEq)]
struct Point { x: i32, y: i32 }
impl Value for Point {}

static THEME: Local<Theme> = Local::new(|| Theme { name: "plain", size: 1 });
thread_local!(static APP: State<i32> = State::for_app(0));

/// How often the content around it ran.
#[track_caller]
fn runs() -> i32 { let n = remember(|| 0); *n += 1; *n }

#[no_mangle]
pub extern "C" fn rust_state_screen() {
    let list = remember_state(Vec::<i32>::new());
    let heard = remember_state(String::new());
    let style = remember_state(Theme { name: "fancy", size: 2 });
    let second = remember_state(false);
    let tab = remember_state(false);
    let many = remember_derived(move || if list.with(Vec::len) > 2 { "many" } else { "few" });
    on_change(move || list.with(Vec::len), move |n| heard.update(|h| *h = format!("{h} {n}").trim().to_string()));
    column().content(move || {
        row().content(move || {
            let all = list.get().iter().fold(format!("{}:", list.with(Vec::len)), |s, i| s + &format!(" {i}"));
            text(all).test_tag("list");
        });
        row().content(move || { text(format!("{}, run {}", many.get(), runs())).test_tag("many"); });
        row().content(move || { text(heard.get()).test_tag("heard"); });
        text("add").test_tag("add").on_click(move || list.update(|l| l.push(l.len() as i32 + 1)));

        let outside = THEME.current();
        text(format!("{} {}", outside.name, outside.size)).test_tag("outside");
        text("same theme").test_tag("same theme").on_click(move || style.update(|_| {}));
        text("other theme").test_tag("other theme").on_click(move || style.set(Theme { name: "fancy", size: 3 }));
    });
    row().content(move || {
        THEME.provide(style.get(), || {
            row().content(|| {
                let t = THEME.current();
                text(format!("{} {}", t.name, t.size)).test_tag("inside");
            });
        });
    });

    let shown = remember_state(false);
    column().content(move || {
        text("show").test_tag("show").on_click(move || shown.set(!shown.get()));
        text(format!("made {}", runs())).test_tag("settings");
        let styled = Modifier::new().test_tag("styled").width(37).clip(Shape::rounded(4.0));
        row().content(move || if shown.get() { stack().modifier(styled).content(|| { text("styled"); }); });
    });

    let movable = remember_movable_content(move || {
        let count = remember_state(0);
        text(format!("{} in the {}", count.get(), if second.get() { "second" } else { "first" })).test_tag("moved").on_click(move || count.set(count.get() + 1));
    });
    text("move").test_tag("move").on_click(move || second.set(!second.get()));
    row().content(move || if !second.get() { movable.show() });
    column().content(move || if second.get() { movable.show() });

    let tabs = remember_saved_sections();
    text("tab").test_tag("tab").on_click(move || tab.set(!tab.get()));
    let name = if tab.get() { "b" } else { "a" };
    tabs.section(name, move || {
        let count = remember_saveable(0);
        text(format!("{name} {}", count.get())).test_tag("count").on_click(move || count.set(count.get() + 1));
    });

    let point = remember_saveable_as(Point { x: 1, y: 2 }, |p| format!("{} {}", p.x, p.y), |s| {
        let (x, y) = s.split_once(' ')?;
        Some(Point { x: x.parse().ok()?, y: y.parse().ok()? })
    });
    text(point.with(|p| format!("{}, {}", p.x, p.y))).test_tag("point").on_click(move || point.update(|p| p.x = 4));
    let app = APP.with(|a| *a);
    text(app.get()).test_tag("app").on_click(move || app.set(app.get() + 1));

    let worked = remember_state(String::from("nothing"));
    row().content(move || { text(format!("at first {}", untracked(|| worked.get()))).test_tag("at first"); });
    row().content(move || { text(worked.get()).test_tag("worked"); });
    text("work").test_tag("work").on_click(move || {
        let main = std::thread::current().id();
        let here = move || std::thread::current().id() == main;
        background_stop(background_start(|| 1, move |_| worked.set("stopped".into())));
        background_start(move || if here() { "6 here" } else { "6 elsewhere" }, move |w| worked.set(format!("{w}, then {}", if here() { "here" } else { "elsewhere" })));
    });
}
