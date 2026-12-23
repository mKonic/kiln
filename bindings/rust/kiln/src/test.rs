//! Tests of an app's screens, with the `test` feature: [`run`] shows content in a window nobody sees,
//! and [`Test`] finds what is there as a screen reader does and acts on it.
//!
//! ```no_run
//! #[test]
//! fn counts_presses() {
//!     kiln::test::run(|t| {
//!         t.show(counter);
//!         t.text("Add").click();
//!         t.text("Pressed 1 time").assert_exists();
//!     });
//! }
//! # fn counter() {}
//! ```
//!
//! Each call first waits for the screen to settle. What another thread works on, a database or the
//! network, is waited for with [`Node::wait`] or [`Test::wait_until`]. What cannot be done fails the test.
use crate::{from_c, from_c_opt, sys, IntoCallback};
use std::cell::RefCell;
use std::ffi::CString;
use std::panic::{catch_unwind, resume_unwind, AssertUnwindSafe};
use std::rc::Rc;
use std::sync::mpsc::{channel, Sender};
use std::sync::{Mutex, OnceLock};

/// How long [`Node::wait`] and [`Test::wait_until`] wait for another thread, unless they are told.
const PATIENCE: i64 = 5000;
const THREAD: &str = "kiln tests";

/// The window of a test.
#[derive(Clone, Copy, Debug)]
pub struct Window {
    /// In dp. A phone's: 412 x 915.
    pub size: (f32, f32),
    /// Pixels in a dp: 1.
    pub density: f32,
    pub font_scale: f32,
}
impl Default for Window {
    fn default() -> Self { Self { size: (412.0, 915.0), density: 1.0, font_scale: 1.0 } }
}

/// Runs a test on kiln's thread, after those that others started.
pub fn run(test: impl FnOnce(&Test) + Send + 'static) { run_in(Window::default(), test) }

/// [`run`], in a window of another size: a tablet's, or with large text.
pub fn run_in(window: Window, test: impl FnOnce(&Test) + Send + 'static) {
    // kiln keeps to one thread, and cargo starts one for each test.
    type Job = Box<dyn FnOnce() + Send>;
    static UI: OnceLock<Mutex<Sender<Job>>> = OnceLock::new();
    // cargo shows what the test's own thread prints: a panic's place and message go back there.
    thread_local!(static SAID: RefCell<Option<String>> = const { RefCell::new(None) });
    let ui = UI.get_or_init(|| {
        let others = std::panic::take_hook();
        std::panic::set_hook(Box::new(move |panic| {
            if std::thread::current().name() == Some(THREAD) { SAID.set(Some(panic.to_string())) } else { others(panic) }
        }));
        let (jobs, take) = channel::<Job>();
        std::thread::Builder::new().name(THREAD.into()).stack_size(8 << 20)
            .spawn(move || take.into_iter().for_each(|job| job())).expect("a thread for the tests");
        Mutex::new(jobs)
    });
    let (done, wait) = channel();
    let job: Job = Box::new(move || {
        let end = catch_unwind(AssertUnwindSafe(|| {
            let t = Test::open(window);
            test(&t);
        }));
        let _ = done.send(end.map_err(|panic| (panic, SAID.take())));
    });
    ui.lock().unwrap_or_else(|e| e.into_inner()).send(job).expect("the tests' thread");
    if let Err((panic, said)) = wait.recv().expect("the test's end") {
        if let Some(said) = said { eprintln!("{said}") }
        resume_unwind(panic)
    }
}

/// A window of content.
pub struct Test { t: *mut sys::kiln_test, failure: Rc<RefCell<Option<String>>> }

impl Test {
    fn open(window: Window) -> Self {
        let failure = Rc::new(RefCell::new(None));
        let t = unsafe {
            let mut o: sys::kiln_test_options = std::mem::zeroed();
            sys::kiln_test_options_init(&mut o);
            o.window = sys::kiln_dp_size { width: window.size.0, height: window.size.1 };
            o.density = window.density;
            o.font_scale = window.font_scale;
            let t = sys::kiln_test_open(&o);
            let failure = failure.clone();
            let told: sys::kiln_fn_text = (move |message: &str| { failure.borrow_mut().get_or_insert_with(|| message.to_string()); }).into_callback();
            sys::kiln_test_set_on_failure(t, told);
            t
        };
        Self { t, failure }
    }
    /// Fails the test with what kiln said.
    #[track_caller]
    fn check(&self, _good: bool) {
        let failure = self.failure.borrow_mut().take();
        if let Some(message) = failure { panic!("{}\nThere is:\n{}", message.trim_end(), self.tree()) }
    }
    fn node(&self, find: unsafe extern "C" fn(*mut sys::kiln_test, *const std::ffi::c_char) -> *mut sys::kiln_test_node, what: &str) -> Node<'_> {
        let what = CString::new(what).expect("text without a NUL");
        Node { test: self, n: unsafe { find(self.t, what.as_ptr()) } }
    }

    /// The content, once for each test.
    #[track_caller]
    pub fn show(&self, content: impl IntoCallback<sys::kiln_fn>) {
        unsafe { sys::kiln_test_set_content(self.t, content.into_callback()) }
        self.check(true)
    }
    /// What has this text, all of it. A button has the text inside it.
    pub fn text(&self, text: &str) -> Node<'_> { self.node(sys::kiln_test_text, text) }
    pub fn text_part(&self, part: &str) -> Node<'_> { self.node(sys::kiln_test_text_part, part) }
    pub fn content_description(&self, description: &str) -> Node<'_> { self.node(sys::kiln_test_content_description, description) }
    /// What has this `test_tag`.
    pub fn tag(&self, tag: &str) -> Node<'_> { self.node(sys::kiln_test_tag, tag) }

    /// The app's web requests to this address get this answer; one that ends in `*` is for all that start so. From the
    /// first of these on no request leaves the computer: others fail as they do without a connection.
    pub fn answer(&self, address: &str, status: i32, body: impl AsRef<[u8]>) {
        let (address, body) = (CString::new(address).expect("an address without a NUL"), body.as_ref());
        unsafe { sys::kiln_test_answer(self.t, address.as_ptr(), status, body.as_ptr().cast(), body.len()) }
    }
    /// What the app's players play at this address (or all that start so, with `*` at the end): silence as long as this,
    /// by the clock of the test. What has no sound here fails as without a connection.
    pub fn sound(&self, address: &str, duration_ms: i64) {
        let address = CString::new(address).expect("an address without a NUL");
        unsafe { sys::kiln_test_sound(self.t, address.as_ptr(), duration_ms) }
    }
    /// The app lacks this permission until it asks for it; this is what the user answers. It holds all others.
    pub fn permission(&self, permission: &str, granted: bool) {
        let permission = CString::new(permission).expect("a permission without a NUL");
        unsafe { sys::kiln_test_permission(self.t, permission.as_ptr(), granted) }
    }
    /// What the user picks from now on, as addresses (`file:///...`): files, pictures, a folder, or where something is
    /// saved. Until then, and with none, they go back without.
    pub fn picks(&self, uris: &[&str]) {
        let uris: Vec<_> = uris.iter().map(|u| CString::new(*u).expect("an address without a NUL")).collect();
        let uris: Vec<_> = uris.iter().map(|u| u.as_ptr()).collect();
        unsafe { sys::kiln_test_picks(self.t, uris.as_ptr(), uris.len()) }
    }
    /// Stops the clock that animations run by; then only [`advance`](Self::advance) moves it.
    pub fn stop_clock(&self) { unsafe { sys::kiln_test_set_clock_stopped(self.t, true) } }
    pub fn start_clock(&self) { unsafe { sys::kiln_test_set_clock_stopped(self.t, false) } }
    #[track_caller]
    pub fn advance(&self, ms: i64) { self.check(unsafe { sys::kiln_test_advance(self.t, ms) }) }
    /// A finger's way across a touch pad beside the screen, of this size and in its own pixels, for what has the focus.
    #[track_caller]
    pub fn swipe_pad(&self, axis: impl Into<sys::kiln_touch_pad_axis>, pad: (i32, i32), from: (f32, f32), to: (f32, f32)) {
        let at = |(x, y)| sys::kiln_offset { x, y };
        self.check(unsafe { sys::kiln_test_swipe_pad(self.t, axis.into(), sys::kiln_int_size { width: pad.0, height: pad.1 }, at(from), at(to)) })
    }
    /// For what another thread does; up to 5 seconds.
    #[track_caller]
    pub fn wait_until(&self, condition: impl FnMut() -> bool + 'static) {
        self.check(unsafe { sys::kiln_test_wait_until(self.t, condition.into_callback(), PATIENCE) })
    }
    /// What is on screen, as text.
    pub fn tree(&self) -> String { from_c(unsafe { sys::kiln_test_tree(self.t) }) }
}
impl Drop for Test {
    fn drop(&mut self) { unsafe { sys::kiln_test_close(self.t) } }
}

/// What to look for: it is looked up again at each call.
#[derive(Clone, Copy)]
pub struct Node<'t> { test: &'t Test, n: *mut sys::kiln_test_node }

impl<'t> Node<'t> {
    #[track_caller]
    fn act(self, good: bool) -> Self { self.test.check(good); self }

    /// Of several, the one at this place from the top.
    pub fn at(self, index: i32) -> Self { Self { n: unsafe { sys::kiln_test_node_at(self.n, index) }, ..self } }
    /// Only those inside another.
    pub fn inside(self, outer: Node<'t>) -> Self { Self { n: unsafe { sys::kiln_test_node_inside(self.n, outer.n) }, ..self } }

    pub fn count(self) -> i32 { unsafe { sys::kiln_test_node_count(self.n) } }
    pub fn exists(self) -> bool { unsafe { sys::kiln_test_node_exists(self.n) } }
    /// In the window, and not scrolled away.
    pub fn is_shown(self) -> bool { unsafe { sys::kiln_test_node_is_shown(self.n) } }
    pub fn is_enabled(self) -> bool { unsafe { sys::kiln_test_node_is_enabled(self.n) } }
    pub fn is_on(self) -> bool { unsafe { sys::kiln_test_node_is_on(self.n) } }
    pub fn is_selected(self) -> bool { unsafe { sys::kiln_test_node_is_selected(self.n) } }
    pub fn is_focused(self) -> bool { unsafe { sys::kiln_test_node_is_focused(self.n) } }
    /// Its texts, with ", " between them; what is typed, of a text field.
    pub fn content(self) -> Option<String> { from_c_opt(unsafe { sys::kiln_test_node_content(self.n) }) }
    /// In dp, from the window's corner.
    pub fn bounds(self) -> sys::kiln_rect { unsafe { sys::kiln_test_node_bounds(self.n) } }

    #[track_caller]
    pub fn assert_exists(self) -> Self { assert!(self.exists(), "it is not there. There is:\n{}", self.test.tree()); self }
    #[track_caller]
    pub fn assert_gone(self) { assert!(!self.exists(), "it is still there:\n{}", self.test.tree()) }
    #[track_caller]
    pub fn assert_content(self, content: &str) -> Self {
        let now = self.content();
        assert!(now.as_deref() == Some(content), "it has {now:?}, not {content:?}:\n{}", self.test.tree());
        self
    }

    #[track_caller]
    pub fn click(self) -> Self { self.act(unsafe { sys::kiln_test_node_click(self.n) }) }
    #[track_caller]
    pub fn long_click(self) -> Self { self.act(unsafe { sys::kiln_test_node_long_click(self.n) }) }
    /// A finger's way across it, in dp.
    #[track_caller]
    pub fn swipe(self, dx: f32, dy: f32) -> Self { self.act(unsafe { sys::kiln_test_node_swipe(self.n, dx, dy) }) }
    /// Scrolls what it is in until it shows.
    #[track_caller]
    pub fn scroll_to(self) -> Self { self.act(unsafe { sys::kiln_test_node_scroll_to(self.n) }) }
    /// A lazy list or grid, to an item that may not be there yet.
    #[track_caller]
    pub fn scroll_to_index(self, index: i32) -> Self { self.act(unsafe { sys::kiln_test_node_scroll_to_index(self.n, index) }) }
    /// Types at the cursor.
    #[track_caller]
    pub fn type_text(self, text: &str) -> Self {
        let text = CString::new(text).expect("text without a NUL");
        self.act(unsafe { sys::kiln_test_node_type(self.n, text.as_ptr()) })
    }
    /// In place of all that is typed.
    #[track_caller]
    pub fn set_text(self, text: &str) -> Self {
        let text = CString::new(text).expect("text without a NUL");
        self.act(unsafe { sys::kiln_test_node_set_text(self.n, text.as_ptr()) })
    }
    /// The keyboard's action key, which the field names with `ime_action`: Search, Done, ...
    #[track_caller]
    pub fn submit(self) -> Self { self.act(unsafe { sys::kiln_test_node_submit(self.n) }) }
    /// Presses a key and lets it go, for what has the focus: one of Android's `KEYCODE_*` numbers.
    #[track_caller]
    pub fn press_key(self, key_code: i32) -> Self { self.press_key_with(key_code, 0) }
    /// The same with Shift (0x1), Alt (0x2) or Ctrl (0x1000) held.
    #[track_caller]
    pub fn press_key_with(self, key_code: i32, meta_state: u32) -> Self { self.act(unsafe { sys::kiln_test_node_press_key(self.n, key_code, meta_state) }) }
    /// Turns a watch's dial, for what has the focus: how far that scrolls, in dp.
    #[track_caller]
    pub fn rotate(self, dx: f32, dy: f32) -> Self { self.act(unsafe { sys::kiln_test_node_rotate(self.n, dx, dy) }) }
    /// Drops a text on it.
    #[track_caller]
    pub fn drop_text(self, text: &str) -> Self {
        let text = CString::new(text).unwrap();
        self.act(unsafe { sys::kiln_test_node_drop(self.n, c"text/plain".as_ptr(), text.as_ptr(), std::ptr::null()) })
    }
    /// Drops what is at this address on it, as a picture: `drop_uri("image/png", "content://picture")`.
    #[track_caller]
    pub fn drop_uri(self, mime_type: &str, uri: &str) -> Self {
        let (mime_type, uri) = (CString::new(mime_type).unwrap(), CString::new(uri).unwrap());
        self.act(unsafe { sys::kiln_test_node_drop(self.n, mime_type.as_ptr(), std::ptr::null(), uri.as_ptr()) })
    }
    /// Until it is there: for what another thread brings, up to 5 seconds.
    #[track_caller]
    pub fn wait(self) -> Self { self.act(unsafe { sys::kiln_test_node_wait(self.n, PATIENCE) }) }
    #[track_caller]
    pub fn wait_gone(self) { self.act(unsafe { sys::kiln_test_node_wait_gone(self.n, PATIENCE) }); }
}
