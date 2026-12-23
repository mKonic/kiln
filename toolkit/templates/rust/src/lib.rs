use kiln::*;
{{bridge}}
/// What a press makes of the count.
pub fn next(count: i64, by_ten: bool) -> i64 {
    count + if by_ten { 10 } else { 1 }
}

pub fn counter() {
    let count = remember_saveable(0i64);
    let by_ten = remember_state(false);
    m3::scaffold().top_bar(|| m3::top_app_bar(|| m3::text("{{label}}"))).content(move |space| {
        column().fill().padding_of(space).padding(16).gap(16).content(move || {
            m3::text(format!("Pressed {} times", count.get()));
            m3::button().label(if by_ten.get() { "Count by one" } else { "Count by ten" }).on_click(move || by_ten.set(!by_ten.get()));
            m3::button().label("Add").on_click(move || count.set(next(count.get(), by_ten.get())));{{content}}
        });
    });
}

#[unsafe(no_mangle)]
pub extern "C" fn kiln_main(app: *mut sys::kiln_app) {
    set_content(app, || m3::theme().dark(system_is_in_dark_theme()).content(counter));
}
