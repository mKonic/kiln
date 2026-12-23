//! Where kiln, the Android SDK and the NDK are.
use std::path::{Path, PathBuf};

use anyhow::{Result, bail};

/// Android 12: TextRunShaper, Canvas.drawGlyphs and the NDK's ICU need it.
pub const MIN_SDK: u32 = 31;
pub const TARGET_SDK: u32 = 36;

/// The kiln checkout this program belongs to.
pub fn root() -> PathBuf {
    std::env::var_os("KILN_ROOT").map(PathBuf::from)
        .unwrap_or_else(|| Path::new(env!("CARGO_MANIFEST_DIR")).parent().unwrap().into())
}

fn var(names: &[&str]) -> Option<PathBuf> {
    names.iter().find_map(|n| std::env::var_os(n).filter(|v| !v.is_empty())).map(PathBuf::from)
}

pub fn home() -> PathBuf {
    var(&["HOME"]).unwrap_or_else(|| "/".into())
}
/// Whether a program can be started by its name.
pub fn on_path(name: &str) -> bool {
    std::env::var_os("PATH").is_some_and(|p| std::env::split_paths(&p).any(|d| d.join(name).is_file()))
}
/// The NDK that is named, else /opt's, else the newest that sdkmanager installed.
pub fn ndk_dir() -> PathBuf {
    let usual = || {
        let opt = PathBuf::from("/opt/android-ndk");
        if opt.exists() { opt } else { newest(&sdk_dir().join("ndk"), "source.properties").unwrap_or(opt) }
    };
    var(&["KILN_NDK", "ANDROID_NDK_ROOT"]).unwrap_or_else(usual)
}
pub fn sdk_dir() -> PathBuf {
    var(&["KILN_SDK", "ANDROID_HOME"]).unwrap_or_else(|| home().join("Android/Sdk"))
}

/// adb: the SDK's, else the one on PATH.
pub fn adb() -> PathBuf {
    let own = sdk_dir().join("platform-tools/adb");
    if own.exists() { own } else { "adb".into() }
}

/// The Android platform that Kiln's Java is written against. sdkmanager calls it `platforms;android-37.0`.
pub const PLATFORM: u32 = 37;

fn numbers(p: &Path) -> Vec<u32> {
    p.file_name().unwrap_or_default().to_string_lossy().split(|c: char| !c.is_ascii_digit()).filter_map(|n| n.parse().ok()).collect()
}
/// The first number in the name of an SDK folder, such as 37 of `android-37.0`.
pub fn major(p: &Path) -> u32 {
    numbers(p).first().copied().unwrap_or(0)
}

/// The newest folder in dir by version number that holds file.
pub fn newest(dir: &Path, file: &str) -> Option<PathBuf> {
    let mut found: Vec<_> = std::fs::read_dir(dir).ok()?.flatten().map(|e| e.path()).filter(|p| p.join(file).exists()).collect();
    found.sort_by_key(|p| numbers(p));
    found.pop()
}

/// The Android tools an APK is built with.
pub struct Android {
    pub ndk: PathBuf,
    pub build_tools: PathBuf,
    pub android_jar: PathBuf,
}

impl Android {
    pub fn find() -> Result<Android> {
        let (ndk, sdk) = (ndk_dir(), sdk_dir());
        if !ndk.join("build/cmake/android.toolchain.cmake").exists() {
            bail!("no Android NDK in {} (set KILN_NDK; kiln doctor shows what is missing)", ndk.display());
        }
        let Some(build_tools) = newest(&sdk.join("build-tools"), "aapt2") else {
            bail!("no Android build tools in {} (set KILN_SDK; kiln doctor shows what is missing)", sdk.display());
        };
        let Some(platform) = newest(&sdk.join("platforms"), "android.jar").filter(|p| major(p) >= PLATFORM) else {
            bail!("no Android platform {PLATFORM} or newer in {} (kiln doctor shows what is missing)", sdk.display());
        };
        Ok(Android { ndk, build_tools, android_jar: platform.join("android.jar") })
    }
    pub fn tool(&self, name: &str) -> PathBuf {
        self.build_tools.join(name)
    }
    pub fn llvm(&self, name: &str) -> PathBuf {
        self.ndk.join("toolchains/llvm/prebuilt/linux-x86_64/bin").join(name)
    }
}

pub fn ndk_major(ndk: &Path) -> Option<u32> {
    let text = std::fs::read_to_string(ndk.join("source.properties")).ok()?;
    text.lines().find_map(|l| l.strip_prefix("Pkg.Revision")?.split('=').nth(1)?.trim().split('.').next()?.parse().ok())
}
