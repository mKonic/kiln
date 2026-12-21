//! kiln dev probe: reads and drives the app in front through Android's accessibility, the way
//! TalkBack or Switch Access would (adb's own input skips the touch explorer).
use std::io::Write;
use std::path::PathBuf;
use std::process::Command;

use anyhow::{Result, bail};
use zip::ZipWriter;
use zip::write::SimpleFileOptions;

use crate::cache::{Inputs, files_with, fresh};
use crate::device::{Device, quote};
use crate::env::{self, Android};
use crate::{java, pack, ui};

pub const HELP: &str = "Steps, separated by ';':
  dump                        the accessibility tree
  vdump                       the same with actions and traversal order
  shapes, clip, where         reported outlines; the clipboard; the node with accessibility focus
  click:TEXT  longclick:TEXT  focus:TEXT  a11yfocus:TEXT  show:TEXT  action:TEXT=LABEL
  settext:TEXT=VALUE  setprogress:TEXT=NUMBER  scroll:N  scrollback:N
  word:TEXT  char:TEXT  line:TEXT  para:TEXT  chars:TEXT  render:TEXT
  tap:TEXT  press:TEXT=MS  back  swipe:X1,Y1,X2,Y2,MS  swipeon:TEXT=DX,DY,MS   (real touches)
  reach:TEXT                  scroll it into the upper half
  expect:TEXT  reject:TEXT    wait up to 3 s for it to appear or go; a failure ends the run
  shot:NAME  wait:MS
TEXT matches a node's text or description. PROBE_KEEP_SERVICES=1 leaves TalkBack and others on.";

fn build() -> Result<PathBuf> {
    let android = Android::find()?;
    let key = pack::debug_keystore()?;
    let source = env::root().join("tools/probe");
    let dir = env::root().join("build/pack/dev.kiln.probe");
    let apk = dir.join("probe.apk");
    Inputs::default().path(&source).path(&android.android_jar).path(&key).make(&apk, || {
        fresh(&dir)?;
        for folder in ["classes", "dex"] {
            std::fs::create_dir_all(dir.join(folder))?;
        }
        java::javac(&android.android_jar.display().to_string(), &dir.join("classes"), &files_with(&source, "java"))?;
        java::d8(&android, None, &dir.join("dex"), &files_with(&dir.join("classes"), "class"))?;
        std::fs::write(dir.join("AndroidManifest.xml"), "<?xml version=\"1.0\" encoding=\"utf-8\"?>
<manifest xmlns:android=\"http://schemas.android.com/apk/res/android\" package=\"dev.kiln.probe\">
    <application android:hasCode=\"true\" />
    <instrumentation android:name=\"dev.kiln.probe.Probe\" android:targetPackage=\"dev.kiln.probe\" />
</manifest>\n")?;
        let unsigned = dir.join("unsigned.apk");
        ui::output(Command::new(android.tool("aapt2")).args(["link", "-o"]).arg(&unsigned).arg("-I").arg(&android.android_jar).arg("--manifest")
            .arg(dir.join("AndroidManifest.xml")).args(["--min-sdk-version", &env::MIN_SDK.to_string(), "--target-sdk-version", &env::TARGET_SDK.to_string()]))?;
        let mut zip = ZipWriter::new_append(std::fs::OpenOptions::new().read(true).write(true).open(&unsigned)?)?;
        zip.start_file("classes.dex", SimpleFileOptions::default())?;
        zip.write_all(&std::fs::read(dir.join("dex/classes.dex"))?)?;
        zip.finish()?;
        ui::output(Command::new(android.tool("apksigner")).args(["sign", "--v4-signing-enabled", "false", "--ks"]).arg(&key)
            .args(["--ks-key-alias", "kiln", "--ks-pass", "pass:android", "--key-pass", "pass:android", "--out"]).arg(&apk).arg(&unsigned)).map(drop)
    })?;
    Ok(apk)
}

pub fn run(device: &Device, steps: &str, shots: Option<PathBuf>) -> Result<()> {
    let apk = build()?;
    // Installed again only when it is another build than the device has.
    let sum = |text: String| text.split_whitespace().next().unwrap_or_default().to_string();
    let ours = sum(ui::output(Command::new("sha256sum").arg(&apk))?);
    let theirs = device.shell("sha256sum $(pm path dev.kiln.probe | sed s/package://) 2>/dev/null").map(sum).unwrap_or_default();
    if ours != theirs {
        ui::output(device.adb().args(["install", "-r"]).arg(&apk))?;
    }
    let files = "/sdcard/Android/data/dev.kiln.probe/files";
    let _ = device.shell(&format!("rm -f {files}/*.png"));
    let keep = if std::env::var_os("PROBE_KEEP_SERVICES").is_some() { "-e keep 1 " } else { "" };
    let result = device.shell(&format!("am instrument -w {keep}-e cmd {} dev.kiln.probe/.Probe", quote(steps)))?;
    println!("{}", result.trim_end());
    if device.shell(&format!("ls {files}")).is_ok_and(|l| l.contains(".png")) {
        let shots = shots.unwrap_or_else(|| env::root().join("build/shots"));
        std::fs::create_dir_all(&shots)?;
        ui::output(device.adb().args(["pull", "-q", &format!("{files}/.")]).arg(shots))?;
    }
    if result.lines().any(|l| l.starts_with("FAILED ")) {
        bail!("a step failed");
    }
    Ok(())
}
