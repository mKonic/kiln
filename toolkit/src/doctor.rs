//! kiln doctor: is what kiln needs installed, and how to get what is not.
use std::process::Command;

use anyhow::Result;
use serde_json::json;

use crate::{env, ui};

#[derive(Clone, Copy, PartialEq)]
enum State {
    Good,
    /// Needed for some of what kiln does.
    Optional,
    Missing,
}

struct Check {
    name: &'static str,
    state: State,
    found: String,
    fix: String,
}

fn good(name: &'static str, found: impl Into<String>) -> Check {
    Check { name, state: State::Good, found: found.into(), fix: String::new() }
}
fn missing(name: &'static str, found: impl Into<String>, fix: impl Into<String>) -> Check {
    Check { name, state: State::Missing, found: found.into(), fix: fix.into() }
}

/// The first number like 3.24.1 in a program's version text.
fn version_in(text: &str) -> Option<Vec<u32>> {
    text.split(|c: char| !(c.is_ascii_digit() || c == '.')).map(|w| w.trim_matches('.')).find(|w| w.starts_with(|c: char| c.is_ascii_digit()))
        .map(|w| w.split('.').filter_map(|n| n.parse().ok()).collect())
}

fn program(name: &'static str, command: &str, arg: &str, least: &[u32], fix: &str) -> Check {
    let Ok(out) = Command::new(command).arg(arg).output() else { return missing(name, "not installed", fix) };
    let text = format!("{}{}", String::from_utf8_lossy(&out.stdout), String::from_utf8_lossy(&out.stderr));
    let version = version_in(&text).unwrap_or_default();
    let shown = version.iter().map(u32::to_string).collect::<Vec<_>>().join(".");
    if version.as_slice() < least {
        return missing(name, format!("{shown} is too old"), fix);
    }
    good(name, shown)
}

fn checks() -> Vec<Check> {
    let sdk = env::sdk_dir();
    let mut all = vec![
        program("CMake", "cmake", "--version", &[3, 24], "install CMake 3.24 or newer"),
        program("Ninja", "ninja", "--version", &[1], "install Ninja"),
        program("Python", "python3", "--version", &[3, 8], "install Python 3"),
        program("glslc", "glslc", "--version", &[], "install glslc (the shaderc package, or the Vulkan SDK)"),
        program("JDK", "javac", "-version", &[17], "install a JDK, 17 or newer, and put javac on PATH"),
    ];
    let ndk = env::ndk_dir();
    all.push(match env::ndk_major(&ndk) {
        Some(v) if v >= 30 => good("Android NDK", format!("r{v} in {}", ndk.display())),
        Some(v) => missing("Android NDK", format!("r{v} is too old"), "install r30 or newer; KILN_NDK names its folder"),
        None => missing("Android NDK", format!("not in {}", ndk.display()), "install r30 or newer and set KILN_NDK to its folder"),
    });
    for (name, folder, file, package) in [
        ("Android platform", "platforms", "android.jar", "platforms;android-36"),
        ("Android build tools", "build-tools", "aapt2", "build-tools;36.0.0"),
    ] {
        all.push(match env::newest(&sdk.join(folder), file) {
            Some(dir) => good(name, dir.file_name().unwrap_or_default().to_string_lossy()),
            None => missing(name, format!("not in {}", sdk.display()), format!("sdkmanager \"{package}\"; KILN_SDK names the SDK's folder")),
        });
    }
    all.push(program("adb", &env::adb().to_string_lossy(), "version", &[], "sdkmanager \"platform-tools\""));
    let libraries = ["glfw3", "harfbuzz", "freetype2", "libpng", "libjpeg", "libcurl", "vulkan"];
    let absent: Vec<_> = libraries.into_iter().filter(|l| !Command::new("pkg-config").args(["--exists", l]).status().is_ok_and(|s| s.success())).collect();
    all.push(if absent.is_empty() {
        good("Desktop libraries", "all found")
    } else {
        Check { name: "Desktop libraries", state: State::Optional, found: format!("missing {}", absent.join(", ")), fix: "install their development packages to run apps on this computer".into() }
    });
    for mut check in [
        program("Clang", "clang++", "--version", &[19], "install Clang 19 or newer to run apps and tests on this computer"),
        program("LLD", "ld.lld", "--version", &[19], "install LLVM's linker (lld) to run apps and tests on this computer"),
    ] {
        if check.state == State::Missing {
            check.state = State::Optional;
        }
        all.push(check);
    }
    let submodule = env::root().join("vendor/hearth/.git").exists();
    all.push(if submodule { good("kiln", crate::dev::version().unwrap_or_default()) } else { missing("kiln", "its submodules are missing", format!("git -C {} submodule update --init --recursive", env::root().display())) });
    all
}

/// Returns whether everything needed is there.
pub fn run() -> Result<bool> {
    let all = checks();
    let ok = all.iter().all(|c| c.state != State::Missing);
    if ui::json() {
        let rows: Vec<_> = all.iter().map(|c| json!({ "name": c.name, "found": c.found, "fix": c.fix,
            "state": match c.state { State::Good => "good", State::Optional => "optional", State::Missing => "missing" } })).collect();
        ui::event(json!({ "ok": ok, "checks": rows }));
        return Ok(ok);
    }
    for c in &all {
        let mark = match c.state { State::Good => "ok", State::Optional => "--", State::Missing => "no" };
        println!("[{mark}] {:20} {}", c.name, c.found);
        if !c.fix.is_empty() {
            println!("     {:20} {}", "", c.fix);
        }
    }
    println!("\n{}", if ok { "Ready to build." } else { "Some of what kiln needs is missing." });
    Ok(ok)
}

#[cfg(test)]
mod tests {
    use super::version_in;

    #[test]
    fn finds_versions() {
        assert_eq!(version_in("cmake version 4.2.1\n"), Some(vec![4, 2, 1]));
        assert_eq!(version_in("shaderc v2026.1 v2026.1"), Some(vec![2026, 1]));
        assert_eq!(version_in("javac 26"), Some(vec![26]));
        assert!(version_in("4.2").unwrap() > vec![3, 24]);
    }
}
