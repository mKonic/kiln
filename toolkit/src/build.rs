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

fn copy_out(from: &Path, to: &Path) -> Result<()> {
    if let Some(dir) = to.parent() {
        std::fs::create_dir_all(dir)?;
    }
    std::fs::copy(from, to).with_context(|| format!("could not write {}", to.display())).map(drop)
}

/// Runs the app's own Gradle build and copies the file it makes to out.
fn gradle(app: &Project, options: &Options, bundle: bool, out: &Path) -> Result<()> {
    let variant = if options.debug { "debug" } else { "release" };
    let (task, folder, extension) = if bundle { ("bundle", "bundle", "aab") } else { ("assemble", "apk", "apk") };
    ui::status(format!("Building {} with Gradle", app.app.name));
    pack::debug_keystore()?;
    let mut command = Command::new(app.dir.join("gradlew"));
    command.current_dir(&app.dir).arg("-q").arg(format!("{task}{}", if options.debug { "Debug" } else { "Release" }))
        .env("KILN_ROOT", env::root()).env("KILN_NDK", env::ndk_dir()).env("ANDROID_HOME", env::sdk_dir());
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
        gradle(app, options, false, &out)?;
    } else {
        let libraries = libraries(app, options, abis)?;
        Package { project: app, libraries, debug: options.debug, signing: options.signing.clone() }.apk(&out)?;
    }
    Ok(out)
}

pub fn bundle(app: &Project, options: &Options, abis: &[Abi], out: Option<&Path>) -> Result<PathBuf> {
    let out = out.map(Path::to_path_buf).unwrap_or_else(|| app.output("aab"));
    if app.is_gradle() {
        gradle(app, options, true, &out)?;
    } else {
        let libraries = libraries(app, options, abis)?;
        ui::status("Packing the bundle");
        Package { project: app, libraries, debug: false, signing: options.signing.clone() }.bundle(&out)?;
    }
    Ok(out)
}
