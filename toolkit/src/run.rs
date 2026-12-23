//! kiln run, test and logs.
use std::io::{BufRead, BufReader};
use std::path::Path;
use std::process::{Command, Stdio};
use std::time::{Duration, Instant};

use anyhow::{Result, bail};
use serde_json::json;

use crate::build::{self, Options};
use crate::cmake::{Target, Tree};
use crate::device::{self, Device, Place, quote};
use crate::env::Android;
use crate::live::Live;
use crate::project::Project;
use crate::ui;

#[derive(clap::Args)]
pub struct Run {
    /// An app's folder, or one of kiln's samples [default: the app this folder is in]
    app: Option<String>,
    /// Where to run it: a device from kiln devices, or desktop [default: the attached device]
    #[arg(short, long, value_name = "ID")]
    device: Option<String>,
    /// The build people get, without kiln's tools
    #[arg(long)]
    release: bool,
    /// Return once the app has started, without its log
    #[arg(long)]
    detach: bool,
}

impl Run {
    pub fn run(self) -> Result<()> {
        let app = Project::find(self.app.as_deref())?;
        let device = match device::choose(self.device.as_deref())? {
            place if !self.release && !self.detach => return Live::run(app, place),
            Place::Desktop => {
                let program = build::desktop(&app, !self.release)?;
                ui::status(format!("Running {}", app.app.name));
                let mut child = Command::new(program).spawn()?;
                if self.detach {
                    return Ok(());
                }
                let status = child.wait()?;
                if !status.success() {
                    bail!("{} ended with {status}", app.app.name);
                }
                return Ok(());
            }
            Place::Device(device) => device,
        };
        let options = Options { debug: !self.release, ..Default::default() };
        let apk = build::apk(&app, &options, &[device.abi()?], None)?;
        launch(&app, &device, &apk)?;
        if self.detach { Ok(()) } else { logs(&app, &device) }
    }
}

/// Installs the app and starts it.
pub fn launch(app: &Project, device: &Device, apk: &Path) -> Result<()> {
    ui::status(format!("Installing on {}", device.serial));
    install(device, apk, &app.app.package)?;
    start(app, device)
}

pub fn start(app: &Project, device: &Device) -> Result<()> {
    let started = device.shell(&format!("am start -S -W -n {}", app.activity()))?;
    if !started.contains("Status: ok") {
        bail!("{} did not start\n{}", app.app.name, started.trim());
    }
    let time = started.lines().find_map(|l| l.trim().strip_prefix("TotalTime: ")?.parse::<u32>().ok()).filter(|t| *t > 0);
    ui::result(json!({ "event": "started", "package": app.app.package, "device": device.serial, "milliseconds": time }),
        format!("{} started{}", app.app.label, time.map(|t| format!(" in {t} ms")).unwrap_or_default()));
    Ok(())
}

pub fn install(device: &Device, apk: &Path, package: &str) -> Result<()> {
    match ui::output(device.adb().args(["install", "-r"]).arg(apk)) {
        Ok(_) => Ok(()),
        Err(e) if e.to_string().contains("INSTALL_FAILED_UPDATE_INCOMPATIBLE") => {
            bail!("{package} is on the device already, signed with another key. Removing it deletes its data: adb uninstall {package}")
        }
        Err(e) => Err(e),
    }
}

/// Follows the app's log until it ends or Ctrl-C.
pub fn logs(app: &Project, device: &Device) -> Result<()> {
    let Some(pid) = device.pid(&app.app.package) else { bail!("{} is not running on {}", app.app.name, device.serial) };
    device.say_if_silent();
    ui::status("Its log (Ctrl-C to stop; the app keeps running):");
    let mut child = device.adb().args(["logcat", "-v", "tag", "--pid", &pid.to_string()]).spawn()?;
    loop {
        if child.try_wait()?.is_some() {
            return Ok(());
        }
        std::thread::sleep(Duration::from_secs(1));
        if device.pid(&app.app.package) != Some(pid) {
            std::thread::sleep(Duration::from_millis(300)); // the last lines, a crash's among them
            let _ = child.kill();
            let _ = child.wait();
            ui::status(format!("{} ended.", app.app.name));
            return Ok(());
        }
    }
}

/// Runs a test program; as JSON each line it prints is an event.
fn passed(command: &mut Command) -> Result<bool> {
    if !ui::json() {
        return Ok(command.status()?.success());
    }
    let mut child = command.stdout(Stdio::piped()).spawn()?;
    for line in BufReader::new(child.stdout.take().unwrap()).split(b'\n') {
        ui::event(json!({ "event": "output", "text": String::from_utf8_lossy(&line?) }));
    }
    Ok(child.wait()?.success())
}

#[derive(clap::Args)]
pub struct Test {
    /// Only tests whose names contain one of these
    filters: Vec<String>,
    /// An app's folder, or one of kiln's samples [default: the app this folder is in]
    #[arg(long)]
    app: Option<String>,
    /// Run them on a device instead of this computer
    #[arg(short, long, value_name = "ID")]
    device: Option<String>,
}

impl Test {
    /// Returns whether they passed.
    pub fn run(self) -> Result<bool> {
        let app = match &self.app {
            Some(name) => Some(Project::find(Some(name))?),
            None => Project::here()?,
        };
        let place = match &self.device {
            Some(name) => device::choose(Some(name))?,
            None => Place::Desktop,
        };
        let target = match &place {
            Place::Desktop => Target::Desktop,
            Place::Device(d) => Target::Android { abi: d.abi()?, lto: false },
        };
        if let Some(app) = app.as_ref().filter(|a| a.is_cargo() && matches!(place, Place::Desktop)) {
            return passed(Command::new("cargo").args(["test", "--"]).args(&self.filters).current_dir(&app.dir));
        }
        ui::status("Building the tests");
        let tree = Tree::open(target, app.as_ref())?;
        let program = match &app {
            Some(app) if tree.app_file(app, "tests")?.is_none() => bail!("{} has no tests: put some in {}/tests/*.cpp", app.app.name, app.dir.display()),
            Some(app) => tree.build_app(app, "tests")?,
            None => {
                tree.build(&["kiln_tests"])?;
                tree.dir.join("kiln_tests")
            }
        };
        drop(tree);
        let started = Instant::now();
        let ok = match place {
            Place::Desktop => passed(Command::new(program).args(&self.filters))?,
            Place::Device(device) => {
                let android = Android::find()?;
                let stripped = program.with_extension("stripped");
                ui::output(Command::new(android.llvm("llvm-strip")).arg(&program).arg("-o").arg(&stripped))?;
                // A folder of its own, removed afterwards.
                let dir = format!("/data/local/tmp/kiln-test-{}", std::process::id());
                device.shell(&format!("mkdir -p {dir}"))?;
                let result = (|| -> Result<bool> {
                    ui::output(device.adb().args(["push", "-q"]).arg(&stripped).arg(format!("{dir}/tests")))?;
                    if app.is_none() {
                        // The bitmaps the tests read from res/ beside them.
                        ui::output(device.adb().args(["push", "-q"]).arg(crate::env::root().join("tests/res")).arg(format!("{dir}/res")))?;
                    }
                    let filters: String = self.filters.iter().map(|f| format!(" {}", quote(f))).collect();
                    passed(device.adb().args(["shell", &format!("cd {dir} && chmod 755 tests && TMPDIR={dir} HOME={dir} ./tests{filters}")]))
                })();
                let _ = device.shell(&format!("rm -rf {dir}"));
                result?
            }
        };
        if ui::json() {
            ui::event(json!({ "event": "tested", "ok": ok, "seconds": started.elapsed().as_secs_f64() }));
        }
        Ok(ok)
    }
}
