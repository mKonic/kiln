use crate::{sys, CStrBuf, Camera, IntoCallback, Recording};

#[cfg(unix)]
use std::os::fd::{AsRawFd, BorrowedFd};

/// A value to set on the newly created Android MediaStore row.
#[derive(Clone, Copy, Debug)]
pub enum MediaStoreValue<'a> {
    Null,
    Bool(bool),
    Integer(i64),
    Real(f64),
    String(&'a str),
    Blob(&'a [u8]),
}

/// Where to write a camera recording.
#[derive(Clone, Copy, Debug)]
pub enum RecordingDestination<'a> {
    File(&'a str),
    /// A seekable, writable descriptor. The recorder duplicates it before returning.
    #[cfg(unix)]
    Descriptor(BorrowedFd<'a>),
    /// A shared Android video; `None` selects the external video collection.
    MediaStore {
        collection_uri: Option<&'a str>,
        content_values: &'a [(&'a str, MediaStoreValue<'a>)],
    },
}

/// Limits of zero are unlimited. Coordinates are stored only if explicitly supplied.
#[derive(Clone, Copy, Debug, Default)]
pub struct RecordingOptions {
    pub with_audio: bool,
    pub initial_muted: bool,
    pub display_rotation: i32,
    pub file_size_limit_bytes: i64,
    pub duration_limit_ms: i64,
    pub location: Option<(f64, f64)>,
    /// Keep the recording and any audio alive when its video source is lost or detached.
    pub persistent: bool,
}

impl Recording {
    pub fn is_persistent(&self) -> bool { unsafe { sys::kiln_recording_is_persistent(self.0) } }
    pub fn detach_source(&self) -> bool { unsafe { sys::kiln_recording_detach_source(self.0) } }
    pub fn bind_source(&self, camera: &Camera) -> bool { unsafe { sys::kiln_recording_bind_source(self.0, camera.0) } }
}

impl Camera {
    /// Starts a recording with the chosen output. The event is valid only during the callback.
    /// A successful descriptor recording has no output URI; the FD remains caller-owned.
    pub fn start_recording_with_options(&self, destination: RecordingDestination<'_>, options: RecordingOptions,
                                        listener: impl FnMut(*const sys::kiln_record_event) + 'static) -> Option<Recording> {
        use sys::kiln_media_store_value_kind::*;
        use sys::kiln_recording_destination_kind::*;

        let mut o = std::mem::MaybeUninit::<sys::kiln_recording_options>::uninit();
        unsafe { sys::kiln_recording_options_init(o.as_mut_ptr()) };
        let mut o = unsafe { o.assume_init() };
        o.with_audio = options.with_audio;
        o.initial_muted = options.initial_muted;
        o.display_rotation = options.display_rotation;
        o.file_size_limit_bytes = options.file_size_limit_bytes;
        o.duration_limit_ms = options.duration_limit_ms;
        if let Some((latitude, longitude)) = options.location {
            o.has_location = true;
            o.latitude = latitude;
            o.longitude = longitude;
        }

        // Own the encoded strings until the native call finishes copying the options.
        let uri;
        let (mut strings, mut columns) = (Vec::new(), Vec::new());
        match destination {
            RecordingDestination::File(file) => {
                uri = Some(CStrBuf::new(file));
                o.destination = KILN_RECORDING_FILE as i32;
                o.file = uri.as_ref().unwrap().ptr();
            }
            #[cfg(unix)]
            RecordingDestination::Descriptor(fd) => {
                o.destination = KILN_RECORDING_DESCRIPTOR as i32;
                o.descriptor = fd.as_raw_fd();
            }
            RecordingDestination::MediaStore { collection_uri, content_values } => {
                o.destination = KILN_RECORDING_MEDIA_STORE as i32;
                uri = collection_uri.map(CStrBuf::new);
                o.collection_uri = uri.as_ref().map_or(std::ptr::null(), CStrBuf::ptr);
                columns.reserve(content_values.len());
                for &(key, value) in content_values {
                    let key = CStrBuf::new(key);
                    let mut field = sys::kiln_media_store_value { column: key.ptr(), ..Default::default() };
                    strings.push(key);
                    field.kind = match value {
                        MediaStoreValue::Null => KILN_MEDIA_STORE_NULL,
                        MediaStoreValue::Bool(value) => { field.integer = i64::from(value); KILN_MEDIA_STORE_BOOL }
                        MediaStoreValue::Integer(value) => { field.integer = value; KILN_MEDIA_STORE_INTEGER }
                        MediaStoreValue::Real(value) => { field.real = value; KILN_MEDIA_STORE_REAL }
                        MediaStoreValue::String(value) => {
                            let value = CStrBuf::new(value);
                            field.string = value.ptr();
                            strings.push(value);
                            KILN_MEDIA_STORE_STRING
                        }
                        MediaStoreValue::Blob(value) => {
                            field.bytes = value.as_ptr();
                            field.byte_count = value.len();
                            KILN_MEDIA_STORE_BLOB
                        }
                    } as i32;
                    columns.push(field);
                }
                o.content_values = columns.as_ptr();
                o.content_value_count = columns.len();
            }
        }
        let start = if options.persistent { sys::kiln_camera_start_persistent_recording } else { sys::kiln_camera_start_recording_with_options };
        let r = unsafe { start(self.0, &o, listener.into_callback()) };
        (!r.is_null()).then_some(Recording(r))
    }
}
