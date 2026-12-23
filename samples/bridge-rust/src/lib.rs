//! kiln bridge in Rust: NoteStore, which Kotlin calls, and Platform, which Kotlin implements
//! (src/main/kotlin/.../Bridge.kt declares both).
use std::sync::atomic::{AtomicI32, AtomicI64, Ordering::Relaxed};
use std::sync::{Arc, Mutex};

use kiln::bridge::{Answer, Error, Result, stop};
use kiln::*;

kiln::bridge!(mod kotlin);
use kotlin::*;

static NOTES: Mutex<Vec<Note>> = Mutex::new(Vec::new());
static NEXT: AtomicI64 = AtomicI64::new(1);
static CANCELLED: AtomicI32 = AtomicI32::new(0);

struct Store;
impl NoteStore for Store {
    fn language(&self) -> Result<String> { Ok("Rust".into()) }
    fn add(&self, title: String, tags: Vec<String>, body: Option<String>) -> Result<i64> {
        let id = NEXT.fetch_add(1, Relaxed);
        NOTES.lock().unwrap().push(Note { id, title, tags, pinned: false, body });
        Ok(id)
    }
    fn find(&self, id: i64) -> Result<Option<Note>> { Ok(NOTES.lock().unwrap().iter().find(|n| n.id == id).cloned()) }
    fn all(&self) -> Result<Vec<Note>> { Ok(NOTES.lock().unwrap().clone()) }
    fn remove(&self, id: i64) -> Result<()> {
        let mut notes = NOTES.lock().unwrap();
        let at = notes.iter().position(|n| n.id == id).ok_or(format!("no note {id}"))?;
        notes.remove(at);
        Ok(())
    }
    fn clear(&self) -> Result<()> { NOTES.lock().unwrap().clear(); Ok(()) }
    fn summarize(&self, delay_ms: i64, answer: Answer<Summary>) {
        let waiting = Arc::new(Mutex::new(None));
        let id = waiting.clone();
        answer.on_cancel(move || {
            CANCELLED.fetch_add(1, Relaxed);
            if let Some(task) = *id.lock().unwrap() { task_stop(task) }
        });
        *waiting.lock().unwrap() = Some(task_start(move |t| t.delay(delay_ms, move |_| answer.give(summary()))));
    }
    fn cancelled_summaries(&self) -> Result<i32> { Ok(CANCELLED.load(Relaxed)) }
    fn relay_failure(&self, message: String) -> Result<()> { platform()?.fail(&message) }
    fn check_platform(&self, answer: Answer<Vec<String>>) { check(answer) }
}

fn platform() -> Result<Platform> { Platform::get().ok_or(Error::new("Platform is not registered")) }

fn summary() -> Summary {
    let notes = NOTES.lock().unwrap();
    let mut tags = std::collections::BTreeMap::new();
    for tag in notes.iter().flat_map(|n| &n.tags) { *tags.entry(tag.clone()).or_insert(0) += 1; }
    let mut longest: Option<&Note> = None;
    for n in notes.iter() { if longest.is_none_or(|l| n.title.len() > l.title.len()) { longest = Some(n) } }
    Summary {
        count: notes.len() as i32,
        longest: longest.cloned(),
        mood: if notes.len() < 5 { Mood::Calm } else { Mood::Busy },
        tags: tags.into_iter().map(|(tag, count)| TagCount { tag, count }).collect(),
    }
}

/// Rust calling Kotlin: 8 checks (SelfTest counts them), the failed ones given back.
fn check(answer: Answer<Vec<String>>) {
    let Some(p) = Platform::get() else { return answer.give(vec!["Platform is registered".into()]) };
    let failed = Arc::new(Mutex::new(Vec::new()));
    let note = move |failed: &Mutex<Vec<String>>, name: &str, ok: bool| if !ok { failed.lock().unwrap().push(name.into()) };
    let device = p.device_name();
    note(&failed, "device_name", device.as_ref().is_ok_and(|d| !d.is_empty()));
    note(&failed, "scale", p.scale(&[1.5, -2.0], 2.0) == Ok(vec![3.0, -4.0]));
    note(&failed, "fail is an error", p.fail("boom").is_err_and(|e| e.message().contains("IllegalStateException") && e.message().contains("boom")));
    p.fetch("héllo", 10, move |bytes| {
        note(&failed, "fetch", bytes == Ok("héllo".into()));
        // Stopping a call cancels the Kotlin coroutine.
        let before = p.cancelled_fetches();
        let forever = p.fetch("never", 60000, |_| {});
        task_start(move |t| t.delay(50, move |t| {
            stop(forever);
            t.delay(200, move |_| {
                note(&failed, "a stopped fetch cancels the Kotlin coroutine", p.cancelled_fetches() == before.map(|n| n + 1));
                p.ping(move |done| {
                    note(&failed, "ping", done.is_ok());
                    // From a thread of the app's own.
                    background_start(move || p.device_name(), move |there| {
                        note(&failed, "device_name from another thread", there == device);
                        let failed = std::mem::take(&mut *failed.lock().unwrap());
                        answer.give(failed);
                    });
                });
            });
        }));
    });
}

// In a module that nothing refers to, as an app's registrations often are: it runs all the same.
mod start {
    kiln::on_load!(|| crate::implement_note_store(crate::Store));
}

fn screen() {
    let fetched = remember_state(String::new());
    let device = platform().and_then(|p| p.device_name()).unwrap_or_else(|e| e.to_string());
    m3::scaffold().top_bar(|| m3::top_app_bar(|| m3::text("kiln bridge"))).content(move |space| {
        let device = device.clone();
        column().fill().padding_of(space).padding(16).gap(12).content(move || {
            m3::text(format!("Device (from Kotlin): {device}"));
            m3::button().label("Ask Kotlin").on_click(move || {
                fetched.set("Asking Kotlin...".to_string());
                if let Ok(p) = platform() {
                    p.fetch("Kotlin answered", 400, move |b| fetched.set(b.map_or_else(|e| e.to_string(), |b| String::from_utf8_lossy(&b).into_owned())));
                }
            });
            if !fetched.get().is_empty() { m3::text(fetched.get()); }
            m3::text("Notes in Rust, added from Kotlin:");
            for note in Store.all().unwrap_or_default() { m3::text(format!("{}  [{}]", note.title, note.tags.join(", "))); }
        });
    });
}

#[unsafe(no_mangle)]
pub extern "C" fn kiln_main(app: *mut sys::kiln_app) { set_content(app, || m3::theme().content(screen)); }
