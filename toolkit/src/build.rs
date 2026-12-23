//! Building an app: its library, an APK or bundle, and its desktop program.
use std::path::{Path, PathBuf};
use std::process::Command;

use anyhow::{Context, Result, bail};
use serde_json::json;

use crate::cmake::{Abi, Target, Tree};
use crate::pack::{self, Package, Signing};
use crate::project::Project;
use crate::{env, ui};

#[derive(Default, Clone)]
pub struct Options {
    pub debug: bool,
    pub lto: bool,
    pub signing: Signing,
}

/// Says where a finished file is.
pub fn built(file: &Path) -> Result<()> {
    let size = file.metadata()?.len();
    ui::result(json!({ "event": "built", "file": file, "size": size }), format!("{} ({:.1} MB)", file.display(), size as f64 / 1e6));
    Ok(())
}

/// The shared libraries that go with an app's own, as its build says beside it, and the NDK's C++ library
/// when one of them needs it.
pub fn companions(abi: Abi, library: &Path) -> Vec<PathBuf> {
    let about = std::fs::read_to_string(library.with_file_name("app.txt")).unwrap_or_default();
    let mut all: Vec<PathBuf> = about.lines().filter_map(|l| l.strip_prefix("with=")).map(PathBuf::from).collect();
    const CPP: &str = "libc++_shared.so";
    let needs = |file: &PathBuf| std::fs::read(file).is_ok_and(|b| b.windows(CPP.len()).any(|w| w == CPP.as_bytes()));
    if !all.iter().any(|l| l.ends_with(CPP)) && all.iter().any(needs) {
        all.push(env::ndk_dir().join("toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib").join(abi.triple()).join(CPP));
    }
    all
}

/// The app's library for each ABI.
pub fn libraries(app: &Project, options: &Options, abis: &[Abi]) -> Result<Vec<(Abi, PathBuf)>> {
    abis.iter().map(|&abi| {
        ui::status(format!("Building {} for {}", app.app.name, abi.name()));
        let tree = Tree::open(Target::Android { abi, lto: options.lto }, Some(app))?;
        Ok((abi, tree.build_app(app, if options.debug { "debug" } else { "built" })?))
    }).collect()
}

pub fn desktop(app: &Project, debug: bool) -> Result<PathBuf> {
    if app.is_sample() && app.is_gradle() {
        bail!("{} runs on Android only", app.app.name);
    }
    ui::status(format!("Building {} for the desktop", app.app.name));
    Tree::open(Target::Desktop, Some(app))?.build_app(app, if debug { "debug" } else { "built" })
}

pub fn strip(library: &Path, to: &Path) -> Result<()> {
    ui::output(Command::new(env::Android::find()?.llvm("llvm-strip")).arg("--strip-unneeded").arg(library).arg("-o").arg(to)).map(drop)
}

fn copy_out(from: &Path, to: &Path) -> Result<()> {
    if let Some(dir) = to.parent() {
        std::fs::create_dir_all(dir)?;
    }
    std::fs::copy(from, to).with_context(|| format!("could not write {}", to.display())).map(drop)
}

/// Runs the app's own Gradle build and copies the file it makes to out.
fn gradle(app: &Project, options: &Options, abis: &[Abi], bundle: bool, out: &Path) -> Result<()> {
    let variant = if options.debug { "debug" } else { "release" };
    let (task, folder, extension) = if bundle { ("bundle", "bundle", "aab") } else { ("assemble", "apk", "apk") };
    // A debug library is kiln's own build, whose functions hot reload can replace.
    let given = if options.debug && std::fs::read_to_string(app.dir.join("build.gradle.kts"))?.contains("KILN_LIBRARIES") {
        let dir = env::root().join("build/pack").join(&app.app.package).join("gradle");
        let _ = std::fs::remove_dir_all(&dir); // another device's ABI
        for (abi, library) in libraries(app, options, abis)? {
            let to = dir.join(abi.name());
            std::fs::create_dir_all(&to)?;
            strip(&library, &to.join(format!("lib{}.so", app.app.name)))?;
            for with in companions(abi, &library) {
                strip(&with, &to.join(with.file_name().unwrap()))?;
            }
        }
        Some(dir)
    } else {
        None
    };
    ui::status(format!("Building {} with Gradle", app.app.name));
    pack::debug_keystore()?;
    let mut command = Command::new(app.dir.join("gradlew"));
    command.current_dir(&app.dir).arg("-q").arg(format!("{task}{}", if options.debug { "Debug" } else { "Release" }))
        .env("KILN_ROOT", env::root()).env("KILN_NDK", env::ndk_dir()).env("ANDROID_HOME", env::sdk_dir())
        .env("KILN_ABIS", abis.iter().map(|a| a.name()).collect::<Vec<_>>().join(","));
    if let Some(dir) = given {
        command.env("KILN_LIBRARIES", dir);
    }
    if let (Some(store), Some(alias)) = (&options.signing.keystore, &options.signing.key_alias) {
        command.env("KILN_KEYSTORE", store.canonicalize().with_context(|| format!("no keystore {}", store.display()))?).env("KILN_KEY_ALIAS", alias);
    }
    let outputs = app.dir.join("build/outputs").join(folder).join(variant);
    let _ = std::fs::remove_dir_all(&outputs); // a file left from another name is not this build's
    ui::build(&mut command)?;
    let made = std::fs::read_dir(&outputs).ok().into_iter().flatten().flatten().map(|e| e.path()).find(|p| p.extension().is_some_and(|e| e == extension));
    copy_out(&made.with_context(|| format!("Gradle made no {extension} in {}", outputs.display()))?, out)
}

pub fn apk(app: &Project, options: &Options, abis: &[Abi], out: Option<&Path>) -> Result<PathBuf> {
    let out = out.map(Path::to_path_buf).unwrap_or_else(|| app.output("apk"));
    if app.is_gradle() {
        gradle(app, options, abis, false, &out)?;
    } else {
        let libraries = libraries(app, options, abis)?;
        Package { project: app, libraries, debug: options.debug, signing: options.signing.clone() }.apk(&out)?;
    }
    Ok(out)
}

pub fn bundle(app: &Project, options: &Options, abis: &[Abi], out: Option<&Path>) -> Result<PathBuf> {
    let out = out.map(Path::to_path_buf).unwrap_or_else(|| app.output("aab"));
    if app.is_gradle() {
        gradle(app, options, abis, true, &out)?;
    } else {
        let libraries = libraries(app, options, abis)?;
        ui::status("Packing the bundle");
        Package { project: app, libraries, debug: false, signing: options.signing.clone() }.bundle(&out)?;
    }
    Ok(out)
}
