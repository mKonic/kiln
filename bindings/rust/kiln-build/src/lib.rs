//! For an app's `build.rs`, as a build-dependency.
use std::path::Path;
use std::process::Command;

/// Writes the module `kiln::bridge!` takes in, from the Kotlin in `src/main/kotlin`.
///
/// ```no_run
/// kiln_build::bridge();
/// ```
pub fn bridge() { bridge_from("src/main/kotlin") }

/// [`bridge`], from Kotlin in another folder of the package.
pub fn bridge_from(kotlin: &str) {
    let variable = |name: &str| std::env::var(name).unwrap_or_else(|_| panic!("{name} is not set: call this from build.rs"));
    let kotlin = Path::new(&variable("CARGO_MANIFEST_DIR")).join(kotlin);
    let generator = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../tools/gen-jvm");
    println!("cargo::rerun-if-changed={}", kotlin.display());
    println!("cargo::rerun-if-changed={}", generator.display());
    let made = Command::new("python3").arg(&generator).args(["--lib", &variable("CARGO_PKG_NAME"), "--rust"])
        .arg(Path::new(&variable("OUT_DIR")).join("kiln_bridge.rs")).arg(&kotlin).output();
    match made {
        Ok(out) if out.status.success() => {}
        Ok(out) => { println!("cargo::error={}", String::from_utf8_lossy(&out.stderr).trim().replace('\n', " ")); std::process::exit(1) }
        Err(e) => panic!("python3 did not start: {e}"),
    }
}
