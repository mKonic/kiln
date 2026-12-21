//! An app: kiln.toml and the folder it is in.
use std::path::{Path, PathBuf};

use anyhow::{Context, Result, bail};
use serde::Deserialize;

use crate::env;

#[derive(Deserialize, Debug)]
#[serde(deny_unknown_fields)]
struct File {
    app: App,
    #[serde(default)]
    splash: Splash,
    #[serde(default)]
    android: Android,
}

#[derive(Deserialize, Debug)]
#[serde(deny_unknown_fields, rename_all = "kebab-case")]
pub struct App {
    /// The target kiln_add_app names in CMakeLists.txt.
    pub name: String,
    /// The Android application id.
    pub package: String,
    #[serde(default)]
    pub label: String,
    #[serde(default = "first_version")]
    pub version: String,
    /// The number that grows with each published build (versionCode).
    #[serde(default = "first_build")]
    pub build: u32,
    pub icon: Option<Icon>,
    #[serde(default)]
    pub permissions: Vec<String>,
    /// kiln::glance widgets, each with res/xml/<name>_widget.xml.
    #[serde(default)]
    pub widgets: Vec<String>,
    /// The language of res/values.
    #[serde(default = "english")]
    pub default_locale: String,
}

fn first_version() -> String {
    "1.0".into()
}
fn first_build() -> u32 {
    1
}
fn english() -> String {
    "en".into()
}

#[derive(Deserialize, Debug)]
#[serde(untagged)]
pub enum Icon {
    /// A 192 px PNG.
    File(String),
    Layers(IconLayers),
}

/// An adaptive icon: 432 px layers, the inner 288 px visible.
#[derive(Deserialize, Debug)]
#[serde(deny_unknown_fields)]
pub struct IconLayers {
    pub foreground: String,
    /// A PNG or a #rrggbb colour.
    #[serde(default = "white")]
    pub background: String,
    /// For themed icons.
    pub monochrome: Option<String>,
}
fn white() -> String {
    "#FFFFFF".into()
}

#[derive(Deserialize, Debug, Default)]
#[serde(deny_unknown_fields, rename_all = "kebab-case")]
pub struct Splash {
    pub background: Option<String>,
    pub icon: Option<String>,
    pub icon_background: Option<String>,
}

/// Additions to the manifest kiln writes: files with elements, and attributes.
#[derive(Deserialize, Debug, Default)]
#[serde(deny_unknown_fields, rename_all = "kebab-case")]
pub struct Android {
    pub manifest: Option<String>,
    pub application: Option<String>,
    pub activity: Option<String>,
    #[serde(default)]
    pub application_attributes: String,
    #[serde(default)]
    pub activity_attributes: String,
}

#[derive(Debug)]
pub struct Project {
    pub dir: PathBuf,
    pub app: App,
    pub splash: Splash,
    pub android: Android,
}

impl Project {
    pub fn load(dir: &Path) -> Result<Project> {
        let dir = dir.canonicalize().with_context(|| format!("no folder {}", dir.display()))?;
        let path = dir.join("kiln.toml");
        let text = std::fs::read_to_string(&path).with_context(|| format!("no kiln.toml in {}", dir.display()))?;
        let mut file: File = toml::from_str(&text).with_context(|| format!("in {}", path.display()))?;
        if !valid_name(&file.app.name) {
            bail!("{}: an app's name is lower case letters, digits, - and _", path.display());
        }
        if !valid_package(&file.app.package) {
            bail!("{}: \"{}\" is not an application id (com.example.name)", path.display(), file.app.package);
        }
        if file.app.label.is_empty() {
            file.app.label = file.app.name.clone();
        }
        Ok(Project { dir, app: file.app, splash: file.splash, android: file.android })
    }

    /// The app named on the command line (one of kiln's samples or a folder), else the one the
    /// current folder is in.
    pub fn find(named: Option<&str>) -> Result<Project> {
        if let Some(name) = named {
            let sample = env::root().join("samples").join(name);
            if valid_name(name) && !Path::new(name).join("kiln.toml").exists() && sample.join("kiln.toml").exists() {
                return Project::load(&sample);
            }
            if !Path::new(name).exists() {
                bail!("no app \"{name}\": give an app's folder or one of kiln's samples (kiln samples lists them)");
            }
            return Project::load(Path::new(name));
        }
        match Project::here()? {
            Some(project) => Ok(project),
            None => bail!("no kiln.toml here: run this in an app's folder, or name the app (kiln create makes one)"),
        }
    }

    pub fn here() -> Result<Option<Project>> {
        let current = std::env::current_dir()?;
        current.ancestors().find(|d| d.join("kiln.toml").exists()).map(Project::load).transpose()
    }

    pub fn is_sample(&self) -> bool {
        env::root().canonicalize().is_ok_and(|root| self.dir.starts_with(root.join("samples")))
    }
    /// Gradle builds apps with Kotlin, Java or Maven dependencies of their own.
    pub fn is_gradle(&self) -> bool {
        self.dir.join("build.gradle.kts").exists()
    }
    /// Cargo builds apps in Rust.
    pub fn is_cargo(&self) -> bool {
        self.dir.join("Cargo.toml").exists()
    }
    /// Where the app's APK or bundle goes.
    pub fn output(&self, extension: &str) -> PathBuf {
        let dir = if self.is_sample() { env::root().join("build/apk") } else { self.dir.join("build") };
        dir.join(format!("{}.{extension}", self.app.name))
    }
    pub fn folder(&self, name: &str) -> Option<PathBuf> {
        Some(self.dir.join(name)).filter(|d| d.is_dir())
    }
    pub fn file(&self, name: &str) -> Result<PathBuf> {
        let path = self.dir.join(name);
        if !path.exists() {
            bail!("{}: there is no {name}", self.dir.join("kiln.toml").display());
        }
        Ok(path)
    }
    pub fn activity(&self) -> String {
        format!("{}/dev.kiln.KilnActivity", self.app.package)
    }
}

pub fn samples() -> Vec<Project> {
    let mut dirs: Vec<_> = std::fs::read_dir(env::root().join("samples")).into_iter().flatten().flatten().map(|e| e.path()).filter(|d| d.join("kiln.toml").exists()).collect();
    dirs.sort();
    dirs.iter().filter_map(|d| Project::load(d).ok()).collect()
}

pub fn valid_name(name: &str) -> bool {
    name.starts_with(|c: char| c.is_ascii_lowercase()) && name.chars().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '-' || c == '_')
}

pub fn valid_package(id: &str) -> bool {
    id.split('.').count() > 1
        && id.split('.').all(|part| part.starts_with(|c: char| c.is_ascii_alphabetic()) && part.chars().all(|c| c.is_ascii_alphanumeric() || c == '_'))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names_and_ids() {
        assert!(valid_name("notes-2"));
        assert!(!valid_name("Notes"));
        assert!(!valid_name("../x"));
        assert!(valid_package("com.example.notes_2"));
        assert!(!valid_package("notes"));
        assert!(!valid_package("com.2x"));
    }

    #[test]
    fn every_sample_loads() {
        for dir in std::fs::read_dir(env::root().join("samples")).unwrap().flatten().map(|e| e.path()).filter(|d| d.join("kiln.toml").exists()) {
            let project = Project::load(&dir).unwrap();
            assert_eq!(project.app.name, dir.file_name().unwrap().to_string_lossy());
        }
    }

    #[test]
    fn a_misspelt_setting_is_an_error() {
        assert!(toml::from_str::<File>("[app]\nname = 'a'\npackage = 'b.c'\npermission = []").is_err());
    }
}
