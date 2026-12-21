//! Skipping a step whose inputs are what they were when it last ran.
use std::hash::{DefaultHasher, Hash, Hasher};
use std::os::unix::fs::MetadataExt;
use std::path::{Path, PathBuf};

use anyhow::Result;

#[derive(Default)]
pub struct Inputs(DefaultHasher);

impl Inputs {
    pub fn text(mut self, text: impl Hash) -> Inputs {
        text.hash(&mut self.0);
        self
    }
    /// A file, or every file under a folder: its path, size and time.
    pub fn path(mut self, path: &Path) -> Inputs {
        for file in files(path) {
            if let Ok(m) = file.metadata() {
                (&file, m.len(), m.mtime(), m.mtime_nsec(), m.ino()).hash(&mut self.0);
            }
        }
        self
    }
    pub fn paths<'a>(self, paths: impl IntoIterator<Item = &'a PathBuf>) -> Inputs {
        paths.into_iter().fold(self, |i, p| i.path(p))
    }

    /// Runs step unless output exists and was made from the same inputs. Returns whether it ran.
    pub fn make(self, output: &Path, step: impl FnOnce() -> Result<()>) -> Result<bool> {
        let mut stamp = output.as_os_str().to_owned();
        stamp.push(".key");
        self.make_noting(output, Path::new(&stamp), step)
    }

    /// make, with what it remembers kept in stamp instead of beside output.
    pub fn make_noting(self, output: &Path, stamp: &Path, step: impl FnOnce() -> Result<()>) -> Result<bool> {
        let key = format!("{:016x}", self.text(output).0.finish());
        if output.exists() && std::fs::read_to_string(stamp).is_ok_and(|k| k == key) {
            return Ok(false);
        }
        let _ = std::fs::remove_file(stamp);
        if let Some(dir) = output.parent() {
            std::fs::create_dir_all(dir)?;
        }
        step()?;
        std::fs::write(stamp, key)?;
        Ok(true)
    }
}

/// The files under path, sorted (path itself when it is a file).
pub fn files(path: &Path) -> Vec<PathBuf> {
    fn walk(path: &Path, out: &mut Vec<PathBuf>) {
        if path.is_dir() {
            for entry in std::fs::read_dir(path).into_iter().flatten().flatten() {
                walk(&entry.path(), out);
            }
        } else if path.exists() {
            out.push(path.into());
        }
    }
    let mut out = Vec::new();
    walk(path, &mut out);
    out.sort();
    out
}

pub fn files_with(path: &Path, extension: &str) -> Vec<PathBuf> {
    files(path).into_iter().filter(|f| f.extension().is_some_and(|e| e == extension)).collect()
}

/// An empty folder.
pub fn fresh(dir: &Path) -> Result<()> {
    if dir.exists() {
        std::fs::remove_dir_all(dir)?;
    }
    Ok(std::fs::create_dir_all(dir)?)
}

/// Copies what is in from into to, over what is there.
pub fn copy(from: &Path, to: &Path) -> Result<()> {
    for file in files(from) {
        let target = to.join(file.strip_prefix(from)?);
        std::fs::create_dir_all(target.parent().unwrap())?;
        std::fs::copy(&file, target)?;
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_step_runs_again_only_when_its_inputs_change() {
        let dir = std::env::temp_dir().join(format!("kiln-cache-{}", std::process::id()));
        fresh(&dir).unwrap();
        let (input, output) = (dir.join("in"), dir.join("out"));
        std::fs::write(&input, "1").unwrap();
        let run = || Inputs::default().path(&input).make(&output, || Ok(std::fs::write(&output, "x")?)).unwrap();
        assert!(run());
        assert!(!run());
        std::fs::write(&input, "22").unwrap();
        assert!(run());
        std::fs::remove_file(&output).unwrap();
        assert!(run());
        // A failed step is not taken for done.
        std::fs::write(&input, "333").unwrap();
        assert!(Inputs::default().path(&input).make(&output, || anyhow::bail!("no")).is_err());
        assert!(run());
        std::fs::remove_dir_all(&dir).unwrap();
    }
}
