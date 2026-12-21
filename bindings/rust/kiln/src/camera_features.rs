use crate::{here, sys, AnalysisOptions, Camera, CameraOptions, CStrBuf, IntoCallback};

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
    remember_camera_with_constraints(id, camera, analysis, features, CameraSessionConstraints::default())
}

/// Declared ordinary AE target range (not constrained high speed).
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct CameraFrameRateRange { pub minimum: i32, pub maximum: i32 }

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
#[repr(i32)]
pub enum CameraRecordingQuality { Sd=0, Hd=1, Fhd=2, Qhd=3, Uhd=4 }

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum CameraGroupFeature {
    Stabilization(StabilizationMode), FrameRate(CameraFrameRateRange), Quality(CameraRecordingQuality), Jpeg, UltraHdrJpeg, Hlg10,
}

#[derive(Clone, Copy, Debug, Default)]
pub struct CameraSessionConstraints<'a> {
    pub frame_rate: Option<CameraFrameRateRange>,
    pub required: &'a [CameraGroupFeature],
    pub preferred: &'a [CameraGroupFeature],
}

/// Set whether future bindings may add an internal repeating stream for metering.
pub fn set_default_camera_force_repeating_stream(enabled: bool) {
    unsafe { sys::kiln_camera_set_default_force_repeating_stream(enabled) }
}

/// Cap Camera2 reopen attempts for future bindings. `None` restores the platform defaults.
pub fn set_default_camera_open_retry_ceiling(milliseconds: Option<u64>) -> bool {
    let cap = milliseconds.map_or(-1, |ms| ms.min(i64::MAX as u64) as i64);
    unsafe { sys::kiln_camera_set_default_open_retry_ceiling(cap) }
}

pub fn camera_frame_rate_ranges(id: &str) -> Vec<CameraFrameRateRange> {
    let id = CStrBuf::new(id);
    let count = unsafe { sys::kiln_camera_frame_rate_ranges(id.ptr(), std::ptr::null_mut(), 0) };
    let mut ranges: Vec<_> = (0..count).map(|_| sys::kiln_camera_frame_rate_range { minimum: 0, maximum: 0 }).collect();
    if count == 0 { return Vec::new(); }
    let actual = unsafe { sys::kiln_camera_frame_rate_ranges(id.ptr(), ranges.as_mut_ptr(), count) };
    ranges.into_iter().take(actual).map(|r| CameraFrameRateRange { minimum: r.minimum, maximum: r.maximum }).collect()
}

#[track_caller]
pub fn remember_camera_with_constraints(id: &str, camera: CameraOptions, analysis: Option<AnalysisOptions>,
    features: CameraSessionFeatures, constraints: CameraSessionConstraints<'_>) -> Option<Camera> {
    constrained_camera(id, camera, analysis, features, constraints, false, std::ptr::null(), std::ptr::null())
}

/// VideoCapture without a preview or still stream. Required HLG10 never falls back to SDR.
#[track_caller]
pub fn remember_video_camera_with_constraints(id: &str, camera: CameraOptions,
    constraints: CameraSessionConstraints<'_>) -> Option<Camera> {
    constrained_camera(id, camera, None, CameraSessionFeatures::default(), constraints, true, std::ptr::null(), std::ptr::null())
}

/// Remember a video-only feature group with a sensor viewport. Required HLG10 stays HDR.
#[track_caller]
pub fn remember_video_camera_with_view_port(id: &str, camera: CameraOptions,
    constraints: CameraSessionConstraints<'_>, viewport: &sys::kiln_camera_view_port) -> Option<Camera> {
    constrained_camera(id, camera, None, CameraSessionFeatures::default(), constraints, true, std::ptr::null(), viewport)
}

/// Remember a camera with per-use-case resolution selectors. See `kiln_camera_resolution_options`.
///
/// # Safety
/// Each non-null selector must be valid for the call, and the C ABI takes ownership of any callbacks.
#[track_caller]
pub unsafe fn remember_camera_with_resolutions(id: &str, camera: CameraOptions, analysis: Option<AnalysisOptions>,
    features: CameraSessionFeatures, constraints: CameraSessionConstraints<'_>, resolutions: &sys::kiln_camera_resolution_options) -> Option<Camera> {
    constrained_camera(id, camera, analysis, features, constraints, false, resolutions, std::ptr::null())
}

/// Select the extension's postview size. Delivery requires `camera.postview_enabled`.
///
/// # Safety
/// All selectors and callbacks must be valid for this call. The C ABI consumes the callbacks.
#[track_caller]
pub unsafe fn remember_camera_with_postview_resolution(id: &str, camera: CameraOptions,
    postview: &sys::kiln_camera_resolution_selector, resolutions: Option<&sys::kiln_camera_resolution_options>,
    viewport: Option<&sys::kiln_camera_view_port>) -> Option<Camera> {
    let id = CStrBuf::new(id);
    let p = unsafe { sys::kiln_remember_camera_with_postview_resolution(here(), id.ptr(), &camera.to_ffi(),
        resolutions.map_or(std::ptr::null(), std::ptr::from_ref), viewport.map_or(std::ptr::null(), std::ptr::from_ref), postview) };
    (!p.is_null()).then_some(Camera(p))
}

/// Remember an ordinary camera with a common preview, JPEG and analysis viewport.
#[track_caller]
pub fn remember_camera_with_view_port(id: &str, camera: CameraOptions, analysis: Option<AnalysisOptions>,
    features: CameraSessionFeatures, constraints: CameraSessionConstraints<'_>, viewport: &sys::kiln_camera_view_port) -> Option<Camera> {
    constrained_camera(id, camera, analysis, features, constraints, false, std::ptr::null(), viewport)
}

#[track_caller]
fn constrained_camera(id: &str, camera: CameraOptions, analysis: Option<AnalysisOptions>,
    features: CameraSessionFeatures, constraints: CameraSessionConstraints<'_>, video_only: bool,
    resolutions: *const sys::kiln_camera_resolution_options, viewport: *const sys::kiln_camera_view_port) -> Option<Camera> {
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
    let convert = |feature| {
        use sys::kiln_camera_group_feature_kind::*;
        let (kind, value, maximum_fps) = match feature {
            CameraGroupFeature::Stabilization(mode) => (KILN_CAMERA_GROUP_STABILIZATION, mode as i32, 0),
            CameraGroupFeature::FrameRate(rate) => (KILN_CAMERA_GROUP_FRAME_RATE, rate.minimum, rate.maximum),
            CameraGroupFeature::Quality(quality) => (KILN_CAMERA_GROUP_QUALITY, quality as i32, 0),
            CameraGroupFeature::Hlg10 => (KILN_CAMERA_GROUP_HLG10, 0, 0),
            CameraGroupFeature::Jpeg => (KILN_CAMERA_GROUP_STILL_FORMAT, 0, 0),
            CameraGroupFeature::UltraHdrJpeg => (KILN_CAMERA_GROUP_STILL_FORMAT, 1, 0),
        };
        sys::kiln_camera_group_feature { kind: kind as i32, value, maximum_fps }
    };
    let required: Vec<_> = constraints.required.iter().copied().map(convert).collect();
    let preferred: Vec<_> = constraints.preferred.iter().copied().map(convert).collect();
    let rate = constraints.frame_rate.unwrap_or(CameraFrameRateRange { minimum: 0, maximum: 0 });
    let config = sys::kiln_camera_session_constraints {
        size: std::mem::size_of::<sys::kiln_camera_session_constraints>(),
        frame_rate: sys::kiln_camera_frame_rate_range { minimum: rate.minimum, maximum: rate.maximum },
        required: required.as_ptr(), required_count: required.len(),
        preferred: preferred.as_ptr(), preferred_count: preferred.len(),
    };
    let p = unsafe {
        if video_only {
            sys::kiln_remember_video_camera_with_view_port(here(), id.ptr(), &camera.to_ffi(), &config, viewport)
        } else {
            sys::kiln_remember_camera_with_view_port(here(), id.ptr(), &camera.to_ffi(),
                a.as_ref().map_or(std::ptr::null(), |a| a), &f, &config, resolutions, viewport)
        }
    };
    (!p.is_null()).then_some(Camera(p))
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
#[repr(i32)]
pub enum CameraResolutionOutput { Preview, SecondaryPreview, Analysis, Jpeg, Raw, Video }

impl Camera {
    /// The original configured recorder quality, independent of any viewport crop.
    pub fn selected_video_quality(&self) -> Option<CameraRecordingQuality> {
        use sys::kiln_camera_group_quality::*;
        let mut quality = KILN_CAMERA_GROUP_QUALITY_SD;
        if !unsafe { sys::kiln_camera_get_selected_video_quality(self.0, &mut quality) } { return None; }
        Some(match quality {
            KILN_CAMERA_GROUP_QUALITY_SD => CameraRecordingQuality::Sd,
            KILN_CAMERA_GROUP_QUALITY_HD => CameraRecordingQuality::Hd,
            KILN_CAMERA_GROUP_QUALITY_FHD => CameraRecordingQuality::Fhd,
            KILN_CAMERA_GROUP_QUALITY_QHD => CameraRecordingQuality::Qhd,
            KILN_CAMERA_GROUP_QUALITY_UHD => CameraRecordingQuality::Uhd,
            _ => return None,
        })
    }

    /// The required and accepted preferred features of a successfully bound group.
    pub fn selected_features(&self) -> Option<Vec<sys::kiln_camera_group_feature>> {
        let mut count = 0;
        if !unsafe { sys::kiln_camera_get_selected_features(self.0, std::ptr::null_mut(), 0, &mut count) } {
            return None;
        }
        let mut features = vec![sys::kiln_camera_group_feature { kind: 0, value: 0, maximum_fps: 0 }; count];
        if count > 0 && !unsafe { sys::kiln_camera_get_selected_features(self.0, features.as_mut_ptr(), count, std::ptr::null_mut()) } {
            return None;
        }
        Some(features)
    }

    /// Observe the result once on the UI thread after a successful bind.
    pub fn observe_selected_features(&self, mut listener: impl FnMut(&[sys::kiln_camera_group_feature]) + 'static) -> bool {
        let callback = move |ptr: *const sys::kiln_camera_group_feature, count: usize| {
            let features = if count == 0 { &[] } else { unsafe { std::slice::from_raw_parts(ptr, count) } };
            listener(features);
        };
        unsafe { sys::kiln_camera_observe_selected_features(self.0, callback.into_callback()) }
    }

    /// Negotiated camera buffer metadata, independent of the final display or codec size.
    pub fn resolution_info(&self, output: CameraResolutionOutput, display_rotation: i32) -> Option<sys::kiln_camera_resolution_info> {
        use sys::kiln_camera_resolution_output::*;
        let output = match output {
            CameraResolutionOutput::Preview => KILN_CAMERA_RESOLUTION_OUTPUT_PREVIEW,
            CameraResolutionOutput::SecondaryPreview => KILN_CAMERA_RESOLUTION_OUTPUT_SECONDARY_PREVIEW,
            CameraResolutionOutput::Analysis => KILN_CAMERA_RESOLUTION_OUTPUT_ANALYSIS,
            CameraResolutionOutput::Jpeg => KILN_CAMERA_RESOLUTION_OUTPUT_JPEG,
            CameraResolutionOutput::Raw => KILN_CAMERA_RESOLUTION_OUTPUT_RAW,
            CameraResolutionOutput::Video => KILN_CAMERA_RESOLUTION_OUTPUT_VIDEO,
        };
        let mut info = std::mem::MaybeUninit::uninit();
        unsafe { sys::kiln_camera_get_resolution_info(self.0, output, display_rotation, info.as_mut_ptr()).then(|| info.assume_init()) }
    }
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
#[repr(i32)]
pub enum StabilizationMode { Off = 0, Video = 1, Preview = 2 }

/// Checks a declared capability for ordinary Camera2, not the feasibility of a stream combination.
pub fn camera_supports_stabilization(id: &str, mode: StabilizationMode) -> bool {
    let id = CStrBuf::new(id);
    unsafe { sys::kiln_camera_supports_stabilization(id.ptr(), mode as i32) }
}

/// Optical field of view relative to the default camera of the same facing, or 1 if unavailable.
pub fn camera_intrinsic_zoom_ratio(id: &str) -> f32 {
    let id = CStrBuf::new(id);
    unsafe { sys::kiln_camera_get_intrinsic_zoom_ratio(id.ptr()) }
}

impl Camera {
    /// Optical zoom of the active physical lens reported by the HAL, not the requested zoom.
    pub fn active_intrinsic_zoom_ratio(&self) -> f32 {
        unsafe { sys::kiln_camera_get_active_intrinsic_zoom_ratio(self.0) }
    }
}

/// Flash state measured for this exposure, independent of the request.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum FlashState { Unknown, Fired, Unavailable, NotFired }
impl FlashState {
    pub(crate) fn from_capture_value(value: i32) -> Self {
        match value {
            1 => Self::Fired, 2 => Self::Unavailable, 3 => Self::NotFired, _ => Self::Unknown,
        }
    }
}

/// The HAL can report when the Night extension would help; this is not an active mode.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum NightModeIndicator { Unknown, NotRecommended, Recommended }

pub fn camera_supports_zero_shutter_lag(id: &str) -> bool {
    let id = crate::CStrBuf::new(id);
    unsafe { sys::kiln_camera_supports_zero_shutter_lag(id.ptr()) }
}
pub fn camera_supports_night_mode_indicator(id: &str) -> bool {
    let id = CStrBuf::new(id);
    unsafe { sys::kiln_camera_supports_night_mode_indicator(id.ptr()) }
}

/// Device shutter-sound policy. Does not play the sound.
pub fn camera_must_play_shutter_sound() -> bool {
    unsafe { sys::kiln_camera_must_play_shutter_sound() }
}

impl crate::Camera {
    pub fn night_mode_indicator(&self) -> NightModeIndicator {
        match unsafe { sys::kiln_camera_get_night_mode_indicator(self.0) } {
            1 => NightModeIndicator::NotRecommended,
            2 => NightModeIndicator::Recommended,
            _ => NightModeIndicator::Unknown,
        }
    }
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

/// Changes to installed cameras, independent of whether they are busy.
pub struct CameraPresenceChange {
    pub added: Vec<String>,
    pub removed: Vec<String>,
}

/// Main-thread registration. Dropping it stops notifications.
pub struct CameraPresenceSubscription(*mut sys::kiln_camera_presence_subscription);
impl Drop for CameraPresenceSubscription {
    fn drop(&mut self) { unsafe { sys::kiln_camera_presence_unsubscribe(self.0) }; }
}

pub fn listen_for_camera_presence(mut listener: impl FnMut(CameraPresenceChange) + 'static) -> Option<CameraPresenceSubscription> {
    let copy = |ids: *const *const std::ffi::c_char, count: usize| -> Vec<String> {
        if ids.is_null() || count == 0 { return Vec::new(); }
        unsafe { std::slice::from_raw_parts(ids, count) }.iter().map(|p| crate::from_c(*p)).collect()
    };
    let callback = move |change: *const sys::kiln_camera_presence_change| {
        if let Some(change) = unsafe { change.as_ref() } {
            listener(CameraPresenceChange { added: copy(change.added, change.added_count), removed: copy(change.removed, change.removed_count) });
        }
    };
    let raw = unsafe { sys::kiln_camera_listen_for_presence(crate::IntoCallback::into_callback(callback)) };
    (!raw.is_null()).then(|| CameraPresenceSubscription(raw))
}
