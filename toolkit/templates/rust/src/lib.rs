use kiln::*;

/// What a press makes of the count.
pub fn next(count: i64, by_ten: bool) -> i64 {
    count + if by_ten { 10 } else { 1 }
}

fn counter() {
    let count = remember_saveable(0i64);
    let by_ten = remember_state(false);
    m3::scaffold(Some(Box::new(|| m3::top_app_bar(|| m3::text("{{label}}")))), None, move |p| {
        column_with(Modifier::new().fill_max_size(1.0).padding_each(p.start + 16.0, p.top + 16.0, p.end + 16.0, p.bottom), Some(spaced_by(16.0)), -1.0, move || {
            m3::text(&format!("Pressed {} times", count.get()));
            m3::button(move || by_ten.set(!by_ten.get()), Modifier::new(), move || m3::text(if by_ten.get() { "Count by one" } else { "Count by ten" }));
            m3::button(move || count.set(next(count.get(), by_ten.get())), Modifier::new(), || m3::text("Add"));
        });
    });
}

#[unsafe(no_mangle)]
pub extern "C" fn kiln_main(app: *mut sys::kiln_app) {
    set_content(app, || m3::material_theme(false, counter));
}
