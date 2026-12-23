//! kiln create: a new app in a folder of its own.
use std::path::{Path, PathBuf};

use anyhow::{Context, Result, bail};
use serde_json::json;

use crate::project::{valid_name, valid_package};
use crate::template::{self, fill, xml};
use crate::{env, ui};

#[derive(clap::Args)]
pub struct Create {
    /// The new app's folder; its last part is the app's name
    dir: PathBuf,
    /// The Android application id [default: com.example.<name>]
    #[arg(long)]
    package: Option<String>,
    /// The name people see [default: the folder's]
    #[arg(long)]
    label: Option<String>,
    /// Add a Gradle build, for Kotlin or Java code of the app's own and Maven dependencies
    #[arg(long)]
    jvm: bool,
    /// Write the app in Rust instead of C++
    #[arg(long)]
    rust: bool,
    /// Write the app in C instead of C++
    #[arg(long, conflicts_with_all = ["rust", "jvm"])]
    c: bool,
}

// In the Rust screen with --jvm: an answer from Kotlin.
const CONTENT: &str = "\n            if let Some(host) = host(\"https://example.com/notes\") { m3::text(format!(\"Kotlin and OkHttp say {host}\")); }";

fn write(dir: &Path, name: &str, contents: impl AsRef<[u8]>) -> Result<()> {
    let path = dir.join(name);
    std::fs::create_dir_all(path.parent().unwrap())?;
    std::fs::write(&path, contents).with_context(|| format!("could not write {}", path.display()))
}

impl Create {
    pub fn run(self) -> Result<()> {
        let name = self.dir.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
        if !valid_name(&name) {
            bail!("an app's name is lower case letters, digits, - and _, like my-app");
        }
        if name.starts_with("kiln") || matches!(&*name, "test" | "all" | "clean" | "install" | "hearth" | "mcu") {
            bail!("\"{name}\" is a name kiln's own build uses; choose another");
        }
        if self.dir.read_dir().is_ok_and(|mut d| d.next().is_some()) || self.dir.is_file() {
            bail!("{} already exists", self.dir.display());
        }
        let package = self.package.unwrap_or_else(|| format!("com.example.{}", name.replace(['-', '_'], "")));
        if !valid_package(&package) {
            bail!("\"{package}\" is not an application id: use one like com.example.{}", name.replace(['-', '_'], ""));
        }
        let label = self.label.unwrap_or_else(|| name.clone());
        if label.contains(['\n', '\r']) {
            bail!("a label is one line");
        }
        std::fs::create_dir_all(&self.dir)?;
        let dir = self.dir.canonicalize()?;
        let root = env::root().canonicalize()?.display().to_string();
        let string = label.replace('\\', "\\\\").replace('\'', "\\'").replace('"', "\\\"");
        let toml_label = label.replace('\\', "\\\\").replace('"', "\\\"");
        let base = [("name", &*name), ("package", &*package), ("root", &*root)];
        let with = |label: &str, text: &str| fill(text, &[&base[..], &[("label", label)]].concat());

        write(&dir, "kiln.toml", with(&toml_label, include_str!("../templates/app/kiln.toml")))?;
        if self.rust {
            let crate_name = name.replace('-', "_");
            write(&dir, "CMakeLists.txt", with("", include_str!("../templates/rust/CMakeLists.txt")))?;
            // What --jvm adds to the files.
            let build = format!("\n[build-dependencies]\nkiln-build = {{ path = \"{root}/bindings/rust/kiln-build\" }}\n");
            let parts = if self.jvm { [&*build, include_str!("../templates/rust/gradle/bridge.rs"), CONTENT] } else { [""; 3] };
            let values = [&base[..], &[("label", &toml_label), ("build", parts[0]), ("bridge", parts[1]), ("content", parts[2])]].concat();
            write(&dir, "Cargo.toml", fill(include_str!("../templates/rust/Cargo.toml.in"), &values))?;
            write(&dir, "src/lib.rs", fill(include_str!("../templates/rust/src/lib.rs"), &values))?;
            write(&dir, "tests/count.rs", fill(include_str!("../templates/rust/tests/count.rs"), &[("crate", &crate_name)]))?;
            write(&dir, "icon.png", include_bytes!("../templates/app/icon.png"))?;
            write(&dir, ".gitignore", format!("{}/target/\n", include_str!("../templates/app/gitignore")))?;
            if self.jvm {
                write(&dir, "build.rs", include_str!("../templates/rust/gradle/build.rs"))?;
                write(&dir, "assets/.keep", "")?;
                gradle(&dir, &name, &package, &label, &with, include_str!("../templates/rust/gradle/App.kt"))?;
            }
            return created(&dir, &self.dir, &name, &package);
        }
        if self.c {
            write(&dir, "CMakeLists.txt", with("", include_str!("../templates/c/CMakeLists.txt")))?;
            write(&dir, "src/main.c", include_str!("../templates/c/src/main.c"))?;
            write(&dir, "src/counter.h", include_str!("../templates/c/src/counter.h"))?;
            write(&dir, "src/counter.c", with(&toml_label, include_str!("../templates/c/src/counter.c")))?;
            write(&dir, "tests/counter_tests.c", include_str!("../templates/c/tests/counter_tests.c"))?;
            write(&dir, "icon.png", include_bytes!("../templates/app/icon.png"))?;
            write(&dir, ".gitignore", include_str!("../templates/app/gitignore"))?;
            write(&dir, "assets/.keep", "")?;
            return created(&dir, &self.dir, &name, &package);
        }
        write(&dir, "CMakeLists.txt", with("", include_str!("../templates/app/CMakeLists.txt")))?;
        write(&dir, "src/main.cpp", include_str!("../templates/app/src/main.cpp"))?;
        write(&dir, "src/Counter.h", include_str!("../templates/app/src/Counter.h"))?;
        write(&dir, "src/Counter.cpp", include_str!("../templates/app/src/Counter.cpp"))?;
        write(&dir, "tests/CounterTests.cpp", include_str!("../templates/app/tests/CounterTests.cpp"))?;
        write(&dir, "res/values/strings.xml", with(&xml(&string), include_str!("../templates/app/res/values/strings.xml")))?;
        write(&dir, "icon.png", include_bytes!("../templates/app/icon.png"))?;
        write(&dir, ".gitignore", include_str!("../templates/app/gitignore"))?;
        std::fs::create_dir_all(dir.join("assets"))?;
        write(&dir, "assets/.keep", "")?;
        if self.jvm {
            gradle(&dir, &name, &package, &label, &with, include_str!("../templates/app/gradle/App.kt"))?;
        }
        created(&dir, &self.dir, &name, &package)
    }
}

/// The Gradle build and its Kotlin.
fn gradle(dir: &Path, name: &str, package: &str, label: &str, with: &dyn Fn(&str, &str) -> String, app: &str) -> Result<()> {
    let line = label.replace('"', "\\\"");
    write(dir, "settings.gradle.kts", with(&line, include_str!("../templates/app/gradle/settings.gradle.kts")))?;
    write(dir, "build.gradle.kts", with(&line, include_str!("../templates/app/gradle/build.gradle.kts")))?;
    write(dir, "gradle.properties", include_str!("../templates/app/gradle/gradle.properties"))?;
    write(dir, "res/mipmap-xxxhdpi/ic_launcher.png", include_bytes!("../templates/app/icon.png"))?;
    write(dir, &format!("src/main/kotlin/{}/App.kt", package.replace('.', "/")), with(&line, app))?;
    let components = fill(template::COMPONENTS, &[("package", "${applicationId}")]);
    write(dir, "src/main/AndroidManifest.xml", fill(include_str!("../templates/app/gradle/AndroidManifest.xml"),
        &[("name", name), ("label", &xml(label)), ("queries", template::QUERIES), ("components", &components)]))?;
    let wrapper = env::root().join("samples/gradle-notes");
    for file in ["gradlew", "gradle/wrapper/gradle-wrapper.jar", "gradle/wrapper/gradle-wrapper.properties"] {
        std::fs::create_dir_all(dir.join(file).parent().unwrap())?;
        std::fs::copy(wrapper.join(file), dir.join(file))?;
    }
    Ok(())
}

fn created(dir: &Path, given: &Path, name: &str, package: &str) -> Result<()> {
    ui::result(json!({ "event": "created", "dir": dir, "name": name, "package": package }),
        format!("Created {name} in {}.\n\n  cd {}\n  kiln run              on the attached device\n  kiln run -d desktop   in a window\n  kiln test", dir.display(), given.display()));
    Ok(())
}
