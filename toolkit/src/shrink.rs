//! Leaving out of a release app the Java that its native library never asks for. The linker has
//! already dropped what the app doesn't use from the library, and with it the names that the
//! dropped code looked Java classes and methods up by; R8 drops the Java that no name is left of.
use std::collections::HashSet;
use std::path::{Path, PathBuf};
use std::process::Command;

use anyhow::{Context, Result, bail};

use crate::cache::{Inputs, files_with, fresh};
use crate::env::{self, Android};
use crate::{java, ui};

/// The components kiln declares for a part of it, each with the class that part's native code uses.
const COMPONENTS: [(&str, &str); 7] = [
    ("KilnWidgetTrampoline", "KilnWidgetReceiver"),
    ("KilnJobService", "KilnWork"),
    ("KilnLongWork", "KilnLongWork"),
    ("KilnMediaService", "KilnMedia"),
    ("KilnAlarmReceiver", "KilnAlarms"),
    ("KilnAlarmRescheduler", "KilnAlarms"),
    ("KilnNotificationReceiver", "KilnNotifications"),
];

/// Those of wanted that some library has as a string of its own or as the end of one: the linker
/// stores a string that ends another one inside it.
fn found(wanted: &HashSet<Vec<u8>>, libraries: &[PathBuf]) -> Result<HashSet<Vec<u8>>> {
    let longest = wanted.iter().map(Vec::len).max().unwrap_or(0);
    let mut found = HashSet::new();
    for library in libraries {
        let bytes = std::fs::read(library).with_context(|| format!("no library {}", library.display()))?;
        for end in bytes.iter().enumerate().filter(|(_, b)| **b == 0).map(|(i, _)| i) {
            for start in (end.saturating_sub(longest)..end).rev() {
                if !(b'!'..=b'~').contains(&bytes[start]) {
                    break;
                }
                if let Some(name) = wanted.get(&bytes[start..end]) {
                    found.insert(name.clone());
                }
            }
        }
    }
    Ok(found)
}

/// kiln's manifest components without those of parts that are in none of the libraries.
pub fn components(xml: &str, libraries: &[PathBuf]) -> Result<String> {
    let path = |class: &str| format!("dev/kiln/{class}").into_bytes();
    let used = found(&COMPONENTS.iter().map(|(_, class)| path(class)).collect(), libraries)?;
    let unused = COMPONENTS.iter().filter(|(_, class)| !used.contains(&path(class)));
    Ok(unused.fold(xml.to_string(), |xml, (component, _)| without(&xml, component)))
}

/// xml without the element of the class dev.kiln.<component>.
fn without(xml: &str, component: &str) -> String {
    let Some(name) = xml.find(&format!("android:name=\"dev.kiln.{component}\"")) else { return xml.into() };
    let start = xml[..name].rfind('<').unwrap();
    let tag = xml[start + 1..].split_whitespace().next().unwrap();
    let mut end = name + xml[name..].find('>').unwrap() + 1;
    if !xml[..end].ends_with("/>") {
        let close = format!("</{tag}>");
        end += xml[end..].find(&close).unwrap() + close.len();
    }
    format!("{}{}", &xml[..start], &xml[end..])
}

/// Every name and string in a class file (its CONSTANT_Utf8 entries).
fn constants(class: &[u8]) -> Option<Vec<&[u8]>> {
    let u16_at = |i: usize| Some(usize::from(u16::from_be_bytes(class.get(i..i + 2)?.try_into().ok()?)));
    let mut names = Vec::new();
    let (mut at, mut entry, count) = (10, 1, u16_at(8)?);
    while entry < count {
        at += match class.get(at)? {
            1 => {
                let length = u16_at(at + 1)?;
                names.push(class.get(at + 3..at + 3 + length)?);
                3 + length
            }
            5 | 6 => {
                entry += 1; // a long or a double takes two entries
                9
            }
            7 | 8 | 16 | 19 | 20 => 3,
            15 => 4,
            _ => 5,
        };
        entry += 1;
    }
    Some(names)
}

/// R8's rules: which classes and members the libraries look up by name.
fn rules(classes: &Path, libraries: &[PathBuf]) -> Result<String> {
    let identifier = |n: &[u8]| !n.is_empty() && !n[0].is_ascii_digit() && n.iter().all(|c| c.is_ascii_alphanumeric() || matches!(c, b'_' | b'$'));
    let mut parsed = Vec::new();
    let mut wanted = HashSet::new();
    for file in files_with(classes, "class") {
        let path = file.strip_prefix(classes)?.with_extension("").to_string_lossy().into_owned();
        let bytes = std::fs::read(&file)?;
        let names: Vec<Vec<u8>> = constants(&bytes).with_context(|| format!("{} is not a class file", file.display()))?
            .into_iter().filter(|n| identifier(n)).map(<[u8]>::to_vec).collect();
        wanted.insert(path.clone().into_bytes());
        wanted.extend(names.iter().cloned());
        parsed.push((path, names));
    }
    let used = found(&wanted, libraries)?;
    // Stack traces stay readable. The androidx interfaces are the app's, when it has them.
    let mut rules = String::from("-dontobfuscate\n-keepattributes SourceFile,LineNumberTable\n-dontwarn androidx.**\n\
        -if class dev.kiln.KilnInteropViews\n-keep class dev.kiln.KilnInteropViews$TypedHolder { <init>(...); }\n");
    for (path, names) in &parsed {
        let class = path.replace('/', ".");
        if used.contains(path.as_bytes()) {
            rules.push_str(&format!("-keep class {class} {{ <init>(...); }}\n"));
        }
        // Whatever its class is found by: an object that native code was handed has no name there.
        let members: String = names.iter().filter(|n| used.contains(*n)).map(|n| String::from_utf8_lossy(n))
            .map(|n| format!(" *** {n}; *** {n}(...);")).collect();
        if !members.is_empty() {
            rules.push_str(&format!("-keepclassmembers class {class} {{{members} }}\n"));
        }
    }
    Ok(rules)
}

/// The app's classes.dex: what is used of kiln's classes and of the app's own (extra). manifest is
/// the rules aapt2 wrote for the classes the manifest and the layouts name.
pub fn dex(android: &Android, extra: Option<&Path>, manifest: &Path, libraries: &[PathBuf], staging: &Path) -> Result<PathBuf> {
    let classes = java::classes(android)?;
    let out = staging.join("shrunk");
    let dex = out.join("classes.dex");
    let kept = rules(&classes, libraries)?;
    let mut inputs = Inputs::default().text(&kept).path(manifest).path(&classes).path(&android.build_tools.join("source.properties"));
    inputs = extra.into_iter().fold(inputs, Inputs::path);
    inputs.make(&dex, || {
        fresh(&out)?;
        let rules = out.join("rules.txt");
        std::fs::write(&rules, &kept)?;
        // R8 comes with the build tools, in d8's jar.
        let mut r8 = Command::new("java");
        r8.arg("-cp").arg(android.build_tools.join("lib/d8.jar")).args(["com.android.tools.r8.R8", "--release", "--min-api", &env::MIN_SDK.to_string(), "--lib"])
            .arg(&android.android_jar).arg("--pg-conf").arg(&rules).arg("--pg-conf").arg(manifest).arg("--output").arg(&out).args(files_with(&classes, "class"));
        if let Some(extra) = extra {
            r8.args(files_with(extra, "class"));
        }
        ui::output(&mut r8).map(drop)
    })?;
    Ok(dex)
}

/// The Java side of what every app has.
const CORE: [&str; 13] = ["KilnContent", "KilnDevice", "KilnDialog", "KilnInteropViews", "KilnLocales", "KilnNative", "KilnNightMode", "KilnPopup",
    "KilnProcessLifecycle", "KilnResources", "bridge/Completion", "bridge/CppException", "bridge/KilnBridge"];

/// Fails when the library of an app that uses none of kiln's optional parts looks up a Java class
/// of one: something every app runs has started to refer to it.
pub fn check_core(library: &Path) -> Result<()> {
    let java = env::root().join("platform/android/java");
    let classes: HashSet<Vec<u8>> = files_with(&java, "java").iter()
        .map(|f| Ok(f.strip_prefix(&java)?.with_extension("").to_string_lossy().into_owned().into_bytes())).collect::<Result<_>>()?;
    let mut extra: Vec<_> = found(&classes, &[library.to_path_buf()])?.into_iter().map(|c| String::from_utf8_lossy(&c).trim_start_matches("dev/kiln/").to_string())
        .filter(|c| !CORE.contains(&c.as_str())).collect();
    extra.sort();
    if !extra.is_empty() {
        bail!("every app now contains {}, used or not: install it with KILN_PLATFORM_PART (core/src/kiln/PlatformPart.h), not at startup", extra.join(", "));
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_part_the_library_lacks_has_no_component() {
        let library = std::env::temp_dir().join(format!("kiln-shrink-{}.so", std::process::id()));
        std::fs::write(&library, b"\x7fELF\0dev/kiln/KilnAlarms\0xdev/kiln/KilnWork\0dev/kiln/KilnMediaDrmSession\0").unwrap();
        let xml = components(crate::template::COMPONENTS, &[library.clone()]).unwrap();
        std::fs::remove_file(library).unwrap();
        for (component, there) in [("KilnAlarmReceiver", true), ("KilnAlarmRescheduler", true), ("KilnJobService", true), ("KilnFileProvider", true),
            ("KilnMediaService", false), ("KilnLongWork", false), ("KilnNotificationReceiver", false), ("KilnWidgetTrampoline", false)] {
            assert_eq!(xml.contains(component), there, "{component}");
        }
        for tag in ["activity", "service", "receiver", "provider"] {
            let elements = xml.matches(&format!("<{tag} ")).count();
            assert!(elements >= xml.matches(&format!("</{tag}>")).count(), "{tag}");
        }
        assert_eq!(xml.matches("</receiver>").count(), 1);
    }

    #[test]
    fn names_are_whole_or_end_a_string() {
        let library = std::env::temp_dir().join(format!("kiln-names-{}.so", std::process::id()));
        std::fs::write(&library, b"\0update\0requestFocus\0streams").unwrap();
        let wanted = ["update", "Focus", "request", "streams"].map(|n| n.as_bytes().to_vec()).into();
        let mut names: Vec<_> = found(&wanted, &[library.clone()]).unwrap().into_iter().map(|n| String::from_utf8(n).unwrap()).collect();
        std::fs::remove_file(library).unwrap();
        names.sort();
        assert_eq!(names, ["Focus", "update"]);
    }
}
