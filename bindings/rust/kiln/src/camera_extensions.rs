use crate::{here, sys, CStrBuf, Camera};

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
}

impl Default for CameraOptions {
    fn default() -> Self {
        Self { image_capture: false, video_capture: false, auto_rotation: false, capture_mode: 1,
               flash_mode: 2, extension_mode: 0, image_capture_format: 0 }
    }
}

/// A camera remembered at the call. Invalid options return `None`; async camera errors appear
/// in `Camera::state()`. Changing options replaces the previous session.
#[track_caller]
pub fn remember_camera_with_options(camera_id: &str, options: CameraOptions) -> Option<Camera> {
    let id = CStrBuf::new(camera_id);
    let options = sys::kiln_camera_options {
        size: std::mem::size_of::<sys::kiln_camera_options>(),
        image_capture: options.image_capture,
        video_capture: options.video_capture,
        auto_rotation_enabled: options.auto_rotation,
        capture_mode: options.capture_mode,
        flash_mode: options.flash_mode,
        extension_mode: options.extension_mode,
        image_capture_format: options.image_capture_format,
    };
    let ptr = unsafe { sys::kiln_remember_camera_with_options(here(), id.ptr(), &options) };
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
