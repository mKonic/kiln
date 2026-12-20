//! Borrowed camera analysis frames. Camera controls stay on the UI thread.
use crate::{here, sys, Camera, CameraOptions, CStrBuf, IntoCallback};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(i32)]
pub enum AnalysisFormat { Yuv420 = 1, Rgba8888 = 2, Nv21 = 3, Private = 4 }

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(i32)]
pub enum AnalysisBackpressure { KeepLatest = 0, BlockProducer = 1 }

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(i32)]
pub enum AnalysisCoordinates { Original = 0, ViewReferenced = 1, Sensor = 2 }

#[derive(Clone, Copy, Debug)]
pub struct AnalysisOptions {
    pub format: AnalysisFormat,
    pub target_size: (i32, i32),
    pub backpressure: AnalysisBackpressure,
    pub queue_depth: i32,
    pub coordinates: AnalysisCoordinates,
    pub rotate_output: bool,
}
impl Default for AnalysisOptions {
    fn default() -> Self {
        Self { format: AnalysisFormat::Yuv420, target_size: (640, 480), backpressure: AnalysisBackpressure::KeepLatest,
            queue_depth: 6, coordinates: AnalysisCoordinates::Original, rotate_output: false }
    }
}

impl AnalysisOptions {
    pub(crate) fn to_ffi(self) -> sys::kiln_camera_analysis_options {
        sys::kiln_camera_analysis_options {
            size: std::mem::size_of::<sys::kiln_camera_analysis_options>(), format: self.format as i32,
            target_width: self.target_size.0, target_height: self.target_size.1,
            backpressure: self.backpressure as i32, queue_depth: self.queue_depth,
            coordinates: self.coordinates as i32, rotate_output: self.rotate_output,
        }
    }
}

#[track_caller]
pub fn remember_camera_with_analysis(id: &str, camera: CameraOptions, analysis: AnalysisOptions) -> Option<Camera> {
    let id = CStrBuf::new(id);
    let p = unsafe { sys::kiln_remember_camera_with_analysis(here(), id.ptr(), &camera.to_ffi(), &analysis.to_ffi()) };
    (!p.is_null()).then_some(Camera(p))
}

pub fn camera_supports_private_analysis(id: &str) -> bool {
    let id = CStrBuf::new(id);
    unsafe { sys::kiln_camera_supports_private_analysis(id.ptr()) }
}

pub struct AnalysisPlane<'a> {
    pub data: &'a [u8],
    pub row_stride: i32,
    pub pixel_stride: i32,
}

/// Valid only during the installed analyzer callback.
pub struct AnalysisFrame<'a>(&'a sys::kiln_camera_analysis_frame, crate::FlashState);
impl AnalysisFrame<'_> {
    pub fn format(&self) -> Option<AnalysisFormat> {
        match self.0.format { 1 => Some(AnalysisFormat::Yuv420), 2 => Some(AnalysisFormat::Rgba8888),
            3 => Some(AnalysisFormat::Nv21), 4 => Some(AnalysisFormat::Private), _ => None }
    }
    pub fn size(&self) -> (i32, i32) { (self.0.width, self.0.height) }
    pub fn rotation_degrees(&self) -> i32 { self.0.rotation_degrees }
    pub fn timestamp_ns(&self) -> i64 { self.0.timestamp_ns }
    /// The Camera2 flash result matched to this frame, or Unknown if unavailable.
    pub fn flash_state(&self) -> crate::FlashState { self.1 }
    /// Crop in delivered buffer coordinates, as [left, top, right, bottom].
    pub fn crop(&self) -> [i32; 4] { [self.0.crop_left, self.0.crop_top, self.0.crop_right, self.0.crop_bottom] }
    pub fn sensor_to_buffer(&self) -> Option<[f32; 9]> { self.0.has_sensor_to_buffer.then_some(self.0.sensor_to_buffer) }
    /// Sensor mode maps buffer to sensor; ViewReferenced maps sensor to preview-local pixels.
    pub fn coordinate_transform(&self) -> Option<[f32; 9]> { self.0.has_coordinate_transform.then_some(self.0.coordinate_transform) }
    pub fn plane_count(&self) -> usize { self.0.plane_count.clamp(0, 3) as usize }
    pub fn plane(&self, i: usize) -> Option<AnalysisPlane<'_>> {
        if i >= self.plane_count() { return None; }
        let p = &self.0.planes[i];
        if p.data.is_null() || p.size > isize::MAX as usize { return None; }
        // The C bridge holds the camera image until the callback returns.
        Some(AnalysisPlane { data: unsafe { std::slice::from_raw_parts(p.data, p.size) },
            row_stride: p.row_stride, pixel_stride: p.pixel_stride })
    }
    /// Borrowed Android `AHardwareBuffer*` for PRIVATE. Finish all GPU reads before returning.
    pub fn hardware_buffer(&self) -> Option<std::ptr::NonNull<std::ffi::c_void>> { std::ptr::NonNull::new(self.0.hardware_buffer) }
}

impl Camera {
    /// Install on UI, run on the analysis worker. Post results without waiting on UI.
    pub fn set_analyzer(&self, mut f: impl for<'frame> FnMut(AnalysisFrame<'frame>) + Send + 'static) {
        let callback = (move |p: *const sys::kiln_camera_analysis_frame, flash: i32| {
            if let Some(frame) = unsafe { p.as_ref() } {
                f(AnalysisFrame(frame, crate::FlashState::from_capture_value(flash)));
            }
        }).into_callback();
        unsafe { sys::kiln_camera_set_analyzer_with_metadata(self.0, callback) }
    }
    pub fn clear_analyzer(&self) { unsafe { sys::kiln_camera_set_analyzer(self.0, Default::default()) } }
    pub fn set_analysis_target_rotation(&self, degrees: i32) { unsafe { sys::kiln_camera_set_analysis_target_rotation(self.0, degrees) } }
}
