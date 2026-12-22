//! The app below its content: its density, and drawing whole frames by hand without elements.
use crate::{guard, sys, CStrBuf};
use std::ffi::c_void;

/// The version of the C interface the library has; `sys::KILN_ABI_VERSION` is the one built against.
pub fn abi_version() -> i32 { unsafe { sys::kiln_abi_version() } }

/// The app `kiln_main` is given.
#[derive(Clone, Copy)]
pub struct App(*mut sys::kiln_app);
impl From<*mut sys::kiln_app> for App { fn from(p: *mut sys::kiln_app) -> Self { App(p) } }
impl App {
    pub fn raw(&self) -> *mut sys::kiln_app { self.0 }
    /// px in a dp.
    pub fn density(&self) -> f32 { unsafe { sys::kiln_app_density(self.0) } }
    /// The text size chosen in the phone's settings; 1 is regular.
    pub fn font_scale(&self) -> f32 { unsafe { sys::kiln_app_font_scale(self.0) } }
    pub fn request_frame(&self) { unsafe { sys::kiln_app_request_frame(self.0) } }
    /// In place of content: `f(frame, seconds)` draws each frame that was requested.
    pub fn on_frame(&self, f: impl FnMut(&mut Frame, f64) + 'static) {
        unsafe extern "C" fn call<F: FnMut(&mut Frame, f64)>(user: *mut c_void, frame: *mut sys::kiln_frame, time: f64) {
            guard(|| unsafe { (*user.cast::<F>())(&mut Frame(frame), time) })
        }
        fn thunk<F: FnMut(&mut Frame, f64)>(_: &F) -> unsafe extern "C" fn(*mut c_void, *mut sys::kiln_frame, f64) { call::<F> }
        let on_frame = Some(thunk(&f));
        // The app lasts as long as the process, and so does this.
        let user = Box::into_raw(Box::new(f)).cast();
        let c = sys::kiln_app_callbacks { size: std::mem::size_of::<sys::kiln_app_callbacks>(), user, on_frame };
        unsafe { sys::kiln_app_set_callbacks(self.0, &c) }
    }
    /// A text ready to draw, no wider than `width` px.
    pub fn paragraph(&self, text: &str, size_sp: f32, width: f32) -> Paragraph {
        let t = CStrBuf::new(text);
        Paragraph(unsafe { sys::kiln_paragraph_new(self.0, t.ptr(), size_sp, width) })
    }
}

/// A frame being drawn: px, y down, colours 0xAARRGGBB.
pub struct Frame(*mut sys::kiln_frame);
impl Frame {
    pub fn size(&self) -> (f32, f32) {
        let (mut w, mut h) = (0.0, 0.0);
        unsafe { sys::kiln_frame_size(self.0, &mut w, &mut h) };
        (w, h)
    }
    pub fn clear(&mut self, argb: u32) { unsafe { sys::kiln_frame_clear(self.0, argb) } }
    pub fn fill_rect(&mut self, x: f32, y: f32, width: f32, height: f32, argb: u32, corner_radius: f32) {
        unsafe { sys::kiln_frame_fill_rect(self.0, x, y, width, height, argb, corner_radius) }
    }
    pub fn draw_paragraph(&mut self, p: &Paragraph, x: f32, y: f32, argb: u32) { unsafe { sys::kiln_frame_draw_paragraph(self.0, p.0, x, y, argb) } }
}

/// A text ready to draw on a [`Frame`].
pub struct Paragraph(*mut sys::kiln_paragraph);
impl Drop for Paragraph { fn drop(&mut self) { unsafe { sys::kiln_paragraph_free(self.0) } } }
impl Paragraph {
    pub fn width(&self) -> f32 { unsafe { sys::kiln_paragraph_width(self.0) } }
    pub fn height(&self) -> f32 { unsafe { sys::kiln_paragraph_height(self.0) } }
    pub fn line_count(&self) -> i32 { unsafe { sys::kiln_paragraph_line_count(self.0) } }
}
