//! The devices an app runs on: what adb sees, and this computer's desktop.
use std::process::Command;

use anyhow::{Result, bail};
use serde_json::json;

use crate::cmake::Abi;
use crate::{env, ui};

pub const DESKTOP: &str = "desktop";

#[derive(Clone, Debug, PartialEq)]
pub struct Device {
    pub serial: String,
}

/// Quotes a word for the device's shell.
pub fn quote(word: &str) -> String {
    format!("'{}'", word.replace('\'', "'\\''"))
}

impl Device {
    pub fn adb(&self) -> Command {
        let mut command = Command::new(env::adb());
        command.args(["-s", &self.serial]);
        command
    }
    pub fn shell(&self, line: &str) -> Result<String> {
        ui::output(self.adb().args(["shell", line]))
    }
    pub fn property(&self, name: &str) -> String {
        self.shell(&format!("getprop {name}")).unwrap_or_default().trim().into()
    }
    /// Some phones log nothing of apps until told to.
    pub fn say_if_silent(&self) {
        if self.property("log.tag") == "S" {
            crate::ui::status("This device hides what apps log. To see it, until the device restarts: adb shell setprop log.tag V");
        }
    }
    pub fn abi(&self) -> Result<Abi> {
        let name = self.property("ro.product.cpu.abi");
        match Abi::parse(&name) {
            Some(abi) => Ok(abi),
            None => bail!("{} has a {name} processor; kiln needs arm64-v8a or x86_64", self.serial),
        }
    }
    pub fn pid(&self, package: &str) -> Option<u32> {
        self.shell(&format!("pidof {package}")).ok()?.split_whitespace().next()?.parse().ok()
    }
}

#[derive(Clone, Debug, PartialEq)]
pub enum Place {
    Desktop,
    Device(Device),
}

/// adb devices: (serial, state).
fn parse(list: &str) -> Vec<(String, String)> {
    list.lines().skip_while(|l| !l.starts_with("List of devices")).skip(1)
        .filter_map(|l| l.split_once(char::is_whitespace)).map(|(s, rest)| (s.to_string(), rest.trim().to_string()))
        .filter(|(s, _)| !s.is_empty()).collect()
}

fn attached() -> Result<Vec<(String, String)>> {
    Ok(parse(&ui::output(Command::new(env::adb()).arg("devices"))?))
}

/// The device named by -d, else by ANDROID_SERIAL, else the only one attached.
pub fn choose(named: Option<&str>) -> Result<Place> {
    if named == Some(DESKTOP) {
        return Ok(Place::Desktop);
    }
    let named = named.map(str::to_string).or_else(|| std::env::var("ANDROID_SERIAL").ok().filter(|s| !s.is_empty()));
    let all = attached()?;
    let found: Vec<_> = match &named {
        Some(name) => all.iter().filter(|(s, _)| s == name).collect(),
        None => all.iter().collect(),
    };
    match found[..] {
        [(serial, state)] if state == "device" => Ok(Place::Device(Device { serial: serial.clone() })),
        [(serial, state)] => bail!("{serial} is {state}{}", if state == "unauthorized" { ": allow USB debugging on its screen" } else { "" }),
        [] => match named {
            Some(name) => bail!("no device {name} (kiln devices lists them)"),
            None => bail!("no device is attached: connect one with USB debugging on, start an emulator, or use -d desktop"),
        },
        _ => bail!("several devices are attached; choose one with -d:\n{}", found.iter().map(|(s, _)| format!("  {s}")).collect::<Vec<_>>().join("\n")),
    }
}

pub fn choose_device(named: Option<&str>) -> Result<Device> {
    match choose(named)? {
        Place::Device(device) => Ok(device),
        Place::Desktop => bail!("this needs an Android device"),
    }
}

/// kiln devices
pub fn list() -> Result<()> {
    let mut rows = Vec::new();
    for (serial, state) in attached()? {
        let device = Device { serial: serial.clone() };
        let ready = state == "device";
        let get = |name| if ready { device.property(name) } else { String::new() };
        let (model, sdk, abi) = (get("ro.product.model"), get("ro.build.version.sdk"), get("ro.product.cpu.abi"));
        let old = sdk.parse::<u32>().is_ok_and(|s| s < env::MIN_SDK);
        let usable = ready && !old && Abi::parse(&abi).is_some();
        let note = if !ready { state.clone() } else if usable { String::new() } else { "kiln needs Android 12 and a 64-bit processor".into() };
        rows.push(json!({ "id": serial, "name": model, "platform": "android", "api": sdk.parse::<u32>().ok(), "abi": abi, "usable": usable, "note": note }));
    }
    rows.push(json!({ "id": DESKTOP, "name": "This computer", "platform": "linux", "usable": true, "note": "" }));
    if ui::json() {
        ui::event(json!({ "devices": rows }));
        return Ok(());
    }
    let text = |v: &serde_json::Value| v.as_str().unwrap_or_default().to_string();
    let width = rows.iter().map(|r| text(&r["id"]).len()).max().unwrap_or(0);
    for r in &rows {
        let mut facts = vec![text(&r["name"])];
        facts.extend(r["api"].as_u64().map(|a| format!("API {a}")));
        facts.extend([text(&r["abi"]), text(&r["note"])]);
        facts.retain(|f| !f.is_empty());
        println!("{:width$}  {}", text(&r["id"]), facts.join(", "));
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reads_adb_devices() {
        let text = "* daemon started successfully\nList of devices attached\nABC123\tdevice\nemulator-5554\toffline\n\n";
        assert_eq!(parse(text), vec![("ABC123".into(), "device".into()), ("emulator-5554".into(), "offline".into())]);
    }

    #[test]
    fn quotes_for_the_shell() {
        assert_eq!(quote("it's"), "'it'\\''s'");
    }
}
