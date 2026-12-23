
kiln::bridge!(mod kotlin);

/// Asks Kotlin (App.kt). None on the desktop, which has none.
pub fn host(address: &str) -> Option<String> {
    kotlin::Addresses::get()?.host(address).ok()
}
