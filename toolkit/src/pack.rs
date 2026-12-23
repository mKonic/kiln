//! Packing an app's native library into an APK, or an Android App Bundle for Play, without Gradle.
use std::io::Write;
use std::path::{Path, PathBuf};
use std::process::Command;

use anyhow::{Context, Result, bail};
use zip::write::SimpleFileOptions;
use zip::{CompressionMethod, ZipArchive, ZipWriter};

use crate::cache::{Inputs, copy, fresh};
use crate::cmake::Abi;
use crate::env::{self, Android};
use crate::project::{Icon, Project};
use crate::template::{self, fill, xml};
use crate::{java, shrink, ui};

/// What an APK is signed with: the app's key, or kiln's debug key.
#[derive(clap::Args, Clone, Default, Debug)]
pub struct Signing {
    /// Sign with your key (passwords from KILN_KEYSTORE_PASSWORD and KILN_KEY_PASSWORD)
    #[arg(long, value_name = "FILE", requires = "key_alias")]
    pub keystore: Option<PathBuf>,
    #[arg(long, value_name = "NAME", requires = "keystore")]
    pub key_alias: Option<String>,
}

struct Key {
    store: PathBuf,
    alias: String,
    /// The environment variables with the passwords, when they are not the debug key's.
    passwords: Option<(&'static str, &'static str)>,
}

pub fn debug_keystore() -> Result<PathBuf> {
    let store = env::root().join("build/kiln-debug.keystore");
    if !store.exists() {
        std::fs::create_dir_all(store.parent().unwrap())?;
        ui::output(Command::new("keytool").args(["-genkeypair", "-keystore"]).arg(&store)
            .args(["-alias", "kiln", "-keyalg", "RSA", "-keysize", "2048", "-validity", "10000", "-storepass", "android", "-keypass", "android", "-dname", "CN=kiln debug"]))?;
    }
    Ok(store)
}

impl Signing {
    fn key(&self) -> Result<Key> {
        let (Some(store), Some(alias)) = (&self.keystore, &self.key_alias) else {
            return Ok(Key { store: debug_keystore()?, alias: "kiln".into(), passwords: None });
        };
        let set = |name| std::env::var_os(name).is_some_and(|v| !v.is_empty());
        if !store.exists() {
            bail!("no keystore {}", store.display());
        }
        if !set("KILN_KEYSTORE_PASSWORD") {
            bail!("set KILN_KEYSTORE_PASSWORD to the password of {}", store.display());
        }
        let key = if set("KILN_KEY_PASSWORD") { "KILN_KEY_PASSWORD" } else { "KILN_KEYSTORE_PASSWORD" };
        Ok(Key { store: store.clone(), alias: alias.clone(), passwords: Some(("KILN_KEYSTORE_PASSWORD", key)) })
    }
}

pub struct Package<'a> {
    pub project: &'a Project,
    pub libraries: Vec<(Abi, PathBuf)>,
    /// Debuggable, and answering the kiln program and Volition.
    pub debug: bool,
    pub signing: Signing,
}

/// The language a values folder is for: values-de -> de, values-pt-rBR -> pt-BR, values-b+sr+Latn
/// -> sr-Latn; none for values and values-night.
fn locale_of(folder: &str) -> Option<String> {
    let qualifiers = folder.strip_prefix("values-")?;
    if let Some(tag) = qualifiers.strip_prefix("b+") {
        return Some(tag.split('+').take(3).collect::<Vec<_>>().join("-"));
    }
    let mut parts = qualifiers.split('-');
    let language = parts.next().filter(|l| (2..=3).contains(&l.len()) && l.chars().all(|c| c.is_ascii_lowercase()))?;
    if language == "car" {
        return None; // the car dock mode, not a language
    }
    match parts.next().and_then(|r| r.strip_prefix('r')) {
        Some(region) if (region.len() == 2 && region.chars().all(|c| c.is_ascii_uppercase())) || (region.len() == 3 && region.chars().all(|c| c.is_ascii_digit())) => {
            Some(format!("{language}-{region}"))
        }
        _ => Some(language.into()),
    }
}

/// The Android tools, the linked resources, and the code with its names in the APK.
type Prepared = (Android, PathBuf, Vec<(String, PathBuf)>);

impl Package<'_> {
    fn staging(&self) -> PathBuf {
        env::root().join("build/pack").join(&self.project.app.package).join(if self.debug { "debug" } else { "release" })
    }

    /// The files kiln.toml names.
    fn named_files(&self) -> Result<Vec<PathBuf>> {
        let p = self.project;
        let mut names: Vec<&str> = Vec::new();
        match &p.app.icon {
            Some(Icon::File(f)) => names.push(f),
            Some(Icon::Layers(l)) => {
                names.push(&l.foreground);
                if !l.background.starts_with('#') {
                    names.push(&l.background);
                }
                names.extend(l.monochrome.as_deref());
            }
            None => {}
        }
        names.extend([&p.splash.icon, &p.android.manifest, &p.android.application, &p.android.activity].into_iter().flatten().map(String::as_str));
        names.into_iter().map(|n| p.file(n)).collect()
    }

    /// Writes staging/res: kiln's resources, the app's, its icon, theme and languages. Returns the
    /// attributes <application> gets for them (icon, languages).
    fn write_resources(&self, res: &Path) -> Result<(String, String)> {
        let p = self.project;
        fresh(res)?;
        copy(&env::root().join("platform/android/res"), res)?;
        if let Some(own) = p.folder("res") {
            copy(&own, res)?;
        }
        let put = |name: &str, to: &str| -> Result<()> {
            let to = res.join(to);
            std::fs::create_dir_all(to.parent().unwrap())?;
            std::fs::copy(p.file(name)?, to)?;
            Ok(())
        };
        let write = |to: &str, text: String| -> Result<()> {
            let to = res.join(to);
            std::fs::create_dir_all(to.parent().unwrap())?;
            Ok(std::fs::write(to, text)?)
        };
        match &p.app.icon {
            Some(Icon::File(file)) => put(file, "mipmap-xxxhdpi/ic_launcher.png")?,
            Some(Icon::Layers(layers)) => {
                put(&layers.foreground, "mipmap-xxxhdpi/ic_launcher_foreground.png")?;
                let background = if layers.background.starts_with('#') {
                    write("values/kiln_launcher.xml", format!("<resources><color name=\"kiln_launcher_background\">{}</color></resources>\n", xml(&layers.background)))?;
                    "@color/kiln_launcher_background"
                } else {
                    put(&layers.background, "mipmap-xxxhdpi/ic_launcher_background.png")?;
                    "@mipmap/ic_launcher_background"
                };
                let mut monochrome = "";
                if let Some(file) = &layers.monochrome {
                    put(file, "mipmap-xxxhdpi/ic_launcher_monochrome.png")?;
                    monochrome = "    <monochrome android:drawable=\"@mipmap/ic_launcher_monochrome\" />\n";
                }
                write("mipmap-anydpi/ic_launcher.xml", format!("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<adaptive-icon xmlns:android=\"http://schemas.android.com/apk/res/android\">\n    <background android:drawable=\"{background}\" />\n    <foreground android:drawable=\"@mipmap/ic_launcher_foreground\" />\n{monochrome}</adaptive-icon>\n"))?;
            }
            None => {}
        }
        let mut icon = String::new();
        let mut languages = Vec::new();
        for folder in std::fs::read_dir(res)?.flatten() {
            let name = folder.file_name().to_string_lossy().into_owned();
            if name.starts_with("mipmap") && std::fs::read_dir(folder.path())?.flatten().any(|f| f.path().file_stem().is_some_and(|s| s == "ic_launcher")) {
                icon = "android:icon=\"@mipmap/ic_launcher\"".into();
            }
            languages.extend(locale_of(&name).filter(|l| *l != p.app.default_locale));
        }
        // The languages the app has strings in, for ui::SetApplicationLocales and the system's
        // per-app language settings.
        let mut locales = String::new();
        if !languages.is_empty() {
            languages.sort();
            languages.dedup();
            let list: String = std::iter::once(&p.app.default_locale).chain(&languages).map(|l| format!("    <locale android:name=\"{l}\" />\n")).collect();
            write("xml/kiln_locales_config.xml", format!("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<locale-config xmlns:android=\"http://schemas.android.com/apk/res/android\">\n{list}</locale-config>\n"))?;
            locales = "android:localeConfig=\"@xml/kiln_locales_config\"".into();
        }
        // The activity's theme, with the splash screen's attributes when the app sets them.
        let mut items = String::new();
        let mut item = |name: &str, value: &str| items.push_str(&format!("        <item name=\"android:windowSplashScreen{name}\">{}</item>\n", xml(value)));
        if let Some(color) = &p.splash.background {
            item("Background", color);
        }
        if let Some(file) = &p.splash.icon {
            put(file, "drawable-xxxhdpi/kiln_splash_icon.png")?;
            item("AnimatedIcon", "@drawable/kiln_splash_icon");
        }
        if let Some(color) = &p.splash.icon_background {
            item("IconBackgroundColor", color);
        }
        write("values/kiln_theme.xml", format!("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<resources>\n    <style name=\"KilnTheme\" parent=\"@android:style/Theme.DeviceDefault.NoActionBar\">\n{items}    </style>\n</resources>\n"))?;
        Ok((icon, locales))
    }

    fn manifest(&self, icon: &str, locales: &str, components: &str, widgets: &str) -> Result<String> {
        let p = self.project;
        let read = |name: &Option<String>| -> Result<String> {
            name.as_ref().map(|n| Ok(std::fs::read_to_string(p.file(n)?)?)).unwrap_or(Ok(String::new()))
        };
        let permissions: String = p.app.permissions.iter().map(|n| format!("    <uses-permission android:name=\"{}\" />\n", xml(n))).collect();
        let debug = if self.debug {
            format!("        <provider android:name=\"dev.kiln.KilnVolition\" android:authorities=\"{}.volition\" android:exported=\"true\" />\n", p.app.package)
        } else {
            String::new()
        };
        Ok(fill(include_str!("../templates/manifest.xml"), &[
            ("package", &p.app.package),
            ("name", &p.app.name),
            ("label", &xml(&p.app.label)),
            ("build", &p.app.build.to_string()),
            ("version", &xml(&p.app.version)),
            ("permissions", &permissions),
            ("manifest", &read(&p.android.manifest)?),
            ("queries", template::QUERIES),
            ("icon", icon),
            ("locales", locales),
            ("debuggable", if self.debug { "android:debuggable=\"true\"" } else { "" }),
            ("application_attributes", &p.android.application_attributes),
            ("activity_attributes", &p.android.activity_attributes),
            ("activity", &read(&p.android.activity)?),
            ("components", &fill(components, &[("package", &p.app.package)])),
            ("debug", &debug),
            ("widgets", widgets),
            ("application", &read(&p.android.application)?),
        ]))
    }

    /// The manifest, resources and assets as aapt2 links them: an APK without code.
    fn link_resources(&self, android: &Android, proto: bool, components: &str, widgets: &str) -> Result<PathBuf> {
        let p = self.project;
        let staging = self.staging();
        let out = staging.join(if proto { "resources.pb.apk" } else { "resources.apk" });
        let mut inputs = Inputs::default().text(widgets).text(components).path(&p.dir.join("kiln.toml")).paths(&self.named_files()?)
            .path(&env::root().join("platform/android/res")).path(&android.android_jar).path(&android.tool("aapt2")).text(include_str!("../templates/manifest.xml"));
        for folder in ["res", "assets"] {
            inputs = inputs.path(&p.dir.join(folder));
        }
        inputs.make(&out, || {
            let (icon, locales) = self.write_resources(&staging.join("res"))?;
            std::fs::write(staging.join("AndroidManifest.xml"), self.manifest(&icon, &locales, components, widgets)?)?;
            ui::output(Command::new(android.tool("aapt2")).args(["compile", "--dir"]).arg(staging.join("res")).arg("-o").arg(staging.join("res.zip")))?;
            let mut link = Command::new(android.tool("aapt2"));
            link.arg("link");
            if proto {
                link.arg("--proto-format");
            }
            link.arg("--proguard").arg(out.with_extension("rules")).arg("-o").arg(&out).arg("-I").arg(&android.android_jar).arg("--manifest").arg(staging.join("AndroidManifest.xml"));
            if let Some(assets) = p.folder("assets") {
                link.arg("-A").arg(assets);
            }
            link.arg(staging.join("res.zip")).args(["--min-sdk-version", &env::MIN_SDK.to_string(), "--target-sdk-version", &env::TARGET_SDK.to_string()]);
            ui::output(&mut link).map(drop)
        })?;
        Ok(out)
    }

    /// The libraries, stripped, each with its name in the APK.
    fn libraries(&self) -> Result<Vec<(String, PathBuf)>> {
        let mut code = Vec::new();
        for (abi, library) in &self.libraries {
            if !library.exists() {
                bail!("no library {}", library.display());
            }
            let name = format!("lib/{}/lib{}.so", abi.name(), self.project.app.name);
            let stripped = self.staging().join(&name);
            Inputs::default().path(library).make(&stripped, || {
                crate::build::strip(library, &stripped)
            })?;
            code.push((name, stripped));
            for with in crate::build::companions(*abi, library) {
                let name = format!("lib/{}/{}", abi.name(), with.file_name().unwrap().to_string_lossy());
                let stripped = self.staging().join(&name);
                Inputs::default().path(&with).make(&stripped, || crate::build::strip(&with, &stripped))?;
                code.push((name, stripped));
            }
        }
        Ok(code)
    }

    fn prepare(&self, proto: bool) -> Result<Prepared> {
        let android = Android::find()?;
        let staging = self.staging();
        std::fs::create_dir_all(&staging)?;
        let mut code = self.libraries()?;
        let widgets = java::widgets(&android, &self.project.app.widgets, &staging)?;
        let xml = widgets.as_ref().map(|w| w.xml.as_str()).unwrap_or_default();
        if self.debug {
            // All of kiln: hot reload may add a use of any part.
            let resources = self.link_resources(&android, proto, template::COMPONENTS, xml)?;
            code.push(("classes.dex".into(), java::dex(&android)?));
            code.extend(widgets.map(|w| ("classes2.dex".into(), w.dex)));
            return Ok((android, resources, code));
        }
        let libraries: Vec<PathBuf> = code.iter().map(|(_, file)| file.clone()).collect();
        let resources = self.link_resources(&android, proto, &shrink::components(template::COMPONENTS, &libraries)?, xml)?;
        let dex = shrink::dex(&android, widgets.as_ref().map(|w| w.classes.as_path()), &resources.with_extension("rules"), &libraries, &staging)?;
        code.push(("classes.dex".into(), dex));
        Ok((android, resources, code))
    }

    /// Writes a signed APK to out.
    pub fn apk(&self, out: &Path) -> Result<()> {
        let key = self.signing.key()?;
        let (android, resources, code) = self.prepare(false)?;
        let inputs = Inputs::default().path(&resources).paths(code.iter().map(|(_, f)| f)).path(&key.store).text(&key.alias);
        std::fs::create_dir_all(out.parent().unwrap_or(Path::new(".")))?;
        inputs.make_noting(out, &self.staging().join("apk.key"), || {
            let unsigned = self.staging().join("unsigned.apk");
            let aligned = self.staging().join("aligned.apk");
            std::fs::copy(&resources, &unsigned)?;
            let mut apk = ZipWriter::new_append(std::fs::OpenOptions::new().read(true).write(true).open(&unsigned)?)?;
            for (name, file) in &code {
                // Libraries stay uncompressed, so they load in place (extractNativeLibs=false).
                let method = if name.ends_with(".so") || self.debug { CompressionMethod::Stored } else { CompressionMethod::Deflated };
                apk.start_file(name, SimpleFileOptions::default().compression_method(method))?;
                apk.write_all(&std::fs::read(file)?)?;
            }
            apk.finish()?;
            ui::output(Command::new(android.tool("zipalign")).args(["-f", "-P", "16", "4"]).arg(&unsigned).arg(&aligned))?;
            let (store, pass) = key.passwords.map(|(s, k)| (format!("env:{s}"), format!("env:{k}"))).unwrap_or(("pass:android".into(), "pass:android".into()));
            ui::output(Command::new(android.tool("apksigner")).args(["sign", "--v4-signing-enabled", "false"]).arg("--ks").arg(&key.store)
                .args(["--ks-key-alias", &key.alias, "--ks-pass", &store, "--key-pass", &pass, "--out"]).arg(out).arg(&aligned)).map(drop)
        })?;
        Ok(())
    }

    /// Writes a signed Android App Bundle to out.
    pub fn bundle(&self, out: &Path) -> Result<()> {
        let key = self.signing.key()?;
        let bundletool = bundletool()?;
        let (_, resources, code) = self.prepare(true)?;
        let staging = self.staging();
        // The base module: manifest/, dex/, lib/, res/, assets/ and resources.pb (bundletool's layout).
        let base = staging.join("base.zip");
        let mut from = ZipArchive::new(std::fs::File::open(&resources)?)?;
        let mut to = ZipWriter::new(std::fs::File::create(&base)?);
        for i in 0..from.len() {
            let entry = from.by_index_raw(i)?;
            let name = match &*entry.name()? {
                "AndroidManifest.xml" => "manifest/AndroidManifest.xml".into(),
                n if n == "resources.pb" || n.starts_with("res/") || n.starts_with("assets/") => n.to_string(),
                n => format!("root/{n}"),
            };
            to.raw_copy_file_rename(entry, name)?;
        }
        for (name, file) in &code {
            let name = if name.ends_with(".dex") { format!("dex/{name}") } else { name.clone() };
            to.start_file(name, SimpleFileOptions::default().compression_method(CompressionMethod::Deflated))?;
            to.write_all(&std::fs::read(file)?)?;
        }
        to.finish()?;
        // Libraries stay uncompressed and 16 KB aligned in the APKs Play makes from it.
        let config = staging.join("BundleConfig.json");
        std::fs::write(&config, "{ \"optimizations\": { \"uncompressNativeLibraries\": { \"enabled\": true, \"alignment\": \"PAGE_ALIGNMENT_16K\" } } }\n")?;
        let unsigned = staging.join("unsigned.aab");
        let _ = std::fs::remove_file(&unsigned);
        ui::output(Command::new("java").arg("-jar").arg(bundletool).arg("build-bundle").arg(format!("--modules={}", base.display()))
            .arg(format!("--config={}", config.display())).arg(format!("--output={}", unsigned.display())))?;
        std::fs::create_dir_all(out.parent().unwrap_or(Path::new(".")))?;
        let mut sign = Command::new("jarsigner");
        sign.arg("-keystore").arg(&key.store);
        match key.passwords {
            Some((store, pass)) => sign.args(["-storepass:env", store, "-keypass:env", pass]),
            None => sign.args(["-storepass", "android", "-keypass", "android"]),
        };
        ui::output(sign.args(["-sigalg", "SHA256withRSA", "-digestalg", "SHA-256", "-signedjar"]).arg(out).arg(&unsigned).arg(&key.alias)).map(drop)
    }
}

/// bundletool: $KILN_BUNDLETOOL, or downloaded once to ~/.cache/kiln and checked.
fn bundletool() -> Result<PathBuf> {
    const VERSION: &str = "1.18.3";
    const SHA256: &str = "a099cfa1543f55593bc2ed16a70a7c67fe54b1747bb7301f37fdfd6d91028e29";
    if let Some(own) = std::env::var_os("KILN_BUNDLETOOL") {
        return Ok(own.into());
    }
    let name = format!("bundletool-all-{VERSION}.jar");
    let jar = env::home().join(".cache/kiln").join(&name);
    if !jar.exists() {
        ui::status(format!("Downloading bundletool {VERSION}"));
        std::fs::create_dir_all(jar.parent().unwrap())?;
        let part = jar.with_extension("part");
        ui::output(Command::new("curl").args(["-fsSL", "-o"]).arg(&part).arg(format!("https://github.com/google/bundletool/releases/download/{VERSION}/{name}")))?;
        let sum = ui::output(Command::new("sha256sum").arg(&part))?;
        if !sum.starts_with(SHA256) {
            std::fs::remove_file(&part)?;
            bail!("the downloaded bundletool is not the one expected (its checksum differs)");
        }
        std::fs::rename(part, &jar).context("could not keep bundletool")?;
    }
    Ok(jar)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn languages_of_folders() {
        let of = |f| locale_of(f);
        assert_eq!(of("values-de").as_deref(), Some("de"));
        assert_eq!(of("values-pt-rBR").as_deref(), Some("pt-BR"));
        assert_eq!(of("values-es-r419").as_deref(), Some("es-419"));
        assert_eq!(of("values-b+sr+Latn").as_deref(), Some("sr-Latn"));
        assert_eq!(of("values-de-land").as_deref(), Some("de"));
        for none in ["values", "values-night", "values-v31", "values-sw600dp", "values-car", "mipmap-anydpi"] {
            assert_eq!(of(none), None, "{none}");
        }
    }
}
