//! The notes app (examples/notes.rs on the host, notes-lib.rs on Android): a text field and an
//! add button, notes in a lazy list, tap one to remove it.

use kiln::*;
use std::cell::RefCell;
use std::rc::Rc;

#[derive(Default)]
struct Notes {
    items: Vec<(i64, String)>,
    next_id: i64,
}

#[no_mangle]
pub extern "C" fn kiln_main(app: *mut sys::kiln_app) {
    // Debug builds tell Volition's `where` which screen this is; kept for the app's life.
    std::mem::forget(volition::register(volition::Adapter {
        state: Some(Box::new(|f| f.text("screen", "notes"))),
        ..Default::default()
    }));
    set_content(app, || m3::theme().content(notes));
}

fn notes() {
    let notes: Rc<RefCell<Notes>> = remember(|| Rc::new(RefCell::new(Notes::default()))).clone();
    let revision = remember_state(0i64);
    let field = remember_text_field_state("");
    let changed = move || revision.set(revision.get() + 1);
    m3::scaffold().top_bar(|| m3::top_app_bar(|| m3::text("Notes (Rust)"))).content(move |space| {
        let notes = notes.clone();
        column().fill().padding_of(space).gap(8).content(move || {
            let add = notes.clone();
            row().fill_width().padding_x(16).gap(8).align_items(Align::Center).content(move || {
                m3::outlined_text_field(field).weight(1);
                let add = add.clone();
                m3::button().label("Add").on_click(move || {
                    let text = field.text();
                    if text.is_empty() { return; }
                    let mut n = add.borrow_mut();
                    let id = n.next_id;
                    n.next_id += 1;
                    n.items.push((id, text));
                    field.set_text("");
                    changed();
                })
            });
            revision.get();   // the list runs again when the notes change
            let list = notes.clone();
            lazy_column(move |s| {
                let (keys, items) = (list.clone(), list.clone());
                s.items(list.borrow().items.len(), move |i| keys.borrow().items[i as usize].0, move |i| {
                    let (id, text) = items.borrow().items[i as usize].clone();
                    let list = items.clone();
                    m3::list_item().content(move || m3::text(&text)).on_click(move || {
                        list.borrow_mut().items.retain(|(x, _)| *x != id);
                        changed();
                    })
                });
            }).fill_width().weight(1)
        })
    });
}
