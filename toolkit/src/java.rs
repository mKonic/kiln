//! kiln's Java host: compiled once and shared by every app.
use std::path::{Path, PathBuf};
use std::process::Command;

use anyhow::Result;

use crate::cache::{Inputs, files_with, fresh};
use crate::env::{self, Android};
use crate::ui;

pub fn javac(classpath: &str, out: &Path, sources: &[PathBuf]) -> Result<()> {
    ui::output(Command::new("javac").args(["--release", "17", "-nowarn", "-classpath", classpath, "-d"]).arg(out).args(sources)).map(drop)
}

pub fn d8(android: &Android, classpath: Option<&Path>, out: &Path, classes: &[PathBuf]) -> Result<()> {
    let mut command = Command::new(android.tool("d8"));
    command.args(["--min-api", &env::MIN_SDK.to_string(), "--lib"]).arg(&android.android_jar);
    if let Some(path) = classpath {
        command.arg("--classpath").arg(path);
    }
    ui::output(command.arg("--output").arg(out).args(classes)).map(drop)
}

/// The folder of kiln's compiled classes.
pub fn classes(android: &Android) -> Result<PathBuf> {
    let source = env::root().join("platform/android");
    let out = env::root().join("build/java");
    let classes = out.join("classes");
    let done = out.join("classes.done");
    Inputs::default().path(&source.join("java")).path(&source.join("java-stubs")).path(&android.android_jar).make(&done, || {
        ui::status("Compiling kiln's Java host");
        // androidx interfaces kiln implements when the app has them: compiled against, not packaged.
        let stubs = out.join("stubs");
        fresh(&stubs)?;
        fresh(&classes)?;
        let jar = android.android_jar.display().to_string();
        javac(&jar, &stubs, &files_with(&source.join("java-stubs"), "java"))?;
        javac(&format!("{jar}:{}", stubs.display()), &classes, &files_with(&source.join("java"), "java"))?;
        Ok(std::fs::write(&done, "")?)
    })?;
    Ok(classes)
}

/// kiln's classes.dex.
pub fn dex(android: &Android) -> Result<PathBuf> {
    let classes = classes(android)?;
    let out = env::root().join("build/java/dex");
    let dex = out.join("classes.dex");
    Inputs::default().path(&classes).path(&android.build_tools.join("source.properties")).make(&dex, || {
        fresh(&out)?;
        d8(android, None, &out, &files_with(&classes, "class"))
    })?;
    Ok(dex)
}

pub struct Widgets {
    pub classes: PathBuf,
    pub dex: PathBuf,
    pub xml: String,
}

/// A receiver class for each kiln::glance widget, as the manifest needs one per provider: a
/// second dex file.
pub fn widgets(android: &Android, names: &[String], staging: &Path) -> Result<Option<Widgets>> {
    if names.is_empty() {
        return Ok(None);
    }
    let classes = classes(android)?;
    let mut xml = String::new();
    for name in names {
        xml.push_str(&format!(
            "        <receiver android:name=\"dev.kiln.widgets.{}\" android:exported=\"false\">
            <intent-filter><action android:name=\"android.appwidget.action.APPWIDGET_UPDATE\" /><action android:name=\"android.intent.action.LOCALE_CHANGED\" /><action android:name=\"android.intent.action.MY_PACKAGE_REPLACED\" /></intent-filter>
            <meta-data android:name=\"android.appwidget.provider\" android:resource=\"@xml/{name}_widget\" />
            <meta-data android:name=\"dev.kiln.widget\" android:value=\"{name}\" />
        </receiver>\n", class_name(name)));
    }
    let dir = staging.join("widgets");
    let dex = dir.join("dex/classes.dex");
    Inputs::default().text(names).path(&env::root().join("build/java/classes.done.key")).make(&dex, || {
        fresh(&dir)?;
        let mut sources = Vec::new();
        for name in names {
            let class = class_name(name);
            let file = dir.join(format!("{class}.java"));
            std::fs::write(&file, format!("package dev.kiln.widgets;\n\n/** The {name} widget's receiver (kiln). */\npublic final class {class} extends dev.kiln.KilnWidgetReceiver {{}}\n"))?;
            sources.push(file);
        }
        let out = dir.join("classes");
        std::fs::create_dir_all(&out)?;
        std::fs::create_dir_all(dir.join("dex"))?;
        javac(&format!("{}:{}", android.android_jar.display(), classes.display()), &out, &sources)?;
        d8(android, Some(&classes), &dir.join("dex"), &files_with(&out, "class"))
    })?;
    Ok(Some(Widgets { classes: dir.join("classes"), dex, xml }))
}

fn class_name(widget: &str) -> String {
    format!("W_{}", widget.replace(|c: char| !c.is_ascii_alphanumeric(), "_"))
}
