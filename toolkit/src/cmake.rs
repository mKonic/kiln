//! CMake builds: one tree per target, shared by all apps so kiln's libraries are built once.
use std::path::{Path, PathBuf};
use std::process::Command;

use anyhow::{Context, Result, bail};
use clap::ValueEnum;

use crate::env::{self, Android};
use crate::project::Project;
use crate::{ready, ui};

#[derive(Clone, Copy, PartialEq, Eq, Debug, ValueEnum)]
pub enum Abi {
    #[value(name = "arm64-v8a")]
    Arm64,
    #[value(name = "x86_64")]
    X86_64,
}
impl Abi {
    pub const ALL: [Abi; 2] = [Abi::Arm64, Abi::X86_64];
    pub fn name(self) -> &'static str {
        match self {
            Abi::Arm64 => "arm64-v8a",
            Abi::X86_64 => "x86_64",
        }
    }
    pub fn triple(self) -> &'static str {
        match self {
            Abi::Arm64 => "aarch64-linux-android",
            Abi::X86_64 => "x86_64-linux-android",
        }
    }
    pub fn parse(name: &str) -> Option<Abi> {
        Abi::ALL.into_iter().find(|a| a.name() == name)
    }
}

#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Target {
    Desktop,
    Android { abi: Abi, lto: bool },
}

pub struct Tree {
    pub dir: PathBuf,
    _lock: std::fs::File,
}

/// How many compilers run at once: ninja's default can exhaust memory on kiln's larger files.
fn jobs() -> String {
    std::env::var("CMAKE_BUILD_PARALLEL_LEVEL").unwrap_or_else(|_| "8".into())
}

impl Tree {
    /// The build tree for target, configured with app (an app outside kiln's folder joins it).
    pub fn open(target: Target, app: Option<&Project>) -> Result<Tree> {
        let (dir, mut args) = Tree::target(target)?;
        let external = app.filter(|a| !a.is_sample()).map(|a| a.dir.display().to_string()).unwrap_or_default();
        args.push(format!("-DKILN_APPS={external}"));
        // Work on kiln itself compiles it.
        args.push(ready::argument(app.and_then(|_| ready::find(target, &dir)).as_deref()));
        Tree::configure(target, dir, args)
    }

    /// The tree without apps, with kiln's ready-made parts where there are any.
    pub fn without_apps(target: Target) -> Result<Tree> {
        let (dir, mut args) = Tree::target(target)?;
        args.extend(["-DKILN_APPS=".into(), ready::argument(ready::find(target, &dir).as_deref())]);
        Tree::configure(target, dir, args)
    }

    /// A tree of its own in dir, with more arguments, without apps.
    pub fn own(target: Target, dir: &Path, more: &[String]) -> Result<Tree> {
        let (_, mut args) = Tree::target(target)?;
        args.extend(["-DKILN_APPS=".into(), ready::argument(None)]);
        args.extend_from_slice(more);
        Tree::configure(target, dir.into(), args)
    }

    /// target's folder, and what CMake is told about it.
    fn target(target: Target) -> Result<(PathBuf, Vec<String>)> {
        let root = env::root();
        let mut args: Vec<String> = vec!["-G".into(), "Ninja".into()];
        let config = std::env::var("KILN_CONFIG").unwrap_or_else(|_| "RelWithDebInfo".into());
        let dir = match target {
            Target::Desktop => {
                // Clang, as on Android: hot reload reads what it makes.
                args.extend(["-DCMAKE_C_COMPILER=clang".into(), "-DCMAKE_CXX_COMPILER=clang++".into(), "-DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld".into()]);
                args.push(format!("-DCMAKE_BUILD_TYPE={config}"));
                root.join("build/host")
            }
            Target::Android { abi, lto } => {
                let android = Android::find()?;
                args.extend([
                    format!("-DCMAKE_TOOLCHAIN_FILE={}/build/cmake/android.toolchain.cmake", android.ndk.display()),
                    format!("-DANDROID_ABI={}", abi.name()),
                    format!("-DANDROID_PLATFORM=android-{}", env::MIN_SDK),
                    "-DANDROID_STL=c++_static".into(),
                    format!("-DCMAKE_BUILD_TYPE={config}"),
                    format!("-DCMAKE_INTERPROCEDURAL_OPTIMIZATION={}", if lto { "ON" } else { "" }),
                ]);
                root.join(if lto { "build/android-lto" } else { "build/android" }).join(abi.name())
            }
        };
        Ok((dir, args))
    }

    fn configure(target: Target, dir: PathBuf, mut args: Vec<String>) -> Result<Tree> {
        let root = env::root();
        args.push(format!("-DKILN_COMPILE={}", std::env::current_exe()?.display()));

        std::fs::create_dir_all(&dir)?;
        let lock = std::fs::File::create(dir.join("kiln.lock"))?;
        if lock.try_lock().is_err() {
            ui::status("Waiting for another kiln build");
            lock.lock()?;
        }
        // Ninja runs CMake again when a CMakeLists.txt changes; only other options need it here.
        let stamp = dir.join("kiln.args");
        let wanted = args.join("\n");
        if !dir.join("build.ninja").exists() || std::fs::read_to_string(&stamp).ok().as_deref() != Some(&wanted) {
            let _ = std::fs::remove_file(&stamp);
            // CMake cannot change a tree's compiler.
            if target == Target::Desktop && std::fs::read_to_string(dir.join("CMakeCache.txt")).is_ok_and(|c| !c.contains("clang++")) {
                let _ = std::fs::remove_file(dir.join("CMakeCache.txt"));
                let _ = std::fs::remove_dir_all(dir.join("CMakeFiles"));
            }
            ui::output(Command::new("cmake").arg("-S").arg(&root).arg("-B").arg(&dir).args(&args))?;
            std::fs::write(&stamp, wanted)?;
        }
        Ok(Tree { dir, _lock: lock })
    }

    /// Builds the targets, or everything without any.
    pub fn build(&self, targets: &[&str]) -> Result<()> {
        let mut command = Command::new("cmake");
        command.arg("--build").arg(&self.dir).args(["-j", &jobs()]);
        if !targets.is_empty() {
            command.arg("--target").args(targets);
        }
        ui::build(&mut command)
    }

    /// The files a target's link reads: objects and libraries.
    pub fn inputs(&self, file: &Path) -> Result<Vec<PathBuf>> {
        let text = ui::output(Command::new("ninja").arg("-C").arg(&self.dir).args(["-t", "query"]).arg(file.strip_prefix(&self.dir).unwrap_or(file)))?;
        Ok(text.lines().skip_while(|l| !l.starts_with("  input:")).skip(1).take_while(|l| l.starts_with("    ")).map(str::trim)
            .filter(|l| !l.starts_with("||")).map(|l| self.dir.join(l.trim_start_matches("| "))).collect())
    }

    /// What app.txt says about an app: "built", "debug" or "tests".
    pub fn app_file(&self, app: &Project, key: &str) -> Result<Option<PathBuf>> {
        let path = self.dir.join("app").join(&app.app.name).join("app.txt");
        let Ok(text) = std::fs::read_to_string(&path) else {
            bail!("{}: CMakeLists.txt has no kiln_add_app({} ...)", app.dir.display(), app.app.name);
        };
        Ok(text.lines().find_map(|l| l.strip_prefix(key)?.strip_prefix('=')).map(PathBuf::from))
    }

    /// Builds one of an app's targets and returns its file.
    pub fn build_app(&self, app: &Project, key: &str) -> Result<PathBuf> {
        let suffix = match key {
            "debug" => "_debug",
            "tests" => "_tests",
            _ => "",
        };
        self.build(&[&format!("{}{suffix}", app.app.name)])?;
        if !app.is_sample() {
            link_compile_commands(&self.dir, &app.dir);
        }
        self.app_file(app, key)?.with_context(|| format!("{} has no {key} build", app.app.name))
    }
}

/// Editors look for compile_commands.json in the app's folder or its build folder.
fn link_compile_commands(tree: &Path, app: &Path) {
    let link = app.join("build/compile_commands.json");
    let target = tree.join("compile_commands.json");
    if std::fs::read_link(&link).ok().as_ref() != Some(&target) {
        let _ = std::fs::create_dir_all(app.join("build"));
        let _ = std::fs::remove_file(&link);
        let _ = std::os::unix::fs::symlink(target, link);
    }
}
