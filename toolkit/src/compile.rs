//! How a debug app's files are compiled: with the headers a file includes compiled beforehand,
//! which takes most of the time. A file still sees only what it includes itself.
//!
//! CMake runs this in front of the compiler. The headers are compiled ahead by hot reload
//! (KILN_PRECOMPILE); without them it is the plain compiler.
use std::path::{Path, PathBuf};
use std::process::Command;
use std::time::Duration;

use anyhow::{Context, Result};

use crate::env;
use crate::hot::hash;

/// The system headers a file includes before anything else.
fn includes(source: &str) -> String {
    let mut out = String::new();
    let mut comment = false;
    for line in source.lines().map(str::trim) {
        if comment || line.starts_with("/*") {
            comment = !line.contains("*/");
        } else if line.strip_prefix("#include").is_some_and(|l| l.trim_start().starts_with('<')) {
            out.push_str(line.split("//").next().unwrap_or(line).trim_end());
            out.push('\n');
        } else if !(line.is_empty() || line.starts_with("//") || line.starts_with("#include") || line.starts_with("#pragma")) {
            break;
        }
    }
    out
}

struct Headers {
    text: String,
    flags: Vec<String>,
    file: PathBuf,
}

impl Headers {
    fn of(compiler: &str, args: &[String]) -> Option<Headers> {
        let source = args.iter().position(|a| a == "-c").and_then(|i| args.get(i + 1))?;
        if !["cpp", "cc", "cxx"].iter().any(|e| source.ends_with(&format!(".{e}"))) || !Path::new(compiler).file_name()?.to_str()?.contains("clang") {
            return None;
        }
        let text = includes(&std::fs::read_to_string(source).ok()?);
        let mut flags = Vec::new();
        let mut rest = args.iter();
        while let Some(arg) = rest.next() {
            match arg.as_str() {
                "-o" | "-MF" | "-MT" | "-MQ" | "-c" => drop(rest.next()),
                "-MD" | "-MMD" => {}
                _ => flags.push(arg.clone()),
            }
        }
        let made = std::fs::metadata(compiler).and_then(|m| m.modified()).ok();
        // An app's own folders (its generated resources) do not change the system's headers.
        let key = hash(&(compiler, made, &flags, &text));
        (!text.is_empty()).then(|| Headers { text, flags, file: env::root().join("build/pch").join(format!("{key:016x}.pch")) })
    }

    fn make(&self, compiler: &str) -> Result<()> {
        let dir = self.file.parent().context("no folder")?;
        std::fs::create_dir_all(dir)?;
        let header = self.file.with_extension("hpp");
        let lock = std::fs::File::create(self.file.with_extension("lock"))?;
        lock.lock()?;
        if self.file.exists() {
            return Ok(());
        }
        std::fs::write(&header, &self.text)?;
        let part = self.file.with_extension("part");
        crate::ui::output(Command::new(compiler).args(&self.flags).args(["-fpch-instantiate-templates", "-x", "c++-header"]).arg(&header)
            .arg("-MD").arg("-MT").arg("headers").arg("-MF").arg(self.file.with_extension("d")).arg("-o").arg(&part))?;
        std::fs::rename(part, &self.file)?;
        tidy(dir);
        Ok(())
    }
}

/// Keeps the headers used lately: each is some 80 MB.
fn tidy(dir: &Path) {
    let mut all: Vec<_> = crate::cache::files_with(dir, "pch").into_iter().filter_map(|p| Some((p.metadata().ok()?.accessed().ok()?, p))).collect();
    all.sort();
    let extra = all.len().saturating_sub(24);
    for (time, path) in all.into_iter().take(extra) {
        if time.elapsed().is_ok_and(|t| t > Duration::from_secs(3600)) {
            for extension in ["pch", "hpp", "d", "lock"] {
                let _ = std::fs::remove_file(path.with_extension(extension));
            }
        }
    }
}

/// Runs a compiler command; returns its exit code.
pub fn run(words: &[String]) -> Result<i32> {
    let (compiler, args) = words.split_first().context("no compiler")?;
    let headers = Headers::of(compiler, args);
    if std::env::var_os("KILN_PRECOMPILE").is_some() {
        if let Some(h) = headers {
            h.make(compiler)?;
        }
        return Ok(0);
    }
    if let Some(h) = headers.filter(|h| h.file.exists()) {
        let out = Command::new(compiler).arg("-include-pch").arg(&h.file).args(args).output()?;
        let text = String::from_utf8_lossy(&out.stderr);
        // Made before one of its headers changed, or by another compiler: the plain way then.
        if out.status.success() || !(text.contains("PCH") || text.contains("precompiled")) {
            eprint!("{text}");
            if out.status.success() {
                add_headers(args, &h.file.with_extension("d"))?;
            }
            return Ok(out.status.code().unwrap_or(1));
        }
        let _ = std::fs::remove_file(&h.file);
    }
    Ok(Command::new(compiler).args(args).status()?.code().unwrap_or(1))
}

/// Ninja learns what a file includes from the compiler, which leaves out what was precompiled.
fn add_headers(args: &[String], known: &Path) -> Result<()> {
    let Some(file) = args.iter().position(|a| a == "-MF").and_then(|i| args.get(i + 1)) else { return Ok(()) };
    let (Ok(text), Ok(known)) = (std::fs::read_to_string(file), std::fs::read_to_string(known)) else { return Ok(()) };
    let more = known.split_once(':').map_or("", |(_, d)| d).trim_end();
    if let Some((target, own)) = text.split_once(": ") {
        std::fs::write(file, format!("{target}:{more} \\\n  {own}"))?;
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn takes_the_first_system_headers() {
        let source = "// A file.\n#include \"Own.h\"\n\n#include <a.h>   // why\n#include <b/c.h>\n#include \"gen.h\"\nusing namespace x;\n#include <late.h>\n";
        assert_eq!(includes(source), "#include <a.h>\n#include <b/c.h>\n");
        assert_eq!(includes("#define X\n#include <a.h>\n"), "");
    }
}
