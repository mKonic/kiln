use crate::{here, sys, CStrBuf, Camera, FlashState, IntoCallback};

/// Options for a remembered camera session. Extension modes use CameraX's integers, including
/// vendor-defined values. Zero is a regular camera; default capture format is JPEG.
#[derive(Clone, Copy, Debug)]
pub struct CameraOptions {
    pub image_capture: bool,
    pub video_capture: bool,
    pub auto_rotation: bool,
    pub capture_mode: i32,
    pub flash_mode: i32,
    pub extension_mode: i32,
    pub image_capture_format: i32,
    pub postview_enabled: bool,
}

impl Default for CameraOptions {
    fn default() -> Self {
        Self { image_capture: false, video_capture: false, auto_rotation: false, capture_mode: 1,
               flash_mode: 2, extension_mode: 0, image_capture_format: 0, postview_enabled: false }
    }
}

/// A camera remembered at the call. Invalid options return `None`; async camera errors appear
/// in `Camera::state()`. Changing options replaces the previous session.
impl CameraOptions {
    pub(crate) fn to_ffi(&self) -> sys::kiln_camera_options {
        sys::kiln_camera_options {
            size: std::mem::size_of::<sys::kiln_camera_options>(),
            image_capture: self.image_capture,
            video_capture: self.video_capture,
            auto_rotation_enabled: self.auto_rotation,
            capture_mode: self.capture_mode,
            flash_mode: self.flash_mode,
            extension_mode: self.extension_mode,
            image_capture_format: self.image_capture_format,
            still_options: if self.postview_enabled { sys::kiln_camera_still_option::KILN_CAMERA_STILL_POSTVIEW as u64 } else { 0 },
        }
    }
}

#[repr(i32)]
#[derive(Clone, Copy, Debug, Default, Eq, PartialEq)]
pub enum CameraMirrorMode {
    Off = 0,
    On = 1,
    #[default]
    OnFrontOnly = 2,
}

#[track_caller]
pub fn remember_camera_with_options(camera_id: &str, options: CameraOptions) -> Option<Camera> {
    let id = CStrBuf::new(camera_id);
    let ptr = unsafe { sys::kiln_remember_camera_with_options(here(), id.ptr(), &options.to_ffi()) };
    (!ptr.is_null()).then_some(Camera(ptr))
}

pub fn camera_extension_available(camera_id: &str, mode: i32) -> bool {
    let id = CStrBuf::new(camera_id);
    unsafe { sys::kiln_camera_is_extension_available(id.ptr(), mode) }
}

/// The estimated minimum and maximum JPEG capture latency in milliseconds.
pub fn estimated_capture_latency(camera_id: &str, mode: i32) -> Option<(i64, i64)> {
    let id = CStrBuf::new(camera_id);
    let mut latency = sys::kiln_camera_latency_range { minimum_ms: 0, maximum_ms: 0 };
    unsafe { sys::kiln_camera_estimated_capture_latency_range(id.ptr(), mode, &mut latency) }
        .then_some((latency.minimum_ms, latency.maximum_ms))
}

#[derive(Clone, Copy, Debug, Default, Eq, PartialEq)]
pub struct ExtensionState {
    pub strength: Option<i32>,
    pub mode: Option<i32>,
}

#[derive(Clone, Copy, Debug, Default, Eq, PartialEq)]
pub struct CaptureLatency {
    pub capture_ms: Option<i64>,
    pub processing_ms: Option<i64>,
}

impl Camera {
    pub fn extension_state(&self) -> ExtensionState {
        let mut state = sys::kiln_camera_extension_state { has_strength: false, has_mode: false, strength: 0, mode: 0 };
        unsafe { sys::kiln_camera_get_extension_state(self.0, &mut state) };
        ExtensionState { strength: state.has_strength.then_some(state.strength), mode: state.has_mode.then_some(state.mode) }
    }
    pub fn set_extension_strength(&self, strength: i32) -> bool {
        unsafe { sys::kiln_camera_set_extension_strength(self.0, strength) }
    }
    pub fn realtime_capture_latency(&self) -> CaptureLatency {
        let mut latency = sys::kiln_camera_capture_latency { capture_ms: 0, processing_ms: 0, has_capture: false, has_processing: false };
        unsafe { sys::kiln_camera_get_realtime_capture_latency(self.0, &mut latency) };
        CaptureLatency { capture_ms: latency.has_capture.then_some(latency.capture_ms),
                         processing_ms: latency.has_processing.then_some(latency.processing_ms) }
    }
}

#[derive(Clone, Copy, Debug, Default, Eq, PartialEq)]
pub struct ExtensionControls {
    pub zoom_ratio: bool,
    pub crop_region: bool,
    pub autofocus: bool,
    pub af_regions: bool,
    pub ae_regions: bool,
    pub awb_regions: bool,
    pub flash: bool,
    pub torch: bool,
    pub exposure_compensation: bool,
    pub ae_lock: bool,
    pub awb_lock: bool,
}

#[derive(Clone, Debug, Default, Eq, PartialEq)]
pub struct ExtensionCapabilities {
    pub preview: Vec<(i32, i32)>,
    pub jpeg: Vec<(i32, i32)>,
    pub yuv_still: Vec<(i32, i32)>,
    pub jpeg_ultra_hdr: Vec<(i32, i32)>,
    pub strength: bool,
    pub current_mode: bool,
    pub postview: bool,
    pub capture_progress: bool,
    pub controls: ExtensionControls,
}

fn copy_sizes(s: sys::kiln_camera_sizes) -> Vec<(i32, i32)> {
    if s.count == 0 || s.items.is_null() { return Vec::new(); }
    unsafe { std::slice::from_raw_parts(s.items, s.count) }.iter().map(|s| (s.width, s.height)).collect()
}

#[derive(Clone, Debug, Default, Eq, PartialEq)]
pub struct RawCaptureCapabilities {
    pub raw: Vec<(i32, i32)>,
    pub simultaneous_jpeg: bool,
}

/// Declared ordinary RAW_SENSOR sizes usable for DNG capture, if available.
pub fn raw_capture_capabilities(camera_id: &str) -> Option<RawCaptureCapabilities> {
    let id = CStrBuf::new(camera_id);
    let output = std::rc::Rc::new(std::cell::RefCell::new(None));
    let target = output.clone();
    let callback = move |p: *const sys::kiln_camera_raw_capabilities| {
        if let Some(c) = unsafe { p.as_ref() } {
            *target.borrow_mut() = Some(RawCaptureCapabilities { raw: copy_sizes(c.raw), simultaneous_jpeg: c.simultaneous_jpeg });
        }
    };
    unsafe { sys::kiln_camera_query_raw_capabilities(id.ptr(), callback.into_callback()) };
    let result = output.borrow_mut().take();
    result
}

/// Copies declared output sizes and controls. A supported mode does not guarantee every
/// combination can configure. YUV still sizes do not imply ImageAnalysis support.
pub fn extension_capabilities(camera_id: &str, mode: i32) -> Option<ExtensionCapabilities> {
    use std::cell::RefCell;
    use std::rc::Rc;
    let id = CStrBuf::new(camera_id);
    let output = Rc::new(RefCell::new(None));
    let target = output.clone();
    let callback = move |p: *const sys::kiln_camera_extension_capabilities| {
        let Some(c) = (unsafe { p.as_ref() }) else { return; };
        *target.borrow_mut() = Some(ExtensionCapabilities {
            preview: copy_sizes(c.preview), jpeg: copy_sizes(c.jpeg), yuv_still: copy_sizes(c.yuv_still), jpeg_ultra_hdr: copy_sizes(c.jpeg_ultra_hdr),
            strength: c.strength, current_mode: c.current_mode, postview: c.postview, capture_progress: c.capture_progress,
            controls: ExtensionControls { zoom_ratio: c.zoom_ratio, crop_region: c.crop_region, autofocus: c.autofocus,
                af_regions: c.af_regions, ae_regions: c.ae_regions, awb_regions: c.awb_regions, flash: c.flash, torch: c.torch,
                exposure_compensation: c.exposure_compensation, ae_lock: c.ae_lock, awb_lock: c.awb_lock },
        });
    };
    unsafe { sys::kiln_camera_query_extension_capabilities(id.ptr(), mode, callback.into_callback()) };
    let result = output.borrow_mut().take();
    result
}

/// A provisional bitmap which can be retained past its callback.
pub struct PostviewBitmap(*mut sys::kiln_image_bitmap);
impl PostviewBitmap {
    pub fn width(&self) -> i32 { unsafe { sys::kiln_image_bitmap_width(self.0) } }
    pub fn height(&self) -> i32 { unsafe { sys::kiln_image_bitmap_height(self.0) } }
    pub fn as_ptr(&self) -> *const sys::kiln_image_bitmap { self.0 }
}
impl Clone for PostviewBitmap {
    fn clone(&self) -> Self { Self(unsafe { sys::kiln_image_bitmap_retain(self.0) }) }
}
impl Drop for PostviewBitmap {
    fn drop(&mut self) { unsafe { sys::kiln_image_bitmap_release(self.0) } }
}

pub enum PictureEvent<'a> {
    Started,
    Progress(i32),
    Postview(PostviewBitmap),
    Finished { error: i32, message: String, saved_uri: String, jpeg: &'a [u8], rotation: i32, format: i32 },
}

/// A picture event with the optional in-memory DNG or its saved path. The JPEG event shape
/// remains available through `event`, including STARTED, progress and postview when supported.
pub struct PictureEventWithDng<'a> {
    pub event: PictureEvent<'a>,
    pub dng: &'a [u8],
    pub saved_raw_uri: String,
}

fn picture_event(e: &sys::kiln_camera_picture_event) -> Option<PictureEvent<'_>> {
    use crate::from_c;
    use sys::kiln_camera_picture_event_kind::*;
    Some(match e.kind {
        x if x == KILN_CAMERA_PICTURE_STARTED as i32 => PictureEvent::Started,
        x if x == KILN_CAMERA_PICTURE_PROGRESS as i32 => PictureEvent::Progress(e.progress),
        x if x == KILN_CAMERA_PICTURE_POSTVIEW as i32 && !e.postview.is_null() => {
            PictureEvent::Postview(PostviewBitmap(unsafe { sys::kiln_image_bitmap_retain(e.postview) }))
        }
        x if x == KILN_CAMERA_PICTURE_FINISHED as i32 => {
            let jpeg = if e.jpeg.is_null() || e.jpeg_size == 0 { &[] } else {
                unsafe { std::slice::from_raw_parts(e.jpeg, e.jpeg_size) }
            };
            PictureEvent::Finished { error: e.error, message: from_c(e.message), saved_uri: from_c(e.saved_uri),
                                     jpeg, rotation: e.rotation, format: e.format }
        }
        _ => return None,
    })
}

fn picture_event_with_dng(e: &sys::kiln_camera_picture_event_with_dng) -> Option<PictureEventWithDng<'_>> {
    let event = picture_event(&e.event)?;
    let dng = if e.dng.is_null() || e.dng_size == 0 { &[] } else {
        unsafe { std::slice::from_raw_parts(e.dng, e.dng_size) }
    };
    Some(PictureEventWithDng { event, dng, saved_raw_uri: crate::from_c(e.saved_raw_uri) })
}

/// A one-shot readiness signal that can be moved to another thread. Dropping it lets the
/// camera's UI deadline expire normally.
pub struct ScreenFlashReady(u64);
impl ScreenFlashReady {
    pub fn ready(self) { unsafe { sys::kiln_camera_screen_flash_ready(self.0) } }
}

pub enum ScreenFlashEvent {
    Apply { expiration_ms: i64, ready: ScreenFlashReady },
    Clear,
}

/// Where to deliver one still. RAW-only uses the primary destination.
pub enum StillDestination<'a> {
    Memory,
    File(&'a str),
    MediaStore {
        collection_uri: Option<&'a str>,
        content_values: &'a [(&'a str, crate::MediaStoreValue<'a>)],
    },
    /// Owned callback running on a capture I/O worker. The bytes cannot outlive this call.
    Stream(Box<dyn FnMut(&[u8]) -> bool + Send>),
}

#[derive(Clone, Copy, Debug)]
pub struct StillLocation<'a> {
    pub latitude: f64,
    pub longitude: f64,
    pub altitude_meters: Option<f64>,
    pub speed_meters_per_second: Option<f64>,
    pub time_ms: Option<i64>,
    pub provider: Option<&'a str>,
}

#[derive(Clone, Copy, Debug, Default)]
pub struct StillSaveMetadata<'a> {
    pub reversed_horizontal: bool,
    pub reversed_vertical: bool,
    pub location: Option<StillLocation<'a>>,
}

fn pack_still_destination(destination: StillDestination<'_>) -> (sys::kiln_camera_still_destination, Option<CStrBuf>, Vec<CStrBuf>, Vec<sys::kiln_media_store_value>) {
    use sys::kiln_camera_still_destination_kind::*;
    let mut out = sys::kiln_camera_still_destination::default();
    let mut name = None;
    let (mut strings, mut columns) = (Vec::new(), Vec::new());
    match destination {
        StillDestination::Memory => {},
        StillDestination::File(path) => {
            name = Some(CStrBuf::new(path));
            out.kind = KILN_CAMERA_STILL_FILE as i32;
            out.file = name.as_ref().unwrap().ptr();
        }
        StillDestination::MediaStore { collection_uri, content_values } => {
            name = collection_uri.map(CStrBuf::new);
            (strings, columns) = crate::recording::pack_media_store_values(content_values);
            out.kind = KILN_CAMERA_STILL_MEDIA_STORE as i32;
            out.collection_uri = name.as_ref().map_or(std::ptr::null(), CStrBuf::ptr);
            out.content_values = columns.as_ptr();
            out.content_value_count = columns.len();
        }
        StillDestination::Stream(mut write) => {
            out.kind = KILN_CAMERA_STILL_STREAM as i32;
            let callback = move |bytes: *const u8, size: usize| {
                if bytes.is_null() || size == 0 { return false; }
                write(unsafe { std::slice::from_raw_parts(bytes, size) })
            };
            out.write = callback.into_callback();
        }
    }
    (out, name, strings, columns)
}

impl Camera {
    /// Save independently to file, a new MediaStore row, a caller stream, or memory.
    /// Non-paired capture must use `StillDestination::Memory` for `raw`.
    pub fn take_picture_to(&self, primary: StillDestination<'_>, raw: StillDestination<'_>, display_rotation: i32,
            listener: impl for<'a> FnMut(PictureEventWithDng<'a>, FlashState, sys::kiln_camera_picture_crops) + 'static) {
        self.take_picture_to_with_metadata(primary, raw, display_rotation, None, listener);
    }

    /// Attach explicit EXIF metadata to a saved JPEG without changing the JPEG raster or DNG.
    pub fn take_picture_to_with_metadata(&self, primary: StillDestination<'_>, raw: StillDestination<'_>, display_rotation: i32,
            metadata: Option<StillSaveMetadata<'_>>,
            mut listener: impl for<'a> FnMut(PictureEventWithDng<'a>, FlashState, sys::kiln_camera_picture_crops) + 'static) {
        let provider = metadata.and_then(|m| m.location).and_then(|l| l.provider).map(CStrBuf::new);
        let metadata = metadata.map(|m| {
            let mut out = sys::kiln_camera_still_metadata { reversed_horizontal: m.reversed_horizontal,
                reversed_vertical: m.reversed_vertical, ..Default::default() };
            if let Some(l) = m.location {
                out.has_location = true;
                out.latitude = l.latitude;
                out.longitude = l.longitude;
                out.has_altitude = l.altitude_meters.is_some();
                out.altitude_meters = l.altitude_meters.unwrap_or_default();
                out.has_speed = l.speed_meters_per_second.is_some();
                out.speed_meters_per_second = l.speed_meters_per_second.unwrap_or_default();
                out.has_time = l.time_ms.is_some();
                out.time_ms = l.time_ms.unwrap_or_default();
                out.provider = provider.as_ref().map_or(std::ptr::null(), CStrBuf::ptr);
            }
            out
        });
        let (primary, _primary_name, _primary_strings, _primary_columns) = pack_still_destination(primary);
        let (raw, _raw_name, _raw_strings, _raw_columns) = pack_still_destination(raw);
        let callback = move |p: *const sys::kiln_camera_picture_event_with_dng, flash: i32, crops| {
            if let Some(event) = unsafe { p.as_ref() }.and_then(picture_event_with_dng) {
                listener(event, FlashState::from_capture_value(flash), crops);
            }
        };
        unsafe { sys::kiln_camera_take_picture_to_with_metadata(self.0, primary, raw, display_rotation,
            metadata.as_ref().map_or(std::ptr::null(), std::ptr::from_ref), callback.into_callback()) };
    }

    /// Call on the UI thread before selecting SCREEN on an ordinary front camera.
    pub fn set_screen_flash(&self, mut light: impl FnMut(ScreenFlashEvent) + 'static) {
        use sys::kiln_camera_screen_flash_event::*;
        let callback = move |event: i32, expiration_ms: i64, ready_token: u64| match event {
            x if x == KILN_CAMERA_SCREEN_FLASH_APPLY as i32 =>
                light(ScreenFlashEvent::Apply { expiration_ms, ready: ScreenFlashReady(ready_token) }),
            x if x == KILN_CAMERA_SCREEN_FLASH_CLEAR as i32 => light(ScreenFlashEvent::Clear),
            _ => {},
        };
        unsafe { sys::kiln_camera_set_screen_flash(self.0, callback.into_callback()) };
    }

    /// Unregister for later captures; an active capture still clears its own light.
    pub fn clear_screen_flash(&self) {
        unsafe { sys::kiln_camera_set_screen_flash(self.0, sys::kiln_fn_camera_screen_flash {
            call: None, user: std::ptr::null_mut(), drop: None,
        }) };
    }

    /// `None` returns the encoded JPEG in `Finished` rather than writing a file. Requested
    /// extension events depend on the session and can precede an error instead of a success.
    pub fn take_picture_with_events(&self, file: Option<&str>, display_rotation: i32,
                                    mut listener: impl for<'a> FnMut(PictureEvent<'a>) + 'static) {
        let file = file.map(CStrBuf::new);
        let callback = move |p: *const sys::kiln_camera_picture_event| {
            if let Some(event) = unsafe { p.as_ref() }.and_then(picture_event) { listener(event); }
        };
        unsafe { sys::kiln_camera_take_picture_with_events(self.0, file.as_ref().map_or(std::ptr::null(), CStrBuf::ptr),
                                                            display_rotation, callback.into_callback()) };
    }

    /// For RAW, `file` is its DNG path. For RAW+JPEG, `file` is the JPEG path and `raw_file`
    /// is the DNG path. `None` returns that format's bytes borrowed for the callback.
    pub fn take_picture_with_dng(&self, file: Option<&str>, raw_file: Option<&str>, display_rotation: i32,
                                 mut listener: impl for<'a> FnMut(PictureEventWithDng<'a>) + 'static) {
        let file = file.map(CStrBuf::new);
        let raw_file = raw_file.map(CStrBuf::new);
        let callback = move |p: *const sys::kiln_camera_picture_event_with_dng| {
            if let Some(event) = unsafe { p.as_ref() }.and_then(picture_event_with_dng) { listener(event); }
        };
        unsafe { sys::kiln_camera_take_picture_with_dng(self.0, file.as_ref().map_or(std::ptr::null(), CStrBuf::ptr),
            raw_file.as_ref().map_or(std::ptr::null(), CStrBuf::ptr), display_rotation, callback.into_callback()) };
    }

    /// Includes the finished exposure's actual flash result, if reported by the camera.
    pub fn take_picture_with_metadata(&self, file: Option<&str>, raw_file: Option<&str>, display_rotation: i32,
                                      mut listener: impl for<'a> FnMut(PictureEventWithDng<'a>, FlashState) + 'static) {
        let file = file.map(CStrBuf::new);
        let raw_file = raw_file.map(CStrBuf::new);
        let callback = move |p: *const sys::kiln_camera_picture_event_with_dng, flash: i32| {
            if let Some(event) = unsafe { p.as_ref() }.and_then(picture_event_with_dng) {
                listener(event, FlashState::from_capture_value(flash));
            }
        };
        unsafe { sys::kiln_camera_take_picture_with_metadata(self.0, file.as_ref().map_or(std::ptr::null(), CStrBuf::ptr),
            raw_file.as_ref().map_or(std::ptr::null(), CStrBuf::ptr), display_rotation, callback.into_callback()) };
    }

    /// Set the recording's mirror mode, independent of the preview.
    pub fn set_video_mirror_mode(&self, mode: CameraMirrorMode) -> bool {
        unsafe { sys::kiln_camera_set_video_mirror_mode(self.0, mode as i32) }
    }
    pub fn video_mirror_mode(&self) -> Option<CameraMirrorMode> {
        match unsafe { sys::kiln_camera_get_video_mirror_mode(self.0) } {
            0 => Some(CameraMirrorMode::Off),
            1 => Some(CameraMirrorMode::On),
            2 => Some(CameraMirrorMode::OnFrontOnly),
            _ => None,
        }
    }

    /// Set the preview's mirror mode on Android API 33 and newer.
    pub fn set_preview_mirror_mode(&self, mode: CameraMirrorMode) -> bool {
        unsafe { sys::kiln_camera_set_preview_mirror_mode(self.0, mode as i32) }
    }
    pub fn preview_mirror_mode(&self) -> Option<CameraMirrorMode> {
        match unsafe { sys::kiln_camera_get_preview_mirror_mode(self.0) } {
            0 => Some(CameraMirrorMode::Off),
            1 => Some(CameraMirrorMode::On),
            2 => Some(CameraMirrorMode::OnFrontOnly),
            _ => None,
        }
    }

    /// Set a still-only output ratio in upright coordinates. A bound viewport takes precedence.
    /// Use zero for both dimensions to clear it.
    pub fn set_still_crop_aspect_ratio(&self, width: i32, height: i32, reference_rotation: i32) -> bool {
        unsafe { sys::kiln_camera_set_still_crop_aspect_ratio(self.0, width, height, reference_rotation) }
    }

    /// The crop for a successful in-memory image; `None` when there is no crop.
    pub fn take_picture_with_crop(&self, file: Option<&str>, raw_file: Option<&str>, display_rotation: i32,
            mut listener: impl for<'a> FnMut(PictureEventWithDng<'a>, FlashState, Option<sys::kiln_camera_crop_rect>) + 'static) {
        let file = file.map(CStrBuf::new);
        let raw_file = raw_file.map(CStrBuf::new);
        let callback = move |p: *const sys::kiln_camera_picture_event_with_dng, flash: i32, crop: sys::kiln_camera_crop_rect| {
            if let Some(event) = unsafe { p.as_ref() }.and_then(picture_event_with_dng) {
                let crop = (crop.right > crop.left && crop.bottom > crop.top).then_some(crop);
                listener(event, FlashState::from_capture_value(flash), crop);
            }
        };
        unsafe { sys::kiln_camera_take_picture_with_crop(self.0, file.as_ref().map_or(std::ptr::null(), CStrBuf::ptr),
            raw_file.as_ref().map_or(std::ptr::null(), CStrBuf::ptr), display_rotation, callback.into_callback()) };
    }

    /// Photos with independent in-memory JPEG and RAW crop rectangles.
    pub fn take_picture_with_crops(&self, file: Option<&str>, raw_file: Option<&str>, display_rotation: i32,
            mut listener: impl for<'a> FnMut(PictureEventWithDng<'a>, FlashState, sys::kiln_camera_picture_crops) + 'static) {
        let file = file.map(CStrBuf::new);
        let raw_file = raw_file.map(CStrBuf::new);
        let callback = move |p: *const sys::kiln_camera_picture_event_with_dng, flash: i32, crop: sys::kiln_camera_picture_crops| {
            if let Some(event) = unsafe { p.as_ref() }.and_then(picture_event_with_dng) {
                listener(event, FlashState::from_capture_value(flash), crop);
            }
        };
        unsafe { sys::kiln_camera_take_picture_with_crops(self.0, file.as_ref().map_or(std::ptr::null(), CStrBuf::ptr),
            raw_file.as_ref().map_or(std::ptr::null(), CStrBuf::ptr), display_rotation, callback.into_callback()) };
    }

}
