use crate::{here, sys, AnalysisOptions, Camera, CameraOptions, CStrBuf};

/// Optional per-use-case settings. `None` keeps the camera template or device quirk.
#[derive(Clone, Copy, Debug, Default, Eq, PartialEq)]
pub struct CameraSessionFeatures {
    pub preview_stabilization: Option<bool>,
    pub video_stabilization: Option<bool>,
    pub analysis_pixel_shift: Option<bool>,
}

/// Remembers the requested use cases. Explicit video or analysis settings require that use case.
#[track_caller]
pub fn remember_configured_camera(id: &str, camera: CameraOptions, analysis: Option<AnalysisOptions>,
                                  features: CameraSessionFeatures) -> Option<Camera> {
    use sys::kiln_camera_feature_setting::*;
    let setting = |value| match value {
        None => KILN_CAMERA_FEATURE_DEFAULT as i32,
        Some(false) => KILN_CAMERA_FEATURE_DISABLED as i32,
        Some(true) => KILN_CAMERA_FEATURE_ENABLED as i32,
    };
    let f = sys::kiln_camera_session_features {
        size: std::mem::size_of::<sys::kiln_camera_session_features>(),
        preview_stabilization: setting(features.preview_stabilization),
        video_stabilization: setting(features.video_stabilization),
        analysis_pixel_shift: setting(features.analysis_pixel_shift),
    };
    let a = analysis.map(AnalysisOptions::to_ffi);
    let id = CStrBuf::new(id);
    let p = unsafe { sys::kiln_remember_configured_camera(here(), id.ptr(), &camera.to_ffi(),
                                                         a.as_ref().map_or(std::ptr::null(), |a| a), &f) };
    (!p.is_null()).then_some(Camera(p))
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
#[repr(i32)]
pub enum StabilizationMode { Off = 0, Video = 1, Preview = 2 }

/// Checks a declared capability for ordinary Camera2, not the feasibility of a stream combination.
pub fn camera_supports_stabilization(id: &str, mode: StabilizationMode) -> bool {
    let id = CStrBuf::new(id);
    unsafe { sys::kiln_camera_supports_stabilization(id.ptr(), mode as i32) }
}

impl Camera {
    /// The mode reported by the camera, or `None` without a result for an explicit request.
    pub fn stabilization(&self) -> Option<StabilizationMode> {
        let mut mode = 0;
        if !unsafe { sys::kiln_camera_get_stabilization(self.0, &mut mode) } { return None; }
        match mode {
            0 => Some(StabilizationMode::Off),
            1 => Some(StabilizationMode::Video),
            2 => Some(StabilizationMode::Preview),
            _ => None,
        }
    }
}
