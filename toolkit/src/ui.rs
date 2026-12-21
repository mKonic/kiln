//! What the program prints: status on stderr, results on stdout, or everything as JSON lines.
use std::io::{BufRead, BufReader, IsTerminal, Write};
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};

use anyhow::{Context, Result, bail};

static JSON: AtomicBool = AtomicBool::new(false);
static VERBOSE: AtomicBool = AtomicBool::new(false);

pub fn setup(json: bool, verbose: bool) {
    JSON.store(json, Ordering::Relaxed);
    VERBOSE.store(verbose, Ordering::Relaxed);
}
pub fn json() -> bool {
    JSON.load(Ordering::Relaxed)
}
pub fn verbose() -> bool {
    VERBOSE.load(Ordering::Relaxed)
}

/// What is being done now.
pub fn status(text: impl AsRef<str>) {
    if json() {
        event(serde_json::json!({ "event": "status", "text": text.as_ref() }));
    } else {
        eprintln!("{}", text.as_ref());
    }
}

/// One line of JSON on stdout.
pub fn event(value: serde_json::Value) {
    let mut out = std::io::stdout().lock();
    let _ = writeln!(out, "{value}");
    let _ = out.flush();
}

/// A result: the JSON value, or its text.
pub fn result(value: serde_json::Value, text: impl AsRef<str>) {
    if json() { event(value) } else { println!("{}", text.as_ref()) }
}

pub fn describe(command: &Command) -> String {
    let mut words = vec![command.get_program().to_string_lossy().into_owned()];
    words.extend(command.get_args().map(|a| a.to_string_lossy().into_owned()));
    words.join(" ")
}

fn start_error(command: &Command) -> String {
    format!("could not start {} (kiln doctor checks what is installed)", command.get_program().to_string_lossy())
}

/// Runs a command and returns what it printed. Its errors are shown when it fails.
pub fn output(command: &mut Command) -> Result<String> {
    if verbose() {
        eprintln!("+ {}", describe(command));
    }
    let out = command.stdin(Stdio::null()).output().with_context(|| start_error(command))?;
    if !out.status.success() {
        let text = format!("{}{}", String::from_utf8_lossy(&out.stdout), String::from_utf8_lossy(&out.stderr));
        bail!("{} failed\n{}", command.get_program().to_string_lossy(), text.trim_end());
    }
    Ok(String::from_utf8_lossy(&out.stdout).into_owned())
}

/// Runs a build: its "[3/40]" lines become one moving line on a terminal (or JSON progress), and
/// all it printed is shown when it fails.
pub fn build(command: &mut Command) -> Result<()> {
    if verbose() {
        eprintln!("+ {}", describe(command));
        let status = command.status().with_context(|| start_error(command))?;
        if !status.success() {
            bail!("the build failed");
        }
        return Ok(());
    }
    let mut child = command.stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped()).spawn().with_context(|| start_error(command))?;
    let errors = child.stderr.take().unwrap();
    let errors = std::thread::spawn(move || std::io::read_to_string(errors).unwrap_or_default());
    let terminal = std::io::stderr().is_terminal() && !json();
    let mut log = String::new();
    for line in BufReader::new(child.stdout.take().unwrap()).split(b'\n') {
        let line = String::from_utf8_lossy(&line?).into_owned();
        let progress = line.strip_prefix('[').and_then(|l| l.split_once(']')).and_then(|(p, _)| p.split_once('/'))
            .and_then(|(a, b)| Some((a.trim().parse::<u32>().ok()?, b.trim().parse::<u32>().ok()?)));
        match progress {
            Some((done, total)) if json() => event(serde_json::json!({ "event": "progress", "done": done, "total": total })),
            Some((done, total)) if terminal => eprint!("\r\x1b[K  {done}/{total}"),
            Some(_) => {}
            None => {
                log.push_str(&line);
                log.push('\n');
            }
        }
    }
    if terminal {
        eprint!("\r\x1b[K");
    }
    let status = child.wait()?;
    let errors = errors.join().unwrap_or_default();
    if !status.success() {
        // Ninja repeats the compiler's whole command line; the errors say enough (-v shows it).
        let mut lines = log.lines();
        let mut kept = String::new();
        while let Some(line) = lines.next() {
            if line.starts_with("FAILED: ") {
                lines.next();
            } else if !line.starts_with("ninja: ") {
                kept.push_str(line);
                kept.push('\n');
            }
        }
        bail!("the build failed\n{}{}", kept, errors.trim_end());
    }
    Ok(())
}
