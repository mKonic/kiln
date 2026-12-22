//! Navigation, the database, paging, constraint layouts and view models.
use kiln::constraint::{self, *};
use kiln::db::{self, Database};
use kiln::nav::{self, *};
use kiln::paging::{self, Load, LoadType, Status};
use kiln::*;
use std::cell::{Cell, RefCell};
use std::sync::atomic::{AtomicI32, Ordering::Relaxed};

static LIVE: AtomicI32 = AtomicI32::new(0);
struct Model(Cell<i32>);
impl Model { fn new(n: i32) -> Self { LIVE.fetch_add(1, Relaxed); Model(Cell::new(n)) } }
impl Drop for Model { fn drop(&mut self) { LIVE.fetch_sub(1, Relaxed); } }
/// Models and loaded items that were not dropped.
#[no_mangle]
pub extern "C" fn rust_live() -> i32 { LIVE.load(Relaxed) }

#[no_mangle]
pub extern "C" fn rust_navigation() {
    let c = nav::remember_controller();
    nav::host(c, "home", move |g| {
        g.composable("home", move |e| {
            let picked = e.result("picked").unwrap_or("nothing".into());
            text(format!("Picked {picked}")).on_click(move || c.navigate("note/7")).test_tag("open")
        });
        g.composable_with("note/{id}", move |e| {
            let model = view_model("note", |_| Model::new(30));
            text(format!("Note {} of {}", e.get_long("id"), model.0.get())).on_click(move || {
                c.set_result("picked", "blue");
                c.pop_back_stack();
            }).test_tag("back")
        }, DestinationOptions::new().arguments([Argument::new().name("id").type_(nav::Type::Long)]));
    });
}

thread_local!(static DB: RefCell<Option<Database>> = const { RefCell::new(None) });
fn database() -> Database {
    DB.with(|d| d.borrow_mut().get_or_insert_with(|| Database::open(db::Options::new().on_create(|c| {
        c.execute("CREATE TABLE note (id INTEGER PRIMARY KEY, title TEXT NOT NULL, stars REAL)", &[])
    }))).clone())
}
#[no_mangle]
pub extern "C" fn rust_close_database() { DB.with(|d| *d.borrow_mut() = None); }
#[no_mangle]
pub extern "C" fn rust_database() {
    let db = database();
    let said = remember_state(String::new());
    let titles = db::remember_query(&db, &["note"], |c| c.query("SELECT title, stars FROM note WHERE id > ? ORDER BY id", &[&0], |r| {
        format!("{} {:?}", r.get::<String>(0), r.get::<Option<f64>>(1))
    }));
    column().content(move || {
        text(titles.get().map_or("...".into(), |t| format!("[{}]", t.join(", ")))).test_tag("titles");
        text(said.get()).test_tag("said");
        let add = db.clone();
        text("Add").test_tag("add").on_click(move || add.write(|c| {
            c.execute("INSERT INTO note (title, stars) VALUES (?, ?)", &[&"Milk", &None::<f64>])?;
            Ok(c.last_insert_row_id())
        }, move |r| said.set(format!("{r:?}"))));
        let db = db.clone();
        text("Fail").test_tag("fail").on_click(move || db.write(|c| {
            c.execute("INSERT INTO note (title) VALUES (?)", &[&"Eggs"])?;
            c.execute("INSERT INTO nowhere VALUES (1)", &[])
        }, move |r| said.set(r.unwrap_err().to_string())));
    });
}

struct Word(String, #[allow(dead_code)] Model);
#[no_mangle]
pub extern "C" fn rust_paging() {
    let words = paging::remember_items(paging::Config::new().page_size(10).initial_load_size(10), |load: Load<Word>| {
        let page: i32 = load.key().map_or(0, |k| k.parse().unwrap());
        // As from a server: later, on another thread.
        std::thread::spawn(move || {
            let items = (0..10).map(|i| Word(format!("Word {}", page * 10 + i), Model::new(0)));
            let next = (page + 1).to_string();
            load.finish(items.collect::<Vec<_>>(), None, (page < 3).then_some(next.as_str()));
        });
    });
    lazy_column(move |s| {
        s.items(words.count(), |i| i as i64, move |i| text(words.get(i).map_or("...".into(), |w| w.0.clone())).height(100));
        if words.status(LoadType::Append) == Status::Ended { s.item(|| text("The end")); }
    }).test_tag("words");
}

#[no_mangle]
pub extern "C" fn rust_constraint() {
    let set = constraint::remember_set(|c| {
        c.guideline("margin", Edge::Start, 20.0);
        c.constrain("title", |i| {
            i.link(Edge::Start, "margin", Edge::Start);
            i.link(Edge::Top, "parent", Edge::Top);
        });
        c.constrain("body", |i| {
            i.link(Edge::Start, "title", Edge::End);
            i.link(Edge::Top, "title", Edge::Bottom);
        });
        // Never smaller than what it holds, and never larger.
        c.constrain("least", |i| i.width(constraint::Size::new().kind(SizeKind::Percent).value(0.1).min_wrap_content(true)));
        c.constrain("most", |i| {
            i.center_horizontally("parent");
            i.width(constraint::Size::new().kind(SizeKind::FillToConstraints).max_wrap_content(true));
        });
    }, 0);
    constraint::layout(set).size(200, 200).content(|| {
        spacer().layout_id("title").size(50, 30).test_tag("title");
        spacer().layout_id("body").size(10, 10).test_tag("body");
        spacer().layout_id("least").size(30, 10).test_tag("least");
        spacer().layout_id("most").size(30, 10).test_tag("most");
    });
}
