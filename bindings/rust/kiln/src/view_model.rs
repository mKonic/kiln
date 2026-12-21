use crate::{remember_view_model_with, SavedTexts, sys};
use std::rc::Rc;

/// What `make` gave the first time, kept while the screen is there: through a change of
/// configuration, and when its content leaves and comes back. `name` is its own within the screen.
/// The [`SavedTexts`] also come back when the system ended the app in the background.
///
/// ```ignore
/// let model = view_model("notes", |saved| Notes::new(saved));
/// ```
#[track_caller]
pub fn view_model<T: 'static>(name: &str, make: impl Fn(*mut SavedTexts) -> T + 'static) -> Rc<T> {
    let made = remember_view_model_with(
        // Two screens may use one name for different types: the type is part of it.
        &format!("{name}:{}", std::any::type_name::<T>()),
        move |saved: *mut sys::kiln_saved_texts| Rc::into_raw(Rc::new(make(saved))) as i64,
        |value: i64| drop(unsafe { Rc::from_raw(value as *const T) }),
    );
    let made = made as *const T;
    assert!(!made.is_null(), "a view model needs a window or a screen");
    unsafe { Rc::increment_strong_count(made); Rc::from_raw(made) }
}
