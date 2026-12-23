//! Kiln's compiled parts, ready-made: a release has the object files of kiln's libraries for the usual
//! targets, and a build takes them in place of compiling kiln.
//!
//! They fit one state of kiln's sources and one compiler, and their name says which. Without a release,
//! a fitting download or a network, kiln is compiled as ever.
use std::io::Read;
use std::path::{Path, PathBuf};
use std::process::Command;

use anyhow::{Context, Result, bail};
use sha2::{Digest, Sha256};

use crate::cache::{files, fresh};
use crate::cmake::{self, Target, Tree};
use crate::{env, ui};

const RELEASES: &str = "https://github.com/mKonic/kiln/releases/download";

/// What kiln's libraries are made from.
const SOURCES: [&str; 17] = ["CMakeLists.txt", "cmake", "connect", "constraintlayout", "core", "foundation", "glass", "include", "material3",
    "navigation", "navigation3", "paging", "platform", "render", "sqlite", "testing", "volition"];

fn hash_of(root: &Path) -> Result<String> {
    let mut hash = Sha256::new();
    for part in SOURCES.iter().copied().chain(["vendor"]) {
        for file in files(&root.join(part)) {
            let name = file.strip_prefix(root)?;
            // Git's own files say where a checkout is, not what is in it.
            if name.components().any(|c| c.as_os_str() == ".git" || c.as_os_str() == "__pycache__") {
                continue;
            }
            let bytes = std::fs::read(&file)?;
            hash.update(name.as_os_str().as_encoded_bytes());
            hash.update([0]);
            hash.update((bytes.len() as u64).to_le_bytes());
            hash.update(bytes);
        }
    }
    Ok(hash.finalize().iter().take(8).map(|b| format!("{b:02x}")).collect())
}

/// The distribution whose libraries the desktop's objects link with, its older versions having older ones.
fn distribution(os_release: &str) -> Option<String> {
    let field = |key: &str| os_release.lines().find_map(|l| Some(l.strip_prefix(key)?.strip_prefix('=')?.trim_matches('"').to_string()));
    let id = field("ID")?;
    let like = field("ID_LIKE").unwrap_or_default();
    if id == "arch" || like.split(' ').any(|l| l == "arch") {
        return Some("arch".into());
    }
    Some(format!("{id}{}", field("VERSION_ID")?))
}

/// The first of the numbers that a macro has in what the preprocessor says.
fn macro_number(text: &str, name: &str) -> Option<String> {
    let value = text.lines().find_map(|l| l.strip_prefix("#define ")?.strip_prefix(name)?.strip_prefix(' '))?;
    Some(value.trim_matches('"').chars().take_while(char::is_ascii_digit).collect())
}

/// The compiler and libraries that objects for target go with; none for a target that has no downloads.
fn platform(target: Target) -> Option<String> {
    match target {
        Target::Android { lto: true, .. } => None,
        Target::Android { abi, .. } => Some(format!("{}-ndk{}", abi.name(), env::ndk_major(&env::ndk_dir())?)),
        Target::Desktop if cfg!(target_arch = "x86_64") => {
            let system = distribution(&std::fs::read_to_string("/etc/os-release").ok()?)?;
            let macros = ui::output(Command::new("clang++").args(["-x", "c++", "-std=gnu++23", "-dM", "-E", "-include", "version", "/dev/null"])).ok()?;
            Some(format!("{system}-clang{}-gcc{}", macro_number(&macros, "__clang_major__")?, macro_number(&macros, "_GLIBCXX_RELEASE")?))
        }
        Target::Desktop => None,
    }
}

fn name(target: Target) -> Result<Option<String>> {
    let Some(platform) = platform(target) else { return Ok(None) };
    Ok(Some(format!("kiln-{platform}-{}", hash_of(&env::root())?)))
}

/// Where the downloads are: those of the release that this kiln is, or comes after.
fn place() -> Option<String> {
    if let Ok(place) = std::env::var("KILN_READY") {
        return (!place.is_empty() && place != "off").then_some(place);
    }
    let tag = ui::output(Command::new("git").arg("-C").arg(env::root()).args(["describe", "--tags", "--abbrev=0", "--match", "v[0-9]*"])).ok()?;
    Some(format!("{RELEASES}/{}", tag.trim()))
}

/// The folder with a library's objects each, for a tree in dir that has no kiln of its own yet.
pub fn find(target: Target, dir: &Path) -> Option<PathBuf> {
    let place = place()?;
    if std::env::var("KILN_CONFIG").is_ok_and(|c| c != "RelWithDebInfo") {
        return None;
    }
    // Who has compiled kiln here goes on with that: only what changes is compiled again.
    let uses = std::fs::read_to_string(dir.join("kiln.args")).is_ok_and(|a| a.lines().any(|l| l.strip_prefix("-DKILN_READY=").is_some_and(|v| !v.is_empty())));
    if !uses && dir.join("libkiln_core.a").exists() {
        return None;
    }
    match fetch(&place, target) {
        Ok(found) => found,
        Err(error) => {
            ui::status(format!("Compiling kiln: its ready-made parts could not be used ({error:#})"));
            None
        }
    }
}

fn fetch(place: &str, target: Target) -> Result<Option<PathBuf>> {
    let Some(name) = name(target)? else { return Ok(None) };
    let all = env::root().join("build/ready");
    let folder = all.join(&name);
    if folder.join("done").exists() {
        return Ok(Some(folder));
    }
    let file = format!("{name}.tar.zst");
    let absent = all.join(format!("{name}.absent"));
    if std::fs::read_to_string(&absent).is_ok_and(|p| p == place) {
        return Ok(None);
    }
    std::fs::create_dir_all(&all)?;
    let download = all.join(&file);
    if let Some(dir) = place.strip_prefix('/') {
        let from = Path::new("/").join(dir).join(&file);
        if !from.exists() {
            return Ok(None);
        }
        std::fs::copy(&from, &download)?;
    } else {
        ui::status("Looking for ready-made parts of kiln");
        let out = Command::new("curl").args(["--silent", "--show-error", "--location", "--connect-timeout", "10", "--write-out", "%{http_code}", "--output"])
            .arg(&download).arg(format!("{place}/{file}")).output().context("curl")?;
        let code = String::from_utf8_lossy(&out.stdout).trim().to_string();
        if !out.status.success() || code != "200" {
            let _ = std::fs::remove_file(&download);
            if out.status.success() && code == "404" {
                std::fs::write(&absent, place)?;
                return Ok(None);
            }
            bail!("{place}: {}", if out.status.success() { code } else { String::from_utf8_lossy(&out.stderr).trim().to_string() });
        }
    }
    let part = all.join(format!("{name}.part"));
    fresh(&part)?;
    let unpacked = unpack(std::fs::File::open(&download)?, &part);
    let _ = std::fs::remove_file(&download);
    unpacked.context("unpacking")?;
    std::fs::write(part.join("done"), "")?;
    if folder.exists() {
        std::fs::remove_dir_all(&folder)?;
    }
    std::fs::rename(&part, &folder)?;
    Ok(Some(folder))
}

fn unpack(from: impl Read, to: &Path) -> Result<()> {
    let plain = ruzstd::decoding::StreamingDecoder::new(std::io::BufReader::new(from)).map_err(|e| anyhow::anyhow!("{e}"))?;
    tar::Archive::new(plain).unpack(to)?;
    Ok(())
}

/// kiln dev ready: compiles kiln for target and writes the download that find looks for into out.
pub fn make(target: Target, out: &Path) -> Result<PathBuf> {
    let name = name(target)?.context("there are no ready-made parts for this target")?;
    let platform = platform(target).unwrap_or_default();
    let tree = Tree::own(target, &env::root().join("build/ready-made").join(&platform), &[
        // As an app's build has it, but without debug information, which is most of the size, and without this folder's name.
        format!("-DCMAKE_CXX_FLAGS_RELWITHDEBINFO=-O2 -DNDEBUG -g0 -ffile-prefix-map={}=kiln", env::root().display()),
        format!("-DCMAKE_C_FLAGS_RELWITHDEBINFO=-O2 -DNDEBUG -g0 -ffile-prefix-map={}=kiln", env::root().display()),
    ])?;
    let targets = ui::output(Command::new("ninja").arg("-C").arg(&tree.dir).args(["-t", "targets", "all"]))?;
    let libraries: Vec<&str> = targets.lines().filter_map(|l| l.split_once(": ")).map(|(t, _)| t).filter(|t| t.starts_with("lib") && t.ends_with(".a")).collect();
    tree.build(&libraries)?;

    std::fs::create_dir_all(out)?;
    let plain = out.join(format!("{name}.tar"));
    let mut archive = tar::Builder::new(std::io::BufWriter::new(std::fs::File::create(&plain)?));
    archive.mode(tar::HeaderMode::Deterministic);
    for library in &libraries {
        let folder = library.trim_start_matches("lib").trim_end_matches(".a");
        for (i, object) in tree.inputs(&tree.dir.join(library))?.iter().filter(|f| f.extension().is_some_and(|e| e == "o")).enumerate() {
            let stem = object.file_name().unwrap_or_default().to_string_lossy();
            archive.append_path_with_name(object, format!("{folder}/{i:04}-{stem}"))?;
        }
    }
    archive.into_inner()?;
    let made = out.join(format!("{name}.tar.zst"));
    ui::output(Command::new("zstd").args(["-19", "-T0", "--long=23", "--force", "--quiet", "--rm"]).arg(&plain).arg("-o").arg(&made))?;
    Ok(made)
}

/// The argument that has CMake use the objects in folder, or compile.
pub fn argument(folder: Option<&Path>) -> String {
    format!("-DKILN_READY={}", folder.map(|f| f.display().to_string()).unwrap_or_default())
}

/// Which targets kiln dev ready makes.
pub fn targets(desktop: bool, abis: &[cmake::Abi]) -> Vec<Target> {
    let all = !desktop && abis.is_empty();
    let abis = if all { &cmake::Abi::ALL[..] } else { abis };
    abis.iter().map(|&abi| Target::Android { abi, lto: false }).chain((desktop || all).then_some(Target::Desktop)).collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn distributions_and_compilers() {
        assert_eq!(distribution("NAME=CachyOS\nID=cachyos\nID_LIKE=arch\n").as_deref(), Some("arch"));
        assert_eq!(distribution("ID=arch\n").as_deref(), Some("arch"));
        assert_eq!(distribution("ID=ubuntu\nID_LIKE=debian\nVERSION_ID=\"26.04\"\n").as_deref(), Some("ubuntu26.04"));
        assert_eq!(distribution("ID=gentoo\n"), None);
        assert_eq!(macro_number("#define __clang_major__ 21\n#define _GLIBCXX_RELEASE 15\n", "_GLIBCXX_RELEASE").as_deref(), Some("15"));
    }

    #[test]
    fn a_change_to_the_sources_is_another_name() {
        let dir = std::env::temp_dir().join(format!("kiln-ready-{}", std::process::id()));
        fresh(&dir).unwrap();
        std::fs::create_dir_all(dir.join("core/src")).unwrap();
        std::fs::write(dir.join("core/src/a.cpp"), "1").unwrap();
        let first = hash_of(&dir).unwrap();
        std::fs::write(dir.join("README.md"), "no part of it").unwrap();
        assert_eq!(hash_of(&dir).unwrap(), first);
        std::fs::write(dir.join("core/src/b.cpp"), "").unwrap();
        assert_ne!(hash_of(&dir).unwrap(), first);
        std::fs::remove_dir_all(&dir).unwrap();
    }
}
