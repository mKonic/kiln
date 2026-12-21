//! kiln devtools: the window (devtools/) and what goes between it and the app.
use std::io::{BufRead, BufReader, Write};
use std::path::Path;
use std::process::{Child, ChildStdin, Command, Stdio};
use std::sync::mpsc::{Receiver, channel};
use std::time::{Duration, Instant};

use anyhow::{Context, Result, bail};

use crate::cmake::{self, Tree};
use crate::device::Place;
use crate::hot::connect::Connection;
use crate::inspect::{self, Sources, Target};
use crate::ui;

/// A connection to the app, and how far it has been read.
struct Session {
    connection: Connection,
    sources: Sources,
    /// The device's log of the app.
    log: Option<(Child, Receiver<String>)>,
    frames: String,
    lines: String,
    tree: String,
    asked: Instant,
    stale: bool,
}

impl Drop for Session {
    fn drop(&mut self) {
        for (method, argument) in [("trace", "off"), ("pick", "off"), ("select", "")] {
            if self.connection.call(method, argument.as_bytes()).is_err() {
                break; // the app has ended
            }
        }
        if let Some((mut child, _)) = self.log.take() {
            let _ = child.kill();
            let _ = child.wait();
        }
    }
}

/// logcat's lines of the app.
fn device_log(target: &Target) -> Result<Option<(Child, Receiver<String>)>> {
    let Place::Device(device) = &target.place else { return Ok(None) };
    let pid = device.pid(&target.app.app.package).context("the app has ended")?;
    let mut child = device.adb().args(["logcat", "-v", "tag", "--pid", &pid.to_string()]).stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::null()).spawn()?;
    let out = child.stdout.take().context("no log")?;
    let (send, lines) = channel();
    std::thread::spawn(move || {
        for line in BufReader::new(out).split(b'\n').map_while(Result::ok) {
            // "I/tag     : message"
            let text = String::from_utf8_lossy(&line).replace('\t', " ").trim_end().to_string();
            if let Some((level, rest)) = text.split_once('/') && let Some((tag, message)) = rest.split_once(": ")
                && send.send(format!("{level}\t{}\t{message}", tag.trim())).is_err() {
                return;
            }
        }
    });
    Ok(Some((child, lines)))
}

impl Session {
    fn start(target: &Target) -> Result<Session> {
        let mut connection = target.connect(Duration::from_millis(300))?;
        let sources = Sources::read(target, &mut connection)?;
        Ok(Session { connection, sources, log: device_log(target)?, frames: "0".into(), lines: "0".into(), tree: String::new(), asked: Instant::now(), stale: true })
    }

    /// Tells the window what has happened since the last time.
    fn follow(&mut self, target: &Target, view: &str, picking: bool, out: &mut ChildStdin) -> Result<()> {
        let last = |lines: &str| lines.lines().last().and_then(|l| l.split('\t').next()).map(String::from);
        let frames = self.connection.call("frames", self.frames.as_bytes())?;
        if let Some(number) = last(&frames) {
            self.frames = number;
            self.stale = true;
        }
        for frame in frames.lines() {
            writeln!(out, "frame\t{frame}")?;
        }
        if let Some((_, lines)) = &self.log {
            for line in lines.try_iter() {
                writeln!(out, "log\t{line}")?;
            }
        } else {
            let lines = self.connection.call("log", self.lines.as_bytes())?;
            if let Some(number) = last(&lines) {
                self.lines = number;
            }
            for line in lines.lines() {
                writeln!(out, "log\t{}", line.split_once('\t').map_or("", |(_, l)| l))?;
            }
        }
        if picking {
            let id = self.connection.call("picked", b"")?;
            if !id.is_empty() {
                self.stale = true;
                self.send_tree(target, out)?; // it may be a part the window has not heard of
                writeln!(out, "picked\t{id}")?;
            }
        }
        // Asking costs the app time, so only for a view that shows it, and not every frame.
        let pause = Duration::from_millis(if view == "inspector" { 250 } else { 1000 });
        if view != "logs" && self.stale && self.asked.elapsed() >= pause {
            self.send_tree(target, out)?;
        }
        Ok(out.flush()?)
    }

    fn send_tree(&mut self, target: &Target, out: &mut ChildStdin) -> Result<()> {
        self.asked = Instant::now();
        self.stale = false;
        let answer = inspect::ask(&mut self.connection)?;
        if answer == self.tree {
            return Ok(());
        }
        let tree = inspect::parse(&answer, &mut self.sources)?;
        self.tree = answer;
        let mut text = format!("tree\t{}\n", tree.parts.len());
        for p in &tree.parts {
            let (own, place, path, line) = match &p.site {
                Some(s) => (s.own, format!("{}:{}", inspect::short(&s.path, &target.app), s.line), s.path.display().to_string(), s.line),
                None => (false, String::new(), String::new(), 0),
            };
            let bounds = p.bounds.map_or("\t\t\t".into(), |b| b.map(|v| (v / tree.density).to_string()).join("\t"));
            text += &format!("{}\t{}\t{}\t{}\t{place}\t{path}\t{line}\t{}\t{bounds}\t{}\n", p.depth, p.id, u8::from(own), p.name, p.runs, p.text);
        }
        Ok(out.write_all(text.as_bytes())?)
    }
}

/// Opens a file at a line: KILN_EDITOR ("code -g {file}:{line}"), or the first editor found.
fn open(path: &str, line: &str) -> Result<()> {
    let at = format!("{path}:{line}");
    let mut command = match std::env::var("KILN_EDITOR") {
        Ok(text) => {
            let mut words = text.split_whitespace().map(|w| w.replace("{file}", path).replace("{line}", line));
            let mut command = Command::new(words.next().context("KILN_EDITOR is empty")?);
            command.args(words);
            command
        }
        Err(_) => {
            let editors = [("code", Some("-g")), ("codium", Some("-g")), ("cursor", Some("-g")), ("zed", None), ("subl", None)];
            match editors.iter().find(|(name, _)| crate::env::on_path(name)) {
                Some((name, flag)) => {
                    let mut command = Command::new(name);
                    command.args(*flag).arg(&at);
                    command
                }
                None => {
                    let mut command = Command::new("xdg-open");
                    command.arg(path);
                    command
                }
            }
        }
    };
    command.stdin(Stdio::null()).stdout(Stdio::null()).spawn().with_context(|| format!("could not open {at}"))?;
    Ok(())
}

pub fn run(app: Option<&str>, device: Option<&str>) -> Result<()> {
    let target = Target::find(app, device)?;
    ui::status("Building the tools");
    let window = {
        let tree = Tree::open(cmake::Target::Desktop, Some(&target.app))?;
        tree.build(&["kiln_devtools"])?;
        tree.dir.join("devtools/kiln_devtools")
    };
    show(&target, &window)
}

fn show(target: &Target, window: &Path) -> Result<()> {
    let label = &target.app.app.label;
    let mut child = Command::new(window).env("KILN_WINDOW", std::env::var("KILN_WINDOW").unwrap_or("1100x760".into())).env("KILN_TITLE", format!("{label} - Kiln DevTools")).env_remove("KILN_CONNECT")
        .stdin(Stdio::piped()).stdout(Stdio::piped()).stderr(if ui::verbose() { Stdio::inherit() } else { Stdio::null() })
        .spawn().context("could not open the window")?;
    let mut out = child.stdin.take().context("no input")?;
    let said = child.stdout.take().context("no output")?;
    let (send, orders) = channel();
    std::thread::spawn(move || BufReader::new(said).lines().map_while(Result::ok).try_for_each(|l| send.send(l)));

    let mut session: Option<Session> = None;
    let mut tried = Instant::now() - Duration::from_secs(1);
    let (mut view, mut picking) = (String::from("inspector"), false);
    loop {
        if let Some(status) = child.try_wait()? {
            if !status.success() {
                bail!("the window ended with {status}");
            }
            return Ok(());
        }
        if session.is_none() && tried.elapsed() > Duration::from_millis(500) {
            tried = Instant::now();
            if let Ok(s) = Session::start(target) {
                session = Some(s);
                picking = false;
                writeln!(out, "app\t{label}")?;
            }
        }
        let mut result = Ok(());
        for order in orders.try_iter() {
            let words: Vec<&str> = order.split('\t').collect();
            match (&words[..], &mut session) {
                (["view", name], s) => {
                    view = name.to_string();
                    if let Some(s) = s {
                        s.stale = true;
                    }
                }
                (["open", path, line], _) => {
                    if let Err(e) = open(path, line) {
                        ui::status(format!("{e:#}"));
                    }
                }
                (["select", id], Some(s)) => result = s.connection.call("select", id.as_bytes()).map(drop),
                (["pick", on], Some(s)) => {
                    picking = *on == "on";
                    result = s.connection.call("pick", on.as_bytes()).map(drop);
                }
                _ => {}
            }
        }
        if let Some(s) = &mut session && let Err(e) = result.and_then(|()| s.follow(target, &view, picking, &mut out)) {
            if ui::verbose() {
                ui::status(format!("{e:#}"));
            }
            session = None; // started again, or gone
            if writeln!(out, "gone").is_err() {
                continue; // the window has closed: its status says how
            }
        }
        std::thread::sleep(Duration::from_millis(100));
    }
}
