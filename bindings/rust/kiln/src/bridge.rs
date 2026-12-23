//! Calling the app's Kotlin and being called by it, through interfaces declared in Kotlin
//! (docs/libraries.md). An app writes [`bridge!`](crate::bridge!) where it wants the module made from them; the
//! rest here is what that module is made of.
use std::ffi::{c_char, c_void};
use std::marker::PhantomData;

/// The module made from the `@CalledFromCpp`, `@ImplementedInCpp` and `@CppStruct` declarations in the
/// app's `src/main/kotlin`. Its `build.rs` is `fn main() { kiln_build::bridge() }`.
///
/// ```ignore
/// kiln::bridge!(mod kotlin);
/// ```
#[macro_export]
macro_rules! bridge {
    ($(#[$attribute:meta])* $visible:vis mod $name:ident) => {
        $(#[$attribute])*
        #[allow(dead_code, unused_unsafe, unused_imports, clippy::all)]
        $visible mod $name { include!(concat!(env!("OUT_DIR"), "/kiln_bridge.rs")); }
    };
}

/// What went wrong on the other side: an exception's class and message, or the app's own words.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Error(String);
pub type Result<T, E = Error> = std::result::Result<T, E>;
impl Error {
    pub fn new(message: impl std::fmt::Display) -> Self { Self(message.to_string()) }
    pub fn message(&self) -> &str { &self.0 }
}
impl std::fmt::Display for Error {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result { f.write_str(&self.0) }
}
impl std::error::Error for Error {}
impl From<&str> for Error { fn from(m: &str) -> Self { Self(m.into()) } }
impl From<String> for Error { fn from(m: String) -> Self { Self(m) } }
impl From<std::io::Error> for Error { fn from(e: std::io::Error) -> Self { Self(e.to_string()) } }
impl From<Box<dyn std::error::Error>> for Error { fn from(e: Box<dyn std::error::Error>) -> Self { Self(e.to_string()) } }

// --- values: the bytes of kiln/jvm/Codec.h ----------------------------------------------------
/// A value that crosses to Kotlin.
pub trait Write { fn write(&self, to: &mut Vec<u8>); }
/// A value that comes from Kotlin.
pub trait Read: Sized { fn read(from: &mut Reader) -> Result<Self>; }

pub struct Reader<'a>(&'a [u8]);
impl<'a> Reader<'a> {
    pub fn over(bytes: &'a [u8]) -> Self { Self(bytes) }
    /// # Safety
    /// `bytes` are `count` bytes that outlive the reader, or null and none.
    pub unsafe fn new(bytes: *const u8, count: usize) -> Self { Self(if count == 0 { &[] } else { unsafe { std::slice::from_raw_parts(bytes, count) } }) }
    fn take(&mut self, n: usize) -> Result<&'a [u8]> {
        if n > self.0.len() { return Err("the bytes from Kotlin end early".into()); }
        let (taken, rest) = self.0.split_at(n);
        self.0 = rest;
        Ok(taken)
    }
    fn count(&mut self) -> Result<usize> {
        let n = i32::read(self)?;
        if n < 0 || n as usize > self.0.len() { return Err("a length past the end of the bytes from Kotlin".into()); }
        Ok(n as usize)
    }
}

macro_rules! number {
    ($($t:ty)*) => { $(
        impl Write for $t { fn write(&self, to: &mut Vec<u8>) { to.extend_from_slice(&self.to_le_bytes()) } }
        impl Read for $t { fn read(from: &mut Reader) -> Result<Self> { Ok(Self::from_le_bytes(from.take(size_of::<$t>())?.try_into().unwrap())) } }
    )* };
}
number!(u8 i32 i64 f32 f64);
impl Write for () { fn write(&self, _: &mut Vec<u8>) {} }
impl Read for () { fn read(_: &mut Reader) -> Result<Self> { Ok(()) } }
impl Write for bool { fn write(&self, to: &mut Vec<u8>) { to.push(*self as u8) } }
impl Read for bool { fn read(from: &mut Reader) -> Result<Self> { Ok(from.take(1)?[0] != 0) } }
impl Write for str { fn write(&self, to: &mut Vec<u8>) { self.as_bytes().write(to) } }
impl Write for String { fn write(&self, to: &mut Vec<u8>) { self.as_str().write(to) } }
impl Read for String { fn read(from: &mut Reader) -> Result<Self> { let n = from.count()?; Ok(String::from_utf8_lossy(from.take(n)?).into_owned()) } }
impl<T: Write> Write for [T] {
    fn write(&self, to: &mut Vec<u8>) {
        (self.len() as i32).write(to);
        for one in self { one.write(to) }
    }
}
impl<T: Write> Write for Vec<T> { fn write(&self, to: &mut Vec<u8>) { self.as_slice().write(to) } }
impl<T: Read> Read for Vec<T> { fn read(from: &mut Reader) -> Result<Self> { (0..from.count()?).map(|_| T::read(from)).collect() } }
impl<T: Write + ?Sized> Write for &T { fn write(&self, to: &mut Vec<u8>) { (**self).write(to) } }
impl<T: Write> Write for Option<T> {
    fn write(&self, to: &mut Vec<u8>) {
        self.is_some().write(to);
        if let Some(one) = self { one.write(to) }
    }
}
impl<T: Read> Read for Option<T> { fn read(from: &mut Reader) -> Result<Self> { Ok(if bool::read(from)? { Some(T::read(from)?) } else { None }) } }

// --- the app answers Kotlin -------------------------------------------------------------------
#[cfg(target_os = "android")]
unsafe extern "C" {
    fn kiln_bridge_answer(answer: *mut c_void, error: *const c_char, bytes: *const u8, count: usize);
    fn kiln_bridge_answer_is_cancelled(answer: *mut c_void) -> bool;
    fn kiln_bridge_answer_on_cancel(answer: *mut c_void, call: unsafe extern "C" fn(*mut c_void), user: *mut c_void, drop: unsafe extern "C" fn(*mut c_void));
    fn kiln_bridge_stop(call: i64);
}
#[cfg(not(target_os = "android"))]
mod off_android {   // no Kotlin calls, so none of these run
    use super::*;
    pub unsafe fn kiln_bridge_answer(_: *mut c_void, _: *const c_char, _: *const u8, _: usize) {}
    pub unsafe fn kiln_bridge_answer_is_cancelled(_: *mut c_void) -> bool { true }
    pub unsafe fn kiln_bridge_answer_on_cancel(_: *mut c_void, _: unsafe extern "C" fn(*mut c_void), user: *mut c_void, drop: unsafe extern "C" fn(*mut c_void)) { unsafe { drop(user) } }
    pub unsafe fn kiln_bridge_stop(_: i64) {}
}
#[cfg(not(target_os = "android"))]
use off_android::*;

/// The answer to one of Kotlin's `suspend` calls: give it from any thread, now or later. Dropped without one,
/// Kotlin gets an exception.
pub struct Answer<T> { raw: *mut c_void, of: PhantomData<fn(T)> }
unsafe impl<T> Send for Answer<T> {}
unsafe impl<T> Sync for Answer<T> {}
impl<T: Write> Answer<T> {
    pub fn give(self, value: T) { self.answer(Ok(value)) }
    /// Kotlin gets a `CppException` with this message.
    pub fn fail(self, message: impl std::fmt::Display) { self.answer(Err(Error::new(message))) }
    pub fn answer(self, result: Result<T>) {
        let raw = self.raw;
        std::mem::forget(self);
        unsafe { send(raw, result) }
    }
}
impl<T> Answer<T> {
    /// Kotlin's caller was cancelled: nobody waits for this any more.
    pub fn is_cancelled(&self) -> bool { unsafe { kiln_bridge_answer_is_cancelled(self.raw) } }
    /// Runs on the main thread when Kotlin's caller is cancelled first; to stop the work, for instance.
    pub fn on_cancel(&self, stop: impl FnOnce() + Send + 'static) {
        unsafe extern "C" fn run<F: FnOnce()>(user: *mut c_void) { if let Some(stop) = unsafe { &mut *(user as *mut Option<F>) }.take() { stop() } }
        fn with<F: FnOnce()>(raw: *mut c_void, stop: F) {
            unsafe { kiln_bridge_answer_on_cancel(raw, run::<F>, Box::into_raw(Box::new(Some(stop))) as *mut c_void, free::<Option<F>>) }
        }
        with(self.raw, stop)
    }
}
impl<T> Drop for Answer<T> { fn drop(&mut self) { unsafe { send::<()>(self.raw, Err("the answer was dropped".into())) } } }

unsafe extern "C" fn free<T>(user: *mut c_void) { drop(unsafe { Box::from_raw(user as *mut T) }) }

unsafe fn send<T: Write>(raw: *mut c_void, result: Result<T>) {
    match result {
        Ok(value) => {
            let mut bytes = Vec::new();
            value.write(&mut bytes);
            unsafe { kiln_bridge_answer(raw, std::ptr::null(), bytes.as_ptr(), bytes.len()) }
        }
        Err(e) => {
            let message = std::ffi::CString::new(e.0.replace('\0', " ")).unwrap_or_default();
            unsafe { kiln_bridge_answer(raw, message.as_ptr(), std::ptr::null(), 0) }
        }
    }
}

fn caught<T>(run: impl FnOnce() -> Result<T>) -> Result<T> {
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(run)).unwrap_or_else(|panic| {
        let said = panic.downcast_ref::<&str>().map(|s| s.to_string()).or_else(|| panic.downcast_ref::<String>().cloned());
        Err(Error(said.unwrap_or_else(|| "it panicked".into())))
    })
}
#[doc(hidden)]
pub unsafe fn now<T: Write>(raw: *mut c_void, run: impl FnOnce() -> Result<T>) { unsafe { send(raw, caught(run)) } }
#[doc(hidden)]
pub unsafe fn later<A, T: Write>(raw: *mut c_void, arguments: impl FnOnce() -> Result<A>, run: impl FnOnce(A, Answer<T>)) {
    let answer = Answer { raw, of: PhantomData };
    match arguments() {
        // A panic drops the answer: Kotlin gets that as an exception.
        Ok(arguments) => { let _ = caught(|| { run(arguments, answer); Ok(()) }); }
        Err(e) => answer.fail(e),
    }
}

// --- the app calls Kotlin ---------------------------------------------------------------------
#[doc(hidden)]
pub type Done = unsafe extern "C" fn(user: *mut c_void, error: *const c_char, bytes: *const u8, count: usize);

unsafe fn received<T: Read>(error: *const c_char, bytes: *const u8, count: usize) -> Result<T> {
    if !error.is_null() { return Err(Error(crate::from_c(error))); }
    T::read(&mut unsafe { Reader::new(bytes, count) })
}
#[doc(hidden)]
pub fn call<T: Read>(args: Vec<u8>, send: impl FnOnce(*const u8, usize, *mut c_void, Done)) -> Result<T> {
    unsafe extern "C" fn done<T: Read>(user: *mut c_void, error: *const c_char, bytes: *const u8, count: usize) {
        unsafe { *(user as *mut Option<Result<T>>) = Some(received(error, bytes, count)) }
    }
    let mut result: Option<Result<T>> = None;
    send(args.as_ptr(), args.len(), &mut result as *mut _ as *mut c_void, done::<T>);
    result.unwrap_or_else(|| Err("Kotlin gave no answer".into()))
}
#[doc(hidden)]
pub fn start<T: Read, F: FnOnce(Result<T>) + 'static>(args: Vec<u8>, done: F, send: impl FnOnce(*const u8, usize, *mut c_void, Done, unsafe extern "C" fn(*mut c_void)) -> i64) -> i64 {
    unsafe extern "C" fn run<T: Read, F: FnOnce(Result<T>)>(user: *mut c_void, error: *const c_char, bytes: *const u8, count: usize) {
        if let Some(done) = unsafe { &mut *(user as *mut Option<F>) }.take() { done(unsafe { received(error, bytes, count) }) }
    }
    send(args.as_ptr(), args.len(), Box::into_raw(Box::new(Some(done))) as *mut c_void, run::<T, F>, free::<Option<F>>)
}
/// Stops a call by its number: Kotlin's coroutine is cancelled, and `done` does not run.
pub fn stop(call: i64) { unsafe { kiln_bridge_stop(call) } }

#[cfg(test)]
mod tests {
    use super::*;

    fn bytes(value: impl Write) -> Vec<u8> { let mut to = Vec::new(); value.write(&mut to); to }
    fn back<T: Read>(bytes: &[u8]) -> Result<T> { T::read(&mut Reader::over(bytes)) }

    // The same bytes as tests/JvmCodecTests.cpp's: Kotlin and C++ read them.
    #[test]
    fn values_are_codecs_bytes() {
        assert_eq!(bytes(-2), [0xFE, 0xFF, 0xFF, 0xFF]);
        assert_eq!(bytes(1i64), [1, 0, 0, 0, 0, 0, 0, 0]);
        assert_eq!(bytes("é"), [2, 0, 0, 0, 0xC3, 0xA9]);
        assert_eq!(bytes(&[7u8, 8][..]), [2, 0, 0, 0, 7, 8]);
        assert_eq!(bytes(vec![true, false]), [2, 0, 0, 0, 1, 0]);
        assert_eq!(bytes(None::<&str>), [0]);
        assert_eq!(bytes(Some("a")), [1, 1, 0, 0, 0, b'a']);
    }

    #[test]
    fn values_come_back() {
        let all = vec![Some("a\0b".to_string()), None, Some(String::new())];
        assert_eq!(back::<Vec<Option<String>>>(&bytes(all.clone())), Ok(all));
        assert_eq!(back::<f64>(&bytes(-1.5)), Ok(-1.5));
    }

    #[test]
    fn broken_bytes_are_an_error() {
        assert!(back::<i64>(&[1, 2]).is_err());
        assert!(back::<String>(&bytes(-1)).is_err());
        assert!(back::<Vec<u8>>(&bytes(1000)).is_err());
    }
}
