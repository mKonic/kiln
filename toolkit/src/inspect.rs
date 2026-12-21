//! What a running debug app consists of, and where in the source each part is written.
use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::time::Duration;

use anyhow::{Context, Result, bail};
use serde_json::json;

use crate::addresses::Addresses;
use crate::device::{self, Place};
use crate::hot::connect::Connection;
use crate::project::Project;
use crate::{env, hot, ui};

/// The app a tool talks to.
pub struct Target {
    pub app: Project,
    pub place: Place,
}

fn socket(app: &Project) -> PathBuf {
    env::root().join("build/host/app").join(&app.app.name).join("kiln.socket")
}

impl Target {
    /// Without a device named, the app's window on this computer when it is open.
    pub fn find(app: Option<&str>, device: Option<&str>) -> Result<Target> {
        let app = Project::find(app)?;
        let place = if device.is_none() && std::os::unix::net::UnixStream::connect(socket(&app)).is_ok() { Place::Desktop } else { device::choose(device)? };
        Ok(Target { app, place })
    }

    /// The debug build that runs.
    fn program(&self) -> Result<PathBuf> {
        let tree = match &self.place {
            Place::Desktop => "host".into(),
            Place::Device(device) => format!("android/{}", device.abi()?.name()),
        };
        let about = env::root().join("build").join(tree).join("app").join(&self.app.app.name).join("app.txt");
        let text = std::fs::read_to_string(&about).with_context(|| format!("no {}", about.display()))?;
        Ok(text.lines().find_map(|l| l.strip_prefix("debug=")).context("no debug build")?.into())
    }

    pub fn connect(&self, patience: Duration) -> Result<Connection> {
        match &self.place {
            Place::Desktop => Connection::desktop(&socket(&self.app), patience),
            Place::Device(device) => {
                if device.pid(&self.app.app.package).is_none() {
                    bail!("{} is not running", self.app.app.name);
                }
                Connection::device(device, &self.app.app.package, patience)
            }
        }
    }
}

/// A call in the source.
pub struct Site {
    pub path: PathBuf,
    pub line: u32,
    /// What it calls.
    pub name: String,
    /// It is in the app, not in kiln.
    pub own: bool,
}

struct Source {
    path: PathBuf,
    own: bool,
    lines: Vec<String>,
}

/// The app's and kiln's source files, by what call-site keys have for each: file ^ line << 20 ^
/// column << 1 | 1.
pub struct Sources {
    addresses: Addresses,
    files: Vec<Source>,
    /// The hash's high bits, which no line reaches, to the hash and its file.
    hashes: HashMap<u64, Vec<(u64, usize)>>,
}

const LINE_BITS: u32 = 24;

impl Sources {
    /// Reads them, and has the app note its calls from now on.
    pub fn read(target: &Target, connection: &mut Connection) -> Result<Sources> {
        let app = &target.app;
        let hello = connection.call("hello", b"")?;
        let main = u64::from_str_radix(hello.split(' ').next().unwrap_or_default(), 16)?;
        let addresses = Addresses::read(&app.dir, &target.program()?, main)?;
        connection.call("trace", b"on")?;
        let root = env::root().canonicalize()?;
        let mut files: Vec<Source> = Vec::new();
        let mut names = Vec::new();
        let kiln = ["core/src", "foundation/src", "material3/src", "glass/src", "navigation/src", "navigation3/src", "constraintlayout/src", "paging/src", "sqlite/src", "bindings/rust/kiln/src"].map(|d| root.join(d));
        for (dir, own) in std::iter::once((app.dir.clone(), true)).chain(kiln.into_iter().map(|d| (d, false))) {
            for path in crate::cache::files(&dir) {
                if !hot::is_source(&path) || path.strip_prefix(&dir).is_ok_and(|p| p.starts_with("build") || p.starts_with("target")) {
                    continue;
                }
                let Ok(text) = std::fs::read_to_string(&path) else { continue };
                // Rust's names start at the package, or at the workspace for one in it.
                let name = if path.extension().is_some_and(|e| e == "rs") { path.strip_prefix(&dir).unwrap_or(&path) } else { &path };
                names.push(name.display().to_string());
                files.push(Source { path, own, lines: text.lines().map(String::from).collect() });
            }
        }
        let mut hashes: HashMap<u64, Vec<(u64, usize)>> = HashMap::new();
        for (i, line) in connection.call("hashes", names.join("\n").as_bytes())?.lines().enumerate() {
            for hash in line.split(' ') {
                let hash = u64::from_str_radix(hash, 16)?;
                hashes.entry(hash >> (20 + LINE_BITS)).or_default().push((hash, i));
            }
        }
        Ok(Sources { addresses, files, hashes })
    }

    /// The app's own call that leads to a part, from the calls between it and the part around it.
    fn own(&self, calls: &str) -> Option<Site> {
        let (path, at) = self.addresses.own(calls.split(' ').filter_map(|a| u64::from_str_radix(a, 16).ok()))?;
        let text = self.files.iter().find(|f| f.path == path)?.lines.get(at.line.checked_sub(1)? as usize)?;
        Some(Site { path: path.into(), line: at.line, name: called(text, at.column as usize), own: true })
    }

    fn site(&self, key: u64) -> Option<Site> {
        self.hashes.get(&(key >> (20 + LINE_BITS)))?.iter().find_map(|&(hash, i)| {
            let place = key ^ hash;
            let (line, column) = ((place >> 20) as u32, ((place & 0xF_FFFF) >> 1) as usize);
            let file = &self.files[i];
            let text = file.lines.get((line as usize).checked_sub(1)?)?;
            (column <= text.len() + 1).then(|| Site { path: file.path.clone(), line, name: called(text, column), own: file.own })
        })
    }
}

/// The name called at a column of a line (from 1; 0: the line's first call).
fn called(line: &str, column: usize) -> String {
    let bytes = line.as_bytes();
    let part = |b: u8| b.is_ascii_alphanumeric() || b == b'_';
    let mut at = if column > 0 { column - 1 } else { bytes.windows(2).position(|w| part(w[0]) && w[1] == b'(').unwrap_or(0) };
    // The column of a member call is its dot's or its name's, of others the name's or the bracket's.
    while at < bytes.len() && !part(bytes[at]) && bytes[at] != b'(' {
        at += 1;
    }
    if at < bytes.len() && bytes[at] == b'(' && at > 0 {
        at -= 1;
    }
    let mut start = at;
    while start > 0 && start <= bytes.len() && part(bytes[start - 1]) {
        start -= 1;
    }
    let mut end = start;
    loop {
        while end < bytes.len() && part(bytes[end]) {
            end += 1;
        }
        // Only a qualified name's last part.
        if bytes[end..].starts_with(b"::") && bytes.get(end + 2).is_some_and(|b| part(*b)) {
            end += 2;
            start = end;
        } else {
            break;
        }
    }
    let name = &line[start.min(line.len())..end.min(line.len())];
    ["kiln_m3_", "kiln_"].iter().find_map(|p| name.strip_prefix(p)).unwrap_or(name).to_string()
}

/// A scope or node of the app's composition.
pub struct Part {
    pub depth: usize,
    pub id: String,
    pub site: Option<Site>,
    pub name: String,
    pub runs: u32,
    /// x, y, width and height in pixels, for what has a place of its own.
    pub bounds: Option<[f32; 4]>,
    pub text: String,
}

pub struct Tree {
    pub size: [f32; 2],
    pub density: f32,
    pub parts: Vec<Part>,
}

pub fn ask(connection: &mut Connection) -> Result<String> {
    connection.call("tree", b"")
}

pub fn parse(answer: &str, sources: &mut Sources) -> Result<Tree> {
    sources.addresses.patches()?;
    let mut lines = answer.lines();
    let head: Vec<f32> = lines.next().context("no tree")?.split('\t').map(str::parse).collect::<Result<_, _>>()?;
    let [width, height, density] = head[..] else { bail!("an app of another version of kiln") };
    let parts = lines.map(|line| {
        let f: Vec<&str> = line.split('\t').collect();
        let [depth, id, key, runs, x, y, w, h, kind, calls, text] = f[..] else { bail!("an app of another version of kiln") };
        let explicit = key.strip_prefix('=');
        let site = match sources.own(calls) {
            None if explicit.is_none() => sources.site(u64::from_str_radix(key, 16)?).map(|s| Site { own: false, ..s }),
            own => own,
        };
        let bounds = if x.is_empty() { None } else { Some([x.parse()?, y.parse()?, w.parse()?, h.parse()?]) };
        let name = match &site {
            Some(s) if !s.name.is_empty() => s.name.clone(),
            _ if explicit.is_some() => "key".into(),
            _ if kind.contains("LayoutNode") => "Layout".into(),
            _ => "content".into(),
        };
        Ok(Part { depth: depth.parse()?, id: id.into(), site, name, runs: runs.parse()?, bounds, text: text.into() })
    }).collect::<Result<Vec<Part>>>()?;
    let parts = with_bounds(parts);
    Ok(Tree { size: [width, height], density, parts })
}

impl Tree {
    /// The parts the app's own code calls, as deep as they are in each other.
    pub fn own(&self) -> Vec<(usize, &Part)> {
        let mut open: Vec<usize> = Vec::new();
        let mut out = Vec::new();
        for part in &self.parts {
            open.truncate(open.iter().take_while(|d| **d < part.depth).count());
            if part.site.as_ref().is_some_and(|s| s.own) {
                out.push((open.len(), part));
                open.push(part.depth);
            }
        }
        out
    }
}

/// A path as people read it: from the app's folder, or from kiln's.
/// A part without a node of its own is where what it contains is.
fn with_bounds(mut parts: Vec<Part>) -> Vec<Part> {
    let mut parents: Vec<Option<usize>> = vec![];
    let mut open: Vec<usize> = vec![];
    for (i, part) in parts.iter().enumerate() {
        while open.last().is_some_and(|&o| parts[o].depth >= part.depth) {
            open.pop();
        }
        parents.push(open.last().copied());
        open.push(i);
    }
    let placed: Vec<bool> = parts.iter().map(|p| p.bounds.is_some()).collect();
    for i in (0..parts.len()).rev() {
        let (Some([x, y, w, h]), Some(parent)) = (parts[i].bounds, parents[i]) else { continue };
        if placed[parent] {
            continue;
        }
        parts[parent].bounds = Some(parts[parent].bounds.map_or([x, y, w, h], |[a, b, c, d]| {
            let (left, top) = (a.min(x), b.min(y));
            [left, top, (a + c).max(x + w) - left, (b + d).max(y + h) - top]
        }));
    }
    parts
}

pub fn short<'a>(path: &'a Path, app: &Project) -> std::borrow::Cow<'a, str> {
    let root = env::root().canonicalize().unwrap_or_default();
    path.strip_prefix(&app.dir).or_else(|_| path.strip_prefix(root)).unwrap_or(path).to_string_lossy()
}

/// kiln inspect: the tree as text.
pub fn run(app: Option<&str>, device: Option<&str>, all: bool) -> Result<()> {
    let target = Target::find(app, device)?;
    let mut connection = target.connect(Duration::from_secs(1)).context("run the app with kiln run first")?;
    let mut sources = Sources::read(&target, &mut connection)?;
    let tree = ask(&mut connection).and_then(|a| parse(&a, &mut sources));
    let _ = connection.call("trace", b"off");
    let tree = tree?;
    let rows: Vec<(usize, &Part)> = if all { tree.parts.iter().map(|p| (p.depth, p)).collect() } else { tree.own() };
    if ui::json() {
        let rows: Vec<_> = rows.iter().map(|(depth, p)| json!({
            "depth": depth, "id": p.id, "name": p.name, "file": p.site.as_ref().map(|s| &s.path), "line": p.site.as_ref().map(|s| s.line),
            "runs": p.runs, "bounds": p.bounds, "text": p.text })).collect();
        ui::event(json!({ "size": tree.size, "density": tree.density, "tree": rows }));
        return Ok(());
    }
    for (depth, p) in rows {
        let mut line = format!("{}{}", "  ".repeat(depth), p.name);
        if !p.text.is_empty() {
            line += &format!(" \"{}\"", p.text);
        }
        if let Some(s) = &p.site {
            line += &format!("  {}:{}", short(&s.path, &target.app), s.line);
        }
        if let Some([x, y, w, h]) = p.bounds.map(|b| b.map(|v| (v / tree.density).round())) {
            line += &format!("  {w}x{h} at {x},{y}");
        }
        println!("{line}  ran {}x", p.runs);
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::called;

    #[test]
    fn names_calls() {
        assert_eq!(called("    Text(\"a\");", 5), "Text");
        assert_eq!(called("    Text(\"a\");", 9), "Text");
        assert_eq!(called("    kiln::material3::Text(\"a\");", 5), "Text");
        assert_eq!(called("    s.Items(3);", 7), "Items");
        assert_eq!(called("    kiln_m3_button(KILN_HERE, x);", 0), "button");
        assert_eq!(called("    m3::text(\"a\");", 5), "text");
        assert_eq!(called("", 1), "");
    }
}
