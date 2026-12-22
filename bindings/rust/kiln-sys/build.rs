//! Builds kiln with CMake (the host build in `$KILN_BUILD_DIR`, default `<kiln>/build/host`),
//! links what a C app links (taken from the notes-c sample's link line), and runs bindgen on
//! the headers.
use std::path::{Path, PathBuf};
use std::process::Command;

/// The Android ABI for a Rust target, if it is one.
fn android_abi(target: &str) -> Option<&'static str> {
    match target {
        "aarch64-linux-android" => Some("arm64-v8a"),
        "x86_64-linux-android" => Some("x86_64"),
        _ => None,
    }
}

/// The parts of kiln behind a feature: its name, the archives it links (before what they use) and
/// the folder of its sources.
const PARTS: [(&str, &[&str], &str); 7] = [
    ("GLASS", &["kiln_glass"], "glass/src"),
    ("NAVIGATION", &["kiln_navigation"], "navigation/src"),
    ("DATABASE", &["kiln_sqlite", "kiln_sqlite3"], "sqlite/src"),
    ("PAGING", &["kiln_paging"], "paging/src"),
    ("CONSTRAINT", &["kiln_constraintlayout"], "constraintlayout/src"),
    ("STREAMING", &["kiln_streaming"], "core/src"),
    ("TEST", &["kiln_ui_test"], "testing/src"),
];

fn main() {
    let root = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../..").canonicalize().unwrap();
    let target = std::env::var("TARGET").unwrap();
    println!("cargo:rerun-if-env-changed=KILN_BUILD_DIR");
    println!("cargo:rerun-if-env-changed=KILN_NDK");
    // The kiln program links the app itself, and needs only the bindings.
    println!("cargo:rerun-if-env-changed=KILN_LINKED");
    let linked = std::env::var_os("KILN_LINKED").is_some();
    println!("cargo:rerun-if-changed={}", root.join("include/kiln").display());
    let parts: Vec<_> = PARTS.into_iter().filter(|(feature, ..)| std::env::var_os(format!("CARGO_FEATURE_{feature}")).is_some()).collect();
    let archives: Vec<&str> = parts.iter().flat_map(|(_, archives, _)| archives.iter().copied()).collect();
    // kiln's sources: CMake rebuilds what changed.
    if !linked {
        for dir in ["core/src", "render", "foundation/src", "material3/src", "platform", "samples/notes-c"].into_iter().chain(parts.iter().map(|p| p.2)) {
            println!("cargo:rerun-if-changed={}", root.join(dir).display());
        }
    }

    let mut clang_args = vec![format!("-I{}", root.join("include").display())];
    if let Some(abi) = android_abi(&target) {
        if !linked {
            // Android: kiln's NDK build for the ABI (the kiln program configures it).
            let build = std::env::var("KILN_BUILD_DIR").map(PathBuf::from).unwrap_or_else(|_| root.join("build/android").join(abi));
            if !build.join("build.ninja").exists() {
                run(Command::new(root.join("bin/kiln")).args(["build", "lib", "hello", "--abi", abi]));
            }
            run(Command::new("cmake").arg("--build").arg(&build)
                .args(["--target", "kiln_android", "kiln_material3"]).args(&archives).args(["-j", "8"]));
            link_android(&build, &archives);
        }
        let ndk = std::env::var("KILN_NDK").unwrap_or_else(|_| "/opt/android-ndk".into());
        clang_args.push(format!("--target={target}31"));   // minSdk 31
        clang_args.push(format!("--sysroot={ndk}/toolchains/llvm/prebuilt/linux-x86_64/sysroot"));
    } else if !linked {
        let build = match std::env::var("KILN_BUILD_DIR") {
            Ok(dir) => {
                let build = PathBuf::from(dir);
                if !build.join("build.ninja").exists() {
                    run(Command::new("cmake").args(["-S"]).arg(&root).arg("-B").arg(&build).args(["-G", "Ninja"]));
                }
                run(Command::new("cmake").arg("--build").arg(&build).args(["--target", "notes-c", "-j", "8"]));
                build
            }
            // The kiln program's own tree, which may be set up for another app.
            Err(_) => {
                run(Command::new(root.join("bin/kiln")).args(["build", "desktop"]).current_dir(root.join("samples/notes-c")));
                root.join("build/host")
            }
        };
        if !archives.is_empty() {
            run(Command::new("cmake").arg("--build").arg(&build).arg("--target").args(&archives).args(["-j", "8"]));
            link_parts(&build, &archives);
        }
        link(&build);
        if archives.contains(&"kiln_ui_test") {
            println!("cargo:rustc-link-lib=static:-bundle=stdc++exp");   // <stacktrace>
        }
    }

    let bindings = bindgen::Builder::default()
        .header("wrapper.h")
        .clang_args(clang_args)
        .allowlist_function("kiln_.*")
        .allowlist_type("kiln_.*")
        .allowlist_var("KILN_.*")
        // A camera vendor can supply mode numbers outside the named constants.
        .newtype_enum("kiln_extension_mode")
        .rustified_non_exhaustive_enum("kiln_.*")
        .derive_default(true)
        .layout_tests(false)
        .generate()
        .expect("bindgen failed on kiln's headers");
    let out = PathBuf::from(std::env::var("OUT_DIR").unwrap());
    let mut text = bindings.to_string();
    // The headers' `_init` functions are inline, which bindgen leaves out: each says how large the
    // struct is in the program that is compiled.
    let inits: String = text.lines()
        .filter_map(|l| l.trim().strip_prefix("pub fn ")?.split('(').next()?.strip_suffix("_init_sized"))
        .map(|t| format!("#[inline]\npub unsafe extern \"C\" fn {t}_init(s: *mut {t}) {{ unsafe {{ {t}_init_sized(s, ::std::mem::size_of::<{t}>()) }} }}\n"))
        .collect();
    assert!(!inits.is_empty(), "no _init_sized functions in kiln's headers");
    text.push_str(&inits);
    std::fs::write(out.join("bindings.rs"), text).unwrap();
}

fn run(cmd: &mut Command) {
    let status = cmd.status().expect("running cmake");
    assert!(status.success(), "{cmd:?} failed");
}

/// The archives of the features, before what they use.
fn link_parts(build: &Path, archives: &[&str]) {
    for name in archives {
        println!("cargo:rerun-if-changed={}", build.join(format!("lib{name}.a")).display());
        // The player finds streaming only if it is there: nothing asks the linker for it.
        let kind = if *name == "kiln_streaming" { "static:+whole-archive,-bundle" } else { "static:-bundle" };
        println!("cargo:rustc-link-lib={kind}={name}");
    }
}

/// Android: the archives a kiln app links (as `kiln dev aar` merges them), whole where only
/// Java reaches them, then libc++ and the platform libraries.
fn link_android(build: &Path, parts: &[&str]) {
    println!("cargo:rustc-link-search=native={}", build.display());
    link_parts(build, parts);
    for (name, whole) in [("kiln_android", true), ("kiln_material3", true), ("kiln_foundation", false), ("kiln_core", false),
                          ("mcu", false), ("hearth", false), ("hearth_vulkan_deps", false), ("clipper2", false), ("skia_shadow", false)] {
        println!("cargo:rerun-if-changed={}", build.join(format!("lib{name}.a")).display());
        let kind = if whole { "static:+whole-archive,-bundle" } else { "static:-bundle" };
        println!("cargo:rustc-link-lib={kind}={name}");
    }
    for lib in ["c++_static", "c++abi"] {
        println!("cargo:rustc-link-lib=static:-bundle={lib}");
    }
    for lib in ["android", "jnigraphics", "log", "vulkan", "z", "m"] {
        println!("cargo:rustc-link-lib=dylib={lib}");
    }
}

/// The libraries of the notes-c sample's link command, in order.
fn link(build: &Path) {
    let out = Command::new("ninja").arg("-C").arg(build).args(["-t", "commands", "notes-c"]).output().expect("ninja");
    let text = String::from_utf8_lossy(&out.stdout);
    let line = text.lines().last().expect("no link command");
    let mut whole = false;
    let mut after_output = false;
    println!("cargo:rustc-link-search=native={}", build.display());
    for tok in line.split_whitespace() {
        if tok.ends_with("/notes-c") {
            after_output = true;
            continue;
        }
        if !after_output || tok == "&&" || tok == ":" {
            continue;
        }
        match tok {
            "-Wl,--push-state,--whole-archive" => whole = true,
            "-Wl,--pop-state" => whole = false,
            _ if tok.ends_with(".a") => {
                let path = if Path::new(tok).is_absolute() { PathBuf::from(tok) } else { build.join(tok) };
                println!("cargo:rustc-link-search=native={}", path.parent().unwrap().display());
                println!("cargo:rerun-if-changed={}", path.display());   // relink when kiln changes
                let name = path.file_name().unwrap().to_str().unwrap().trim_start_matches("lib").trim_end_matches(".a").to_string();
                let kind = if whole { "static:+whole-archive,-bundle" } else { "static:-bundle" };
                println!("cargo:rustc-link-lib={kind}={name}");
            }
            _ if tok.contains(".so") => {
                let path = Path::new(tok);
                println!("cargo:rustc-link-search=native={}", path.parent().unwrap().display());
                let file = path.file_name().unwrap().to_str().unwrap();
                let name = file.trim_start_matches("lib").split(".so").next().unwrap();
                println!("cargo:rustc-link-lib=dylib={name}");
            }
            _ => {}
        }
    }
    println!("cargo:rustc-link-lib=dylib=stdc++");
}
