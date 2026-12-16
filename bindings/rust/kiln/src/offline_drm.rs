use crate::{from_c, sys, CStrBuf, DrmConfiguration};
use std::ffi::c_void;
use std::ptr::{self, NonNull};

#[derive(Debug, Clone, Eq, PartialEq)]
pub struct OfflineDrmError {
    pub code: i32,
    pub message: String,
}

#[derive(Debug, Clone, Default, Eq, PartialEq)]
pub struct OfflineDrmStatus {
    pub expired: bool,
    pub license_seconds: Option<i64>,
    pub playback_seconds: Option<i64>,
}

/// A cancellable, single-use operation token. Share it with the thread that may cancel.
pub struct OfflineDrmCall(NonNull<sys::kiln_offline_drm_call>);
// The C API independently serializes claims of the handle and permits concurrent Cancel.
unsafe impl Send for OfflineDrmCall {}
unsafe impl Sync for OfflineDrmCall {}
impl OfflineDrmCall {
    pub fn new() -> Option<Self> { NonNull::new(unsafe { sys::kiln_offline_drm_call_new() }).map(Self) }
    pub fn cancel(&self) { unsafe { sys::kiln_offline_drm_call_cancel(self.0.as_ptr()) } }
}
impl Drop for OfflineDrmCall {
    fn drop(&mut self) { unsafe { sys::kiln_offline_drm_call_free(self.0.as_ptr()) } }
}

/// Owns a stock Android DRM plugin. Operations block; run them on a worker.
/// An acquired key-set ID is opaque. Save it yourself and check whether your plugin can
/// restore the license later; some plugins only keep licenses for this manager's lifetime.
pub struct OfflineDrmLicenses(NonNull<sys::kiln_offline_drm>);
// Calls require &mut self and the native backend supports serial use from attached workers.
unsafe impl Send for OfflineDrmLicenses {}

struct Reply {
    key: Vec<u8>,
    status: OfflineDrmStatus,
}

type Result<T> = std::result::Result<T, OfflineDrmError>;

impl OfflineDrmLicenses {
    pub fn new(config: &DrmConfiguration) -> Result<Self> {
        let uri = CStrBuf::new(&config.license_uri);
        let texts: Vec<_> = config.license_request_headers.iter().map(|(n, v)| (CStrBuf::new(n), CStrBuf::new(v))).collect();
        let headers: Vec<_> = texts.iter().map(|(n, v)| sys::kiln_drm_header { name: n.ptr(), value: v.ptr() }).collect();
        let config = sys::kiln_media_drm_configuration {
            size: std::mem::size_of::<sys::kiln_media_drm_configuration>(), scheme_uuid: config.scheme_uuid,
            license_uri: uri.ptr(), headers: headers.as_ptr(), header_count: headers.len(), force_default_license_uri: config.force_default_license_uri,
        };
        let mut code = 0;
        let p = unsafe { sys::kiln_offline_drm_create(&config, &mut code) };
        NonNull::new(p).map(Self).ok_or_else(|| OfflineDrmError { code, message: "Could not create the offline DRM manager".into() })
    }

    pub fn acquire(&mut self, init_data: &[u8], mime_type: &str, manifest_license_uri: Option<&str>,
                   cancel: Option<&OfflineDrmCall>) -> Result<Vec<u8>> {
        use sys::kiln_offline_drm_operation::KILN_OFFLINE_DRM_ACQUIRE;
        let mime = CStrBuf::new(mime_type);
        let uri = manifest_license_uri.map(CStrBuf::new);
        self.run(KILN_OFFLINE_DRM_ACQUIRE as i32, init_data, Some(&mime), uri.as_ref(), cancel).map(|r| r.key)
    }
    pub fn renew(&mut self, key_set: &[u8], cancel: Option<&OfflineDrmCall>) -> Result<Vec<u8>> {
        use sys::kiln_offline_drm_operation::KILN_OFFLINE_DRM_RENEW;
        self.run(KILN_OFFLINE_DRM_RENEW as i32, key_set, None, None, cancel).map(|r| r.key)
    }
    pub fn release(&mut self, key_set: &[u8], cancel: Option<&OfflineDrmCall>) -> Result<()> {
        use sys::kiln_offline_drm_operation::KILN_OFFLINE_DRM_RELEASE;
        self.run(KILN_OFFLINE_DRM_RELEASE as i32, key_set, None, None, cancel).map(|_| ())
    }
    pub fn query(&mut self, key_set: &[u8], cancel: Option<&OfflineDrmCall>) -> Result<OfflineDrmStatus> {
        use sys::kiln_offline_drm_operation::KILN_OFFLINE_DRM_QUERY;
        self.run(KILN_OFFLINE_DRM_QUERY as i32, key_set, None, None, cancel).map(|r| r.status)
    }

    fn run(&mut self, operation: i32, bytes: &[u8], mime: Option<&CStrBuf>, uri: Option<&CStrBuf>, cancel: Option<&OfflineDrmCall>) -> Result<Reply> {
        unsafe extern "C" fn done(user: *mut c_void, result: *const sys::kiln_offline_drm_result) {
            crate::guard(|| {
                let out = unsafe { &mut *user.cast::<Option<Result<Reply>>>() };
                let r = unsafe { &*result };
                *out = Some(if r.error != 0 {
                    Err(OfflineDrmError { code: r.error, message: from_c(r.error_message) })
                } else {
                    let key = if r.key_set_id.is_null() || r.key_set_id_size == 0 { Vec::new() } else {
                        unsafe { std::slice::from_raw_parts(r.key_set_id, r.key_set_id_size) }.to_vec()
                    };
                    Ok(Reply { key, status: OfflineDrmStatus {
                        expired: r.expired, license_seconds: (r.license_seconds >= 0).then_some(r.license_seconds),
                        playback_seconds: (r.playback_seconds >= 0).then_some(r.playback_seconds),
                    } })
                });
            });
        }
        let request = sys::kiln_offline_drm_request {
            size: std::mem::size_of::<sys::kiln_offline_drm_request>(), operation,
            data: bytes.as_ptr(), data_size: bytes.len(), mime_type: mime.map_or(ptr::null(), CStrBuf::ptr),
            manifest_license_uri: uri.map_or(ptr::null(), CStrBuf::ptr),
        };
        let mut output = None;
        let callback = sys::kiln_fn_offline_drm_result { call: Some(done), user: ptr::from_mut(&mut output).cast(), drop: None };
        // The C callback runs on this thread and does not outlive execute.
        unsafe { sys::kiln_offline_drm_execute(self.0.as_ptr(), &request, cancel.map_or(ptr::null_mut(), |c| c.0.as_ptr()), callback) };
        output.unwrap_or_else(|| Err(OfflineDrmError { code: 6006, message: "Offline DRM did not return a result".into() }))
    }
}

impl Drop for OfflineDrmLicenses {
    fn drop(&mut self) { unsafe { sys::kiln_offline_drm_free(self.0.as_ptr()) } }
}
