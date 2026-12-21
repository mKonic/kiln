//! kiln vscode: packs the extension (toolkit/vscode) and installs it in the editor.
use std::io::Write;
use std::path::PathBuf;
use std::process::Command;

use anyhow::{Context, Result, bail};
use serde_json::json;

use crate::{env, ui};

const EDITORS: [&str; 4] = ["code", "codium", "cursor", "code-insiders"];
const FILES: [&str; 4] = ["package.json", "extension.js", "session.js", "README.md"];

/// The extension as the file editors install: a zip with the extension in a folder and what the
/// editor's own package format asks for beside it.
fn pack() -> Result<PathBuf> {
    let source = env::root().join("toolkit/vscode");
    let about: serde_json::Value = serde_json::from_str(&std::fs::read_to_string(source.join("package.json"))?)?;
    let text = |name: &str| about[name].as_str().with_context(|| format!("package.json has no {name}"));
    let engine = about["engines"]["vscode"].as_str().context("package.json has no engine")?;
    let manifest = format!(r#"<?xml version="1.0" encoding="utf-8"?>
<PackageManifest Version="2.0.0" xmlns="http://schemas.microsoft.com/developer/vsx-schema/2011">
  <Metadata>
    <Identity Language="en-US" Id="{}" Version="{}" Publisher="{}" />
    <DisplayName>{}</DisplayName>
    <Description xml:space="preserve">{}</Description>
    <Properties><Property Id="Microsoft.VisualStudio.Code.Engine" Value="{engine}" /></Properties>
  </Metadata>
  <Installation><InstallationTarget Id="Microsoft.VisualStudio.Code" /></Installation>
  <Dependencies />
  <Assets>
    <Asset Type="Microsoft.VisualStudio.Code.Manifest" Path="extension/package.json" Addressable="true" />
    <Asset Type="Microsoft.VisualStudio.Services.Content.Details" Path="extension/README.md" Addressable="true" />
  </Assets>
</PackageManifest>
"#, text("name")?, text("version")?, text("publisher")?, text("displayName")?, text("description")?);
    let types = r#"<?xml version="1.0" encoding="utf-8"?>
<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension=".json" ContentType="application/json" /><Default Extension=".js" ContentType="application/javascript" /><Default Extension=".md" ContentType="text/markdown" /><Default Extension=".vsixmanifest" ContentType="text/xml" /></Types>
"#;
    let file = env::root().join("build/kiln.vsix");
    std::fs::create_dir_all(env::root().join("build"))?;
    let mut zip = zip::ZipWriter::new(std::fs::File::create(&file)?);
    let options = zip::write::SimpleFileOptions::default();
    let mut add = |name: &str, data: &[u8]| -> Result<()> {
        zip.start_file(name, options)?;
        Ok(zip.write_all(data)?)
    };
    add("extension.vsixmanifest", manifest.as_bytes())?;
    add("[Content_Types].xml", types.as_bytes())?;
    for name in FILES {
        add(&format!("extension/{name}"), &std::fs::read(source.join(name))?)?;
    }
    zip.finish()?;
    Ok(file)
}

pub fn install(editor: Option<&str>) -> Result<()> {
    let editor = match editor {
        Some(editor) => editor,
        None => *EDITORS.iter().find(|e| env::on_path(e)).context("no VS Code found: name its command (kiln vscode <command>)")?,
    };
    let file = pack()?;
    let said = ui::output(Command::new(editor).arg("--install-extension").arg(&file).arg("--force"))?;
    if !said.contains("successfully installed") {
        bail!("{editor} did not install {}:\n{}", file.display(), said.trim_end());
    }
    ui::result(json!({ "event": "installed", "editor": editor, "file": file }), format!("Installed in {editor}. Reload its windows that are open."));
    Ok(())
}
