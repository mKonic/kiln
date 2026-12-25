//! kiln dev: working on kiln itself.
use std::io::Write;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::time::Duration;

use anyhow::{Context, Result, bail};
use clap::Subcommand;
use serde_json::json;
use zip::ZipWriter;
use zip::write::SimpleFileOptions;

use crate::cache::{copy, files, files_with, fresh};
use crate::cmake::{Abi, Target, Tree};
use crate::env::{self, Android};
use crate::project::Project;
use crate::template::{self, fill};
use crate::{device, java, ready, ui};

/// What kiln dev check does.
#[derive(Clone, Copy, PartialEq, Eq, clap::ValueEnum)]
pub enum Part {
    /// The generated C API, kiln++ and Rust bindings, and the Rust crate
    Bindings,
    /// The kiln program's own tests
    Toolkit,
    /// Everything for the desktop, and its tests
    Desktop,
    /// The tests with the address sanitizer
    Sanitizer,
    /// Everything for Android, and what an app has of kiln
    Android,
}

#[derive(Subcommand)]
pub enum Dev {
    /// Everything a change must pass: the generated bindings, the tests (also with the address
    /// sanitizer), and the Android builds
    Check {
        /// Only these parts of it
        #[arg(value_enum)]
        parts: Vec<Part>,
        /// Build for these Android ABIs only
        #[arg(long, value_delimiter = ',')]
        abi: Vec<Abi>,
    },
    /// Build kiln and every sample for Android
    Android {
        #[arg(long, value_delimiter = ',')]
        abi: Vec<Abi>,
    },
    /// Pack kiln as an Android library (AAR) for Gradle projects
    Aar {
        #[arg(long, value_delimiter = ',')]
        abi: Vec<Abi>,
        #[arg(long, value_name = "FILE")]
        out: Option<PathBuf>,
    },
    /// Compile kiln's libraries for a release's downloads, which builds take in place of compiling kiln
    Ready {
        /// For this computer's distribution and compiler [default: this and Android]
        #[arg(long)]
        desktop: bool,
        #[arg(long, value_delimiter = ',')]
        abi: Vec<Abi>,
        /// The folder to write them to [default: build/downloads]
        #[arg(long, value_name = "DIR")]
        out: Option<PathBuf>,
        /// Compile nothing: write the manifest.json of what is in the folder
        #[arg(long, conflicts_with_all = ["desktop", "abi"])]
        manifest: bool,
    },
    /// Android lint over kiln's Java
    Lint,
    /// The JVM bridge's checks on a device: with no activity, with one, and after it
    BridgeTest {
        #[arg(short, long, value_name = "ID")]
        device: Option<String>,
    },
    /// Read and drive the app in front through Android's accessibility
    #[command(after_help = crate::probe::HELP)]
    Probe {
        #[arg(default_value = "dump")]
        steps: String,
        /// Where shot: puts screenshots [default: build/shots]
        #[arg(long, value_name = "DIR")]
        shots: Option<PathBuf>,
        #[arg(short, long, value_name = "ID")]
        device: Option<String>,
    },
    /// Run one of kiln's own scripts in tools/ (kiln dev scripts lists them)
    #[command(external_subcommand)]
    Script(Vec<String>),
}

fn git(args: &[&str]) -> Result<String> {
    Ok(ui::output(Command::new("git").arg("-C").arg(env::root()).args(args))?.trim().into())
}

/// v0.1.0, v0.1.0-12-gabc1234 past a tag, a bare commit before the first.
pub fn version() -> Result<String> {
    git(&["describe", "--tags", "--always", "--dirty"])
}

pub fn show_version() -> Result<()> {
    let name = version()?;
    // Grows with every commit: which build is newer.
    let code = 10000 + git(&["rev-list", "--count", "HEAD"])?.parse::<u32>()?;
    ui::result(json!({ "version": name, "code": code, "root": env::root() }), format!("kiln {name} ({code})"));
    Ok(())
}

/// kiln upgrade: the newest release, or the newest commit while there are none.
pub fn upgrade(to: Option<&str>) -> Result<()> {
    if !git(&["status", "--porcelain", "--untracked-files=no"])?.is_empty() {
        bail!("kiln's own files in {} have changes; commit or stash them first", env::root().display());
    }
    let before = version()?;
    git(&["fetch", "--quiet", "--tags", "origin"])?;
    let newest = git(&["tag", "--list", "v[0-9]*", "--sort=-v:refname"])?.lines().next().map(str::to_string);
    match to.map(str::to_string).or(newest) {
        Some(tag) => {
            if git(&["rev-parse", "--verify", "--quiet", &format!("refs/tags/{tag}")]).is_err() {
                bail!("there is no release {tag}");
            }
            git(&["checkout", "--quiet", &tag])?;
        }
        None => {
            git(&["merge", "--quiet", "--ff-only", "@{upstream}"]).context("could not move to the newest commit")?;
        }
    }
    git(&["submodule", "update", "--quiet", "--init", "--recursive"])?;
    let after = version()?;
    let text = if before == after { format!("kiln {after} is the newest") } else { format!("kiln {before} -> {after}. The next build rebuilds kiln with your app.") };
    ui::result(json!({ "from": before, "to": after }), text);
    Ok(())
}

fn scripts() -> Vec<PathBuf> {
    use std::os::unix::fs::PermissionsExt;
    let mut all: Vec<_> = std::fs::read_dir(env::root().join("tools")).into_iter().flatten().flatten().map(|e| e.path())
        .filter(|p| p.is_file() && p.metadata().is_ok_and(|m| m.permissions().mode() & 0o111 != 0)).collect();
    all.sort();
    all
}

impl Dev {
    pub fn run(self) -> Result<()> {
        match self {
            Dev::Check { parts, abi } => check(&parts, &abi),
            Dev::Android { abi } => android(&abi),
            Dev::Aar { abi, out } => aar(&abi, &out.unwrap_or_else(|| env::root().join("build/kiln.aar"))),
            Dev::Ready { desktop, abi, out, manifest } => {
                let out = out.unwrap_or_else(|| env::root().join("build/downloads"));
                if !manifest {
                    for target in ready::targets(desktop, &abi) {
                        crate::build::built(&ready::make(target, &out)?)?;
                    }
                }
                crate::build::built(&ready::write_manifest(&out)?)
            }
            Dev::Lint => lint(),
            Dev::BridgeTest { device } => bridge_test(&device::choose_device(device.as_deref())?),
            Dev::Probe { steps, shots, device } => crate::probe::run(&device::choose_device(device.as_deref())?, &steps, shots),
            Dev::Script(words) => {
                let name = words.first().map(String::as_str).unwrap_or_default();
                let Some(script) = scripts().into_iter().find(|s| s.file_name().is_some_and(|n| n == name)) else {
                    let names: Vec<_> = scripts().iter().map(|s| format!("  {}", s.file_name().unwrap().to_string_lossy())).collect();
                    if name == "scripts" {
                        println!("{}", names.join("\n"));
                        return Ok(());
                    }
                    bail!("no script {name}; kiln's own are:\n{}", names.join("\n"));
                };
                let status = Command::new(script).args(&words[1..]).status()?;
                std::process::exit(status.code().unwrap_or(1));
            }
        }
    }
}

fn all_or(abis: &[Abi]) -> Vec<Abi> {
    if abis.is_empty() { Abi::ALL.to_vec() } else { abis.to_vec() }
}

fn android(abis: &[Abi]) -> Result<()> {
    for abi in all_or(abis) {
        ui::status(format!("Building everything for {}", abi.name()));
        Tree::open(Target::Android { abi, lto: false }, None)?.build(&[])?;
    }
    Ok(())
}

/// Runs a test program, keeping what it prints in log. Returns its last line.
/// Runs a test program as several processes, each with a share of the tests.
/// With `rerun`, content also runs once more by itself (Composition::RerunContent), which the address
/// sanitizer watches. Tests that count how often it runs then count more, so their failures say nothing.
fn run_tests(program: &Path, log: &Path, rerun: bool) -> Result<String> {
    const SHARDS: usize = 6;
    let shards = (0..SHARDS).map(|i| {
        let part = log.with_extension(format!("{i}.log"));
        let file = std::fs::File::create(&part)?;
        let mut command = Command::new(program);
        if rerun {
            command.env("KILN_RERUN_CONTENT", "1");
        }
        let child = command.env("KILN_TEST_SHARD", format!("{i}/{SHARDS}")).stdout(file.try_clone()?).stderr(file).spawn()?;
        Ok((part, child))
    }).collect::<Result<Vec<_>>>()?;
    let (mut text, mut ok, mut ran) = (String::new(), true, 0);
    for (part, mut child) in shards {
        let passed = child.wait()?.success();
        let out = String::from_utf8_lossy(&std::fs::read(&part)?).into_owned();
        let count = out.lines().last().and_then(|l| l.split_once(" test")?.0.parse::<usize>().ok());
        ok &= if rerun { count.is_some() } else { passed };   // without its last line it did not get to the end
        ran += count.unwrap_or(0);
        text.push_str(&out);
        std::fs::remove_file(&part)?;
    }
    std::fs::write(log, &text)?;
    if !ok || text.contains("ERROR: AddressSanitizer") || text.contains("runtime error:") {
        let failed: Vec<_> = text.lines().filter(|l| l.contains("FAIL ") || l.contains("ERROR: ") || l.contains("runtime error:")).take(40).collect();
        bail!("tests failed (all of it: {})\n{}", log.display(), failed.join("\n"));
    }
    Ok(format!("{ran} tests, 0 failed"))
}

fn check(parts: &[Part], abis: &[Abi]) -> Result<()> {
    let root = env::root();
    let wanted = |p: Part| parts.is_empty() || parts.contains(&p);
    if wanted(Part::Bindings) {
        ui::status("Checking the generated bindings");
        // The generator compiles as the desktop build does.
        Tree::open(Target::Desktop, None)?;
        ui::output(Command::new(root.join("tools/gen-capi")).arg("--check").current_dir(&root))?;
        ui::output(Command::new(root.join("tools/capi-reach")).arg("--check").current_dir(&root))?;
        ui::output(Command::new(root.join("tools/capi-names")).arg("--check").current_dir(&root))?;
        for test in ["CApiNamesTests.py", "ApiAuditTests.py", "CppErrorsTests.py"] {
            ui::output(Command::new("python3").arg(root.join("tests").join(test)))?;
        }
        ui::status("Checking the Rust crate with every feature");
        ui::output(Command::new("cargo").args(["check", "--quiet", "--locked", "-p", "kiln", "--all-features", "--examples", "--manifest-path"]).arg(root.join("bindings/rust/Cargo.toml"))
            .arg("--target-dir").arg(root.join("build/rust")).env("KILN_LINKED", "1").env("RUSTFLAGS", "-Dwarnings"))?;
        ui::output(Command::new("cargo").args(["test", "--quiet", "--locked", "-p", "kiln", "--lib", "--manifest-path"]).arg(root.join("bindings/rust/Cargo.toml"))
            .arg("--target-dir").arg(root.join("build/rust")).env("KILN_LINKED", "1"))?;
    }
    if wanted(Part::Toolkit) {
        ui::status("Testing the kiln program");
        ui::output(Command::new("cargo").args(["test", "--quiet", "--locked", "--manifest-path"]).arg(root.join("toolkit/Cargo.toml")).arg("--target-dir").arg(root.join("build/toolkit")))?;
    }
    let mut programs = vec![];
    if wanted(Part::Desktop) {
        ui::status("Building for the desktop");
        let host = Tree::open(Target::Desktop, None)?;
        host.build(&[])?;
        ui::status("Compiling the examples of the guides");
        ui::output(Command::new(root.join("tools/docs-check")).args(["--examples", "--check"]).current_dir(&root))?;
        ui::output(Command::new(root.join("tools/docs-check")).current_dir(&root))?;
        ui::status("Testing screens from Rust");
        ui::output(Command::new("cargo").args(["test", "--quiet", "--locked", "-p", "kiln", "--features", "test,database,glass,navigation,paging,constraint", "--test", "screens", "--test", "guide", "--manifest-path"])
            .arg(root.join("bindings/rust/Cargo.toml")).arg("--target-dir").arg(root.join("build/rust")).env("KILN_BUILD_DIR", &host.dir).env_remove("KILN_LINKED"))?;
        programs.push(("desktop", host.dir.clone()));
    }
    if wanted(Part::Sanitizer) {
        ui::status("Building with the address sanitizer");
        let asan = root.join("build/asan");
        if !asan.join("build.ninja").exists() {
            let config = std::env::var("KILN_CONFIG").unwrap_or_else(|_| "RelWithDebInfo".into());
            ui::output(Command::new("cmake").arg("-S").arg(&root).arg("-B").arg(&asan).args(["-G", "Ninja", &format!("-DCMAKE_BUILD_TYPE={config}"),
                "-DCMAKE_C_FLAGS=-fsanitize=address,undefined -fno-omit-frame-pointer", "-DCMAKE_CXX_FLAGS=-fsanitize=address,undefined -fno-omit-frame-pointer"]))?;
        }
        // The sanitizer's compiles take twice the memory.
        ui::build(Command::new("cmake").arg("--build").arg(&asan).args(["-j", "4", "--target", "kiln_tests"]))?;
        programs.push(("address sanitizer", asan));
    }
    if !programs.is_empty() {
        ui::status("Running the tests");
    }
    let tests: Vec<_> = programs.into_iter()
        .map(|(name, dir)| (name, std::thread::spawn(move || -> Result<String> {
            let program = dir.join("kiln_tests");
            let result = run_tests(&program, &dir.join("kiln_tests.log"), false)?;
            if name == "address sanitizer" {
                run_tests(&program, &dir.join("kiln_tests_rerun.log"), true).context("with each content run again by itself")?;
            }
            Ok(result)
        }))).collect();
    let abis = if wanted(Part::Android) { all_or(abis) } else { vec![] };
    let built = abis.into_iter().try_for_each(|abi| -> Result<()> {
        ui::status(format!("Building everything for {}", abi.name()));
        let tree = Tree::open(Target::Android { abi, lto: false }, None)?;
        tree.build(&[])?;
        crate::shrink::check_core(&tree.dir.join("app/hello/libhello.so"))?;
        tree.build(&["kiln_tests"])
    });
    let results: Vec<_> = tests.into_iter().map(|(name, t)| (name, t.join().expect("test thread"))).collect();
    built?;
    for (name, result) in results {
        ui::status(format!("{name}: {}", result.with_context(|| format!("{name} tests"))?));
    }
    ui::result(json!({ "ok": true }), "All checks passed.");
    Ok(())
}

fn lint() -> Result<()> {
    let sample = env::root().join("samples/bridge");
    let report = sample.join("build/reports/lint-results-debug.txt");
    // Lint can fail for unrelated checks after writing its report; without a new report, the
    // failure is Gradle's or the compiler's.
    let _ = std::fs::remove_file(&report);
    let out = Command::new("./gradlew").args(["-q", "lintDebug", "-PkilnLint"]).current_dir(&sample).env("ANDROID_HOME", env::sdk_dir()).env("KILN_ROOT", env::root()).output()?;
    let log = String::from_utf8_lossy(&out.stderr);
    let text = std::fs::read_to_string(&report).unwrap_or_default();
    if text.is_empty() || (!out.status.success() && !log.contains("Execution failed for task ':lintDebug'")) {
        bail!("lint did not run\n{}{log}", String::from_utf8_lossy(&out.stdout));
    }
    let errors: Vec<_> = text.lines().filter(|l| l.contains(": Error: ") && l.ends_with(']')).map(|l| l.split_once("/platform/android/java/").map_or(l, |(_, r)| r)).collect();
    if !errors.is_empty() {
        bail!("{} lint errors\n{}", errors.len(), errors.join("\n"));
    }
    ui::result(json!({ "ok": true }), "No lint errors.");
    Ok(())
}

/// The bridge's checks from C++, C and Rust: three samples with the same Kotlin.
fn bridge_test(device: &device::Device) -> Result<()> {
    let mut failed = false;
    for sample in ["bridge", "bridge-c", "bridge-rust"] {
        println!("{sample}");
        failed |= !bridge_test_of(device, &Project::load(&env::root().join("samples").join(sample))?)?;
    }
    if failed {
        bail!("the bridge's checks failed");
    }
    Ok(())
}

fn bridge_test_of(device: &device::Device, sample: &Project) -> Result<bool> {
    let apk = crate::build::apk(sample, &crate::build::Options { debug: false, ..Default::default() }, &[device.abi()?], None)?;
    ui::output(device.adb().arg("install").arg("-r").arg(&apk))?;
    let package = &sample.app.package;
    device.shell(&format!("am force-stop {package}"))?;
    // Its answers come through the log, which some phones silence.
    device.shell("setprop log.tag.kiln-bridge I")?;
    let mut failed = false;
    let mut run = |name: &str| -> Result<()> {
        ui::output(device.adb().args(["logcat", "-c"]))?;
        device.shell(&format!("am broadcast -n {package}/.SelfTest"))?;
        let mut line = None;
        for _ in 0..60 {
            line = ui::output(device.adb().args(["logcat", "-d", "-s", "kiln-bridge:I"]))?.lines().find_map(|l| Some(l.split_once("bridge self-test:")?.1.trim().to_string()));
            if line.is_some() {
                break;
            }
            std::thread::sleep(Duration::from_millis(500));
        }
        for l in ui::output(device.adb().args(["logcat", "-d", "-s", "kiln-bridge:E"]))?.lines().filter(|l| l.contains("failed:")) {
            println!("{l}");
        }
        let line = line.unwrap_or_else(|| "no answer".into());
        failed |= !line.contains(" 0 failed");
        println!("{name}: {line}");
        Ok(())
    };
    run("no activity")?;
    device.shell(&format!("am start -W -n {}", sample.activity()))?;
    run("with the activity")?;
    device.shell("input keyevent KEYCODE_BACK")?;
    std::thread::sleep(Duration::from_secs(2));
    run("after the activity")?;
    device.shell(&format!("am force-stop {package}"))?;
    Ok(!failed)
}

/// Every value of prefix<value>" in text, sorted, once each.
fn values(text: &str, prefix: &str) -> Vec<String> {
    let name = |s: &str| s.split(|c: char| !(c.is_ascii_alphanumeric() || c == '_' || c == '.')).next().unwrap_or_default().to_string();
    let mut all: Vec<_> = text.split(prefix).skip(1).map(name).filter(|n| !n.is_empty() && !n.contains('.')).collect();
    all.sort();
    all.dedup();
    all
}

/// The AAR holds the Java host (classes.jar), a manifest declaring KilnActivity, and a Prefab
/// package "kiln" with the C and C++ headers and one static libkiln.a per ABI. An app is one shared
/// library linking libkiln.a whole (its JNI natives are only reached from Java) and exporting
/// kiln_main; KilnActivity loads it by the "dev.kiln.lib_name" meta-data. samples/gradle-notes
/// shows the Gradle and CMake side.
fn aar(abis: &[Abi], out: &Path) -> Result<()> {
    // What a C app links, besides the platform libraries (the C ABI glue is in kiln_material3).
    const ARCHIVES: [&str; 14] = ["kiln_streaming", "kiln_glass", "kiln_navigation", "kiln_paging", "kiln_constraintlayout", "kiln_android", "kiln_material3", "kiln_foundation", "kiln_core", "mcu", "hearth", "hearth_vulkan_deps", "clipper2", "skia_shadow"];
    // Platform libraries libkiln.a needs, and libc++ (static) so a C app links without a C++ driver.
    const NEEDS: [&str; 13] = ["-landroid", "-ljnigraphics", "-lnativewindow", "-lmediandk", "-laaudio", "-lcamera2ndk", "-licu", "-lz", "-llog", "-lvulkan", "-lc++_static", "-lc++abi", "-lm"];
    let android = Android::find()?;
    let root = env::root();
    let staging = root.join("build/aar");
    fresh(&staging)?;
    let modules = staging.join("prefab/modules");
    let write = |path: &Path, text: &str| -> Result<()> {
        std::fs::create_dir_all(path.parent().unwrap())?;
        Ok(std::fs::write(path, text)?)
    };
    let ndk = env::ndk_major(&android.ndk).context("the NDK has no source.properties")?;
    for abi in all_or(abis) {
        ui::status(format!("Building kiln for {}", abi.name()));
        let tree = Tree::without_apps(Target::Android { abi, lto: false })?;
        tree.build(&[&ARCHIVES[..], &["kiln_volition", "kiln_sqlite", "kiln_sqlite3"]].concat())?;
        let library = |name: &str| tree.dir.join(format!("lib{name}.a"));
        let folder = |module: &str| modules.join(module).join("libs").join(format!("android.{}", abi.name()));
        for module in ["kiln", "kiln_volition", "kiln_sqlite3"] {
            write(&folder(module).join("abi.json"), &format!("{{ \"abi\": \"{}\", \"api\": {}, \"ndk\": {ndk}, \"stl\": \"c++_static\", \"static\": true }}\n", abi.name(), env::MIN_SDK))?;
        }
        // Each module's archives, merged into one.
        for (module, archives) in [("kiln", &ARCHIVES[..]), ("kiln_volition", &["kiln_volition"]), ("kiln_sqlite3", &["kiln_sqlite", "kiln_sqlite3"])] {
            let merged = folder(module).join(format!("lib{module}.a"));
            let script = staging.join("merge.mri");
            let add: String = archives.iter().map(|a| format!("ADDLIB {}\n", library(a).display())).collect();
            write(&script, &format!("CREATE {}\n{add}SAVE\nEND\n", merged.display()))?;
            ui::output(Command::new("sh").args(["-c", "exec \"$0\" -M < \"$1\""]).arg(android.llvm("llvm-ar")).arg(&script))?;
            std::fs::remove_file(script)?;
            ui::output(Command::new(android.llvm("llvm-strip")).arg("--strip-debug").arg(&merged).arg("-o").arg(&merged))?;
        }
        // An app links it whole with NEEDS alone: this fails when one is missing there.
        let target = if abi.name() == "arm64-v8a" { "aarch64" } else { "x86_64" };
        let linked = staging.join("linked.so");
        ui::output(Command::new(android.llvm("clang")).arg(format!("--target={target}-linux-android{}", env::MIN_SDK))
            .args(["-shared", "-Wl,--no-undefined", "-Wl,--defsym=kiln_main=0", "-Wl,--whole-archive"]).arg(folder("kiln").join("libkiln.a"))
            .arg("-Wl,--no-whole-archive").args(NEEDS).arg("-o").arg(&linked))?;
        std::fs::remove_file(linked)?;
    }
    let include = modules.join("kiln/include/kiln");
    std::fs::create_dir_all(&include)?;
    // The headers of the C ABI and kiln++ (kiln.hpp is the in-tree C++ API's entry: not shipped).
    // The database's go with its library, kiln_sqlite3.
    let database = modules.join("kiln_sqlite3/include/kiln");
    std::fs::create_dir_all(&database)?;
    for file in std::fs::read_dir(root.join("include/kiln"))? {
        let file = file?;
        let name = file.file_name();
        if name != "kiln.hpp" && name != "api.txt" {
            let to = if name.to_string_lossy().contains("_db.") { &database } else { &include };
            std::fs::copy(file.path(), to.join(name))?;
        }
    }
    // The version script an app's library links with: it exports JNI_OnLoad alone, so the linker
    // drops the kiln code the app never reaches.
    std::fs::copy(root.join("platform/android/app.map"), include.join("app.map"))?;
    write(&modules.join("kiln/module.json"), &format!("{}
", serde_json::json!({ "export_libraries": NEEDS, "library_name": "libkiln" })))?;
    let sqlite = modules.join("kiln_sqlite3");
    std::fs::create_dir_all(sqlite.join("include"))?;
    std::fs::copy(root.join("vendor/sqlite/sqlite3.h"), sqlite.join("include/sqlite3.h"))?;
    write(&sqlite.join("module.json"), "{ \"export_libraries\": [\":kiln\"], \"library_name\": \"libkiln_sqlite3\" }\n")?;
    write(&modules.join("kiln_volition/include/kiln/volition.h"), "/* kiln_volition: link this library whole into a debug build's app library, and declare\n * dev.kiln.KilnVolition as a provider in the debug manifest, to answer Volition's commands.\n * Release builds leave it out. It has no API of its own. */\n")?;
    write(&modules.join("kiln_volition/module.json"), "{ \"export_libraries\": [\":kiln\"], \"library_name\": \"libkiln_volition\" }\n")?;
    // Prefab wants numbers: the tag's, 0.0.0 before the first.
    let version = version()?;
    let number = version.strip_prefix('v').and_then(|v| v.split('-').next()).filter(|v| v.split('.').count() == 3).unwrap_or("0.0.0");
    write(&staging.join("prefab/prefab.json"), &format!("{{ \"schema_version\": 2, \"name\": \"kiln\", \"version\": \"{number}\", \"dependencies\": [] }}\n"))?;

    let classes = java::classes(&android)?;
    let mut jar = ZipWriter::new(std::fs::File::create(staging.join("classes.jar"))?);
    for file in files(&classes) {
        jar.start_file(file.strip_prefix(&classes)?.to_string_lossy(), SimpleFileOptions::default())?;
        jar.write_all(&std::fs::read(&file)?)?;
    }
    jar.finish()?;
    write(&staging.join("AndroidManifest.xml"), &fill(include_str!("../templates/aar-manifest.xml"),
        &[("min_sdk", &env::MIN_SDK.to_string()), ("queries", template::QUERIES), ("components", &fill(template::COMPONENTS, &[("package", "${applicationId}")]))]))?;

    // kiln's resources, raw as an AAR carries them, and their names.
    let res = staging.join("res");
    copy(&root.join("platform/android/res"), &res)?;
    let read = |folder: &str| files_with(&res.join(folder), "xml").iter().map(|f| std::fs::read_to_string(f).unwrap_or_default()).collect::<String>();
    let mut names = String::new();
    let mut add = |kind: &str, all: Vec<String>| all.iter().for_each(|n| names.push_str(&format!("int {kind} {n} 0x0\n")));
    let stems = |folder: &str| files_with(&res.join(folder), "xml").iter().map(|f| f.file_stem().unwrap().to_string_lossy().into_owned()).collect::<Vec<_>>();
    add("layout", stems("layout"));
    add("id", values(&read("layout"), "@+id/"));
    add("drawable", stems("drawable"));
    add("color", stems("color"));
    for kind in ["color", "dimen", "style"] {
        add(kind, values(&read("values"), &format!("<{kind} name=\"")));
    }
    write(&staging.join("R.txt"), &names)?;
    // For an app that shrinks its code: native code finds kiln's Java by name, and the androidx
    // interfaces kiln's embedded-View holder implements are the app's to bring.
    write(&staging.join("proguard.txt"), "-keep class dev.kiln.** { *; }\n-dontwarn androidx.core.view.NestedScrollingParent\n-dontwarn androidx.core.view.NestedScrollingParent2\n-dontwarn androidx.core.view.NestedScrollingParent3\n")?;

    if let Some(dir) = out.parent() {
        std::fs::create_dir_all(dir)?;
    }
    let mut aar = ZipWriter::new(std::fs::File::create(out)?);
    for part in ["AndroidManifest.xml", "classes.jar", "R.txt", "proguard.txt", "prefab", "res"] {
        for file in files(&staging.join(part)) {
            aar.start_file(file.strip_prefix(&staging)?.to_string_lossy(), SimpleFileOptions::default())?;
            std::io::copy(&mut std::fs::File::open(&file)?, &mut aar)?;
        }
    }
    aar.finish()?;
    crate::build::built(out)
}

#[cfg(test)]
mod tests {
    #[test]
    fn resource_names() {
        let text = "<a id=\"@+id/two\"/><b id=\"@+id/one\"/><c id=\"@+id/two\"/>";
        assert_eq!(super::values(text, "@+id/"), ["one", "two"]);
        assert_eq!(super::values("<style name=\"A.B\"><style name=\"C\">", "<style name=\""), ["C"]);
    }
}
