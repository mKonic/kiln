//! kiln run: the app runs while you edit it. Saved changes go into it (hot reload), or it starts
//! again when they cannot.
use std::collections::HashMap;
use std::io::{BufRead, BufReader, IsTerminal, Read};
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::mpsc::{Receiver, RecvTimeoutError, Sender, channel};
use std::time::{Duration, Instant, SystemTime};

use anyhow::{Context, Result};
use serde_json::json;

use crate::build::{self, Options};
use crate::cmake::{Target, Tree};
use crate::device::{Device, Place};
use crate::hot::connect::Connection;
use crate::hot::{self, Outcome, Session};
use crate::project::Project;
use crate::{run, ui};

enum Event {
    /// These files were saved, made or deleted.
    Changed(Vec<PathBuf>),
    Reload,
    Restart,
    DevTools,
    Help,
    Quit,
}

/// How long an app may take to open its window.
const PATIENCE: Duration = Duration::from_secs(10);

/// What a start puts in place.
enum Built {
    Desktop(PathBuf),
    Apk(Device, PathBuf),
    /// The app has its new library already.
    Library(Device),
}

pub struct Live {
    app: Project,
    place: Place,
    target: Target,
    session: Option<Session>,
    /// The desktop app, or the device's log.
    child: Option<Child>,
    devtools: Option<Child>,
}

/// Each file's time, to see what was saved.
fn times(dir: &Path) -> HashMap<PathBuf, SystemTime> {
    let mut out = HashMap::new();
    let mut todo = vec![dir.to_path_buf()];
    while let Some(dir) = todo.pop() {
        for entry in std::fs::read_dir(&dir).into_iter().flatten().flatten() {
            let name = entry.file_name();
            // Hidden files and an editor's own; what builds make.
            if name.to_string_lossy().starts_with('.') || name.to_string_lossy().ends_with('~') || name == "build" || name == "local.properties" {
                continue;
            }
            let Ok(about) = entry.metadata() else { continue };
            if about.is_dir() {
                if entry.path().join("CACHEDIR.TAG").exists() {
                    continue; // Cargo's target
                }
                todo.push(entry.path());
            } else if let Ok(time) = about.modified() {
                out.insert(entry.path(), time);
            }
        }
    }
    out
}

fn watch(dir: PathBuf, events: Sender<Event>) {
    let mut before = times(&dir);
    loop {
        std::thread::sleep(Duration::from_millis(100));
        let mut now = times(&dir);
        if now == before {
            continue;
        }
        // An editor may save several files, or replace one in steps.
        loop {
            std::thread::sleep(Duration::from_millis(20));
            let later = times(&dir);
            if later == now {
                break;
            }
            now = later;
        }
        let changed = now.iter().filter(|(p, t)| before.get(*p) != Some(t)).map(|(p, _)| p).chain(before.keys().filter(|p| !now.contains_key(*p))).cloned().collect();
        before = now;
        if events.send(Event::Changed(changed)).is_err() {
            return;
        }
    }
}

/// Keys from a terminal, or words, one a line, from a program (--json).
fn commands(events: Sender<Event>) {
    let mut input = std::io::stdin().lock();
    if ui::json() {
        for line in input.lines().map_while(Result::ok) {
            let event = match line.trim() {
                "reload" => Event::Reload,
                "restart" => Event::Restart,
                "devtools" => Event::DevTools,
                "quit" => Event::Quit,
                _ => continue,
            };
            if events.send(event).is_err() {
                return;
            }
        }
        let _ = events.send(Event::Quit); // the program that ran us is gone
        return;
    }
    let mut key = [0];
    while let Ok(1) = input.read(&mut key) {
        let event = match key[0] {
            b'r' => Event::Reload,
            b'R' => Event::Restart,
            b'd' => Event::DevTools,
            b'h' | b'?' => Event::Help,
            b'q' | 3 | 4 => Event::Quit,
            _ => continue,
        };
        if events.send(event).is_err() {
            return;
        }
    }
}

/// Single keys without Enter while this lives.
struct Keys(Option<String>);
impl Keys {
    fn new() -> Keys {
        if ui::json() || !std::io::stdin().is_terminal() {
            return Keys(None);
        }
        let before = Command::new("stty").arg("-g").stdin(Stdio::inherit()).output().ok().map(|o| String::from_utf8_lossy(&o.stdout).trim().to_string());
        let _ = Command::new("stty").args(["-icanon", "-echo", "-isig"]).status();
        Keys(before)
    }
}
impl Drop for Keys {
    fn drop(&mut self) {
        if let Some(before) = &self.0 {
            let _ = Command::new("stty").arg(before).status();
        }
    }
}

impl Live {
    pub fn run(app: Project, place: Place) -> Result<()> {
        let target = match &place {
            Place::Desktop => Target::Desktop,
            Place::Device(device) => Target::Android { abi: device.abi()?, lto: false },
        };
        let (events, inbox) = channel();
        let dir = app.dir.canonicalize()?;
        let mut live = Live { app, place, target, session: None, child: None, devtools: None };
        // Watching starts before the build, so an edit made during it is not missed.
        let changes = events.clone();
        std::thread::spawn(move || watch(dir, changes));
        live.start(false)?;
        let keys = Keys::new();
        std::thread::spawn(move || commands(events));
        ui::status("Saved changes appear in the app. r: reload  R: start again  d: open the tools  q: quit");
        let result = live.follow(inbox);
        drop(keys);
        result
    }

    fn follow(&mut self, inbox: Receiver<Event>) -> Result<()> {
        loop {
            let result = match inbox.recv_timeout(Duration::from_millis(250)) {
                Ok(Event::Quit) | Err(RecvTimeoutError::Disconnected) => return Ok(()),
                Ok(Event::Help) => {
                    ui::status("r: put changes into the app\nR: start it again\nd: open the tools: its parts, frames and log\nq: quit");
                    Ok(())
                }
                Ok(Event::Restart) => self.again("as asked", true),
                Ok(Event::DevTools) => self.devtools(),
                Ok(Event::Reload) => self.reload(),
                Ok(Event::Changed(files)) => self.changed(&files),
                Err(RecvTimeoutError::Timeout) => {
                    if let Some(end) = self.child.as_mut().and_then(|c| c.try_wait().ok().flatten()) {
                        self.child = None;
                        self.session = None;
                        ui::result(json!({ "event": "ended", "ok": end.success() }), format!("{} ended{}", self.app.app.name, if end.success() { ".".into() } else { format!(" ({end}).") }));
                        return Ok(());
                    }
                    Ok(())
                }
            };
            // A mistake in the code: shown, and the next save tries again.
            if let Err(e) = result {
                let text = format!("{e:#}");
                if ui::json() { ui::event(json!({ "event": "error", "text": text })) } else { eprintln!("{text}") }
            }
        }
    }

    /// The tools outlive a restart of the app, but not this program.
    fn devtools(&mut self) -> Result<()> {
        if let Some(open) = &mut self.devtools && open.try_wait()?.is_none() {
            return Ok(());
        }
        let place = match &self.place {
            Place::Desktop => "desktop",
            Place::Device(device) => &device.serial,
        };
        self.devtools = Some(Command::new(std::env::current_exe()?).arg("devtools").arg(&self.app.dir).args(["-d", place]).stdin(Stdio::null()).stdout(Stdio::null()).spawn()?);
        Ok(())
    }

    /// code_only: nothing but the app's code changed since it last started.
    fn start(&mut self, code_only: bool) -> Result<()> {
        // Built first: the app runs on while there is a mistake in the code.
        let built = match &self.place {
            Place::Desktop => Built::Desktop(build::desktop(&self.app, true)?),
            Place::Device(device) => {
                let options = Options { debug: true, ..Default::default() };
                let abi = device.abi()?;
                let given = match &mut self.session {
                    Some(session) if code_only => {
                        let library = &build::libraries(&self.app, &options, &[abi])?[0].1;
                        let stripped = library.with_extension("stripped");
                        build::strip(library, &stripped)?;
                        session.library(&self.app.app.name, &stripped).is_ok()
                    }
                    _ => false,
                };
                if given { Built::Library(device.clone()) } else { Built::Apk(device.clone(), build::apk(&self.app, &options, &[abi], None)?) }
            }
        };
        if let Some(mut session) = self.session.take() {
            let _ = session.save(); // the app may have ended
        }
        self.stop();

        let (program, connection) = match built {
            Built::Desktop(program) => {
                let socket = program.with_file_name("kiln.socket");
                let _ = std::fs::remove_file(&socket);
                self.child = Some(Command::new(&program).env("KILN_CONNECT", &socket).env("KILN_TITLE", &self.app.app.label).stdin(Stdio::null()).spawn()?);
                let connection = Connection::desktop(&socket, PATIENCE);
                ui::result(json!({ "event": "started", "device": "desktop" }), format!("{} started", self.app.app.label));
                (program, connection)
            }
            Built::Library(device) => {
                run::start(&self.app, &device)?;
                self.connect_device(&device)?
            }
            Built::Apk(device, apk) => {
                run::launch(&self.app, &device, &apk)?;
                self.connect_device(&device)?
            }
        };
        let session = connection.and_then(|c| {
            let tree = Tree::open(self.target, Some(&self.app))?;
            let session = Session::start(&tree, &self.app.dir, &program, hot::Tools::find(self.target)?, c)?;
            session.precompile(&tree.dir);
            Ok(session)
        });
        match session {
            Ok(session) => self.session = Some(session),
            Err(e) => ui::status(format!("Hot reload is off: {e:#}. Changes start the app again.")),
        }
        Ok(())
    }

    fn connect_device(&mut self, device: &Device) -> Result<(PathBuf, Result<Connection>)> {
        self.child = Some(follow_log(&self.app, device)?);
        let connection = Connection::device(device, &self.app.app.package, PATIENCE);
        let program = Tree::open(self.target, Some(&self.app))?.app_file(&self.app, "debug")?.context("no debug build")?;
        Ok((program, connection))
    }

    fn stop(&mut self) {
        if let Some(mut child) = self.child.take() {
            let _ = child.kill();
            let _ = child.wait();
        }
    }

    fn changed(&mut self, files: &[PathBuf]) -> Result<()> {
        // What is packed or generated beside the code. (A new CMakeLists.txt may only add a file.)
        let packed = files.iter().find(|p| !hot::is_source(p) && p.file_name().is_none_or(|n| n != "CMakeLists.txt" && n != "Cargo.toml" && n != "Cargo.lock"));
        if files.iter().all(|p| p.starts_with(self.app.dir.join("tests"))) {
            return Ok(());
        }
        match packed {
            Some(path) => {
                if path.file_name().is_some_and(|n| n == "kiln.toml") {
                    self.app = Project::load(&self.app.dir)?;
                }
                self.again(&format!("{} changed", path.strip_prefix(&self.app.dir).unwrap_or(path).display()), false)
            }
            None => self.reload(),
        }
    }

    fn again(&mut self, why: &str, code_only: bool) -> Result<()> {
        ui::status(format!("Starting again: {why}"));
        self.start(code_only)
    }

    fn reload(&mut self) -> Result<()> {
        let started = Instant::now();
        let Some(session) = &mut self.session else { return self.again("hot reload is off", false) };
        let tree = Tree::open(self.target, Some(&self.app))?;
        let outcome = session.reload(&tree)?;
        if matches!(outcome, Outcome::Reloaded { .. }) {
            session.precompile(&tree.dir); // the edit may have changed what a file includes
        }
        drop(tree);
        match outcome {
            Outcome::Same => ui::result(json!({ "event": "reloaded", "files": 0 }), "Nothing to reload."),
            Outcome::Reloaded { files } => {
                let time = started.elapsed().as_millis() as u64;
                ui::result(json!({ "event": "reloaded", "files": files, "milliseconds": time }), format!("Reloaded in {time} ms"));
            }
            Outcome::Restart(why) => return self.again(&why, true),
        }
        Ok(())
    }
}

impl Drop for Live {
    fn drop(&mut self) {
        self.stop();
        if let Some(mut tools) = self.devtools.take() {
            let _ = tools.kill();
            let _ = tools.wait();
        }
    }
}

/// The device's log of the app, until it ends.
fn follow_log(app: &Project, device: &Device) -> Result<Child> {
    let package = &app.app.package;
    let pid = device.pid(package).with_context(|| format!("{} ended at once", app.app.name))?;
    device.say_if_silent();
    // One adb for both: the log stops when the process is gone, with its last lines out.
    let script = format!("logcat -v tag --pid {pid} & log=$!; while [ \"$(pidof -s {package})\" = {pid} ]; do sleep 0.5; done; sleep 0.3; kill $log");
    let mut child = device.adb().args(["shell", &script]).stdin(Stdio::null()).stdout(Stdio::piped()).spawn()?;
    let out = child.stdout.take().context("no log")?;
    std::thread::spawn(move || {
        for line in BufReader::new(out).split(b'\n').map_while(Result::ok) {
            let text = String::from_utf8_lossy(&line).trim_end().to_string();
            if ui::json() { ui::event(json!({ "event": "log", "text": text })) } else { println!("{text}") }
        }
    });
    Ok(child)
}
