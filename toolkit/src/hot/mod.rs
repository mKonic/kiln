//! Hot reload: an edit appears in the running app, which keeps its state.
//!
//! The changed files are compiled and linked for free addresses in the app's process, against
//! everything it already has: its variables stay where they are and only code is new. The app
//! puts the code in place, makes the old functions jump to the new ones and composes again.
//!
//! Some edits cannot be made to a running app, such as a new member in a class that already has
//! objects. `Session::reload` finds those and says why; then the app starts again.
use std::collections::{HashMap, HashSet};
use std::path::{Path, PathBuf};
use std::process::Command;

use anyhow::{Context, Result, bail};
use object::write::{Object as Writer, Symbol, SymbolSection};
use object::{Object, ObjectSection, ObjectSymbol, SectionKind, SymbolFlags, SymbolKind, SymbolScope, SymbolSection as Home};

use crate::cmake::{Abi, Target, Tree};
use crate::env::Android;
use crate::ui;
use connect::Connection;
use lines::Moved;
pub use unit::hash;
use unit::{Unit, of_lambda};

pub mod connect;
mod lines;
mod unit;

/// What one attempt came to.
pub enum Outcome {
    /// Nothing the app runs changed.
    Same,
    Reloaded { files: usize },
    /// The app must start again, and why.
    Restart(String),
}

/// A file's own symbol, or (None) a global one.
type Name = (Option<String>, String);

/// A lambda made once, at the start: its name before the edit and after it.
struct Lasting {
    source: String,
    old: String,
    new: String,
}

/// A function of a changed file.
struct Function {
    source: String,
    local: bool,
    name: String,
}

impl Function {
    fn key(&self, name: &str) -> Name {
        (self.local.then(|| self.source.clone()), name.into())
    }
}

#[derive(Clone)]
struct Known {
    address: u64,
    size: u64,
    kind: SymbolKind,
    weak: bool,
    /// The function starts with room for a jump.
    open: bool,
}

/// The symbols of a linked program.
struct Image {
    symbols: HashMap<Name, Known>,
    imports: Vec<String>,
}

fn plain(name: &str) -> &str {
    name.split('@').next().unwrap_or(name)
}

/// Whether code starts with what -fpatchable-function-entry leaves.
fn has_room(code: &[u8], arm: bool) -> bool {
    if arm {
        const NOP: [u8; 4] = [0x1f, 0x20, 0x03, 0xd5];
        const BTI: [u8; 4] = [0x5f, 0x24, 0x03, 0xd5];
        return code.starts_with(&NOP) || code.starts_with(&BTI) && code[4..].starts_with(&NOP);
    }
    let code = code.strip_prefix(&[0xf3, 0x0f, 0x1e, 0xfa]).unwrap_or(code); // endbr64
    code.starts_with(&[0x90; 5]) || code.starts_with(&[0x0f, 0x1f, 0x44, 0x00])
}

impl Image {
    fn read(path: &Path, bias: impl Fn(&object::File) -> Result<u64>) -> Result<Image> {
        let bytes = std::fs::read(path)?;
        let file = object::File::parse(&*bytes)?;
        let arm = file.architecture() == object::Architecture::Aarch64;
        let bias = bias(&file)?;
        let code: Vec<(u64, &[u8])> = file.sections().filter(|s| s.kind() == SectionKind::Text).filter_map(|s| Some((s.address(), s.data().ok()?))).collect();
        let mut symbols = HashMap::new();
        let mut from = String::new();
        for symbol in file.symbols() {
            let Ok(name) = symbol.name() else { continue };
            if symbol.kind() == SymbolKind::File {
                from = name.into();
                continue;
            }
            let kind = symbol.kind();
            if symbol.is_undefined() || name.is_empty() || !matches!(kind, SymbolKind::Text | SymbolKind::Data | SymbolKind::Unknown) || symbol.section() == Home::Absolute && kind != SymbolKind::Unknown {
                continue;
            }
            let at = symbol.address();
            let open = kind == SymbolKind::Text && code.iter().find(|(a, d)| at >= *a && at < a + d.len() as u64).is_some_and(|(a, d)| has_room(&d[(at - a) as usize..], arm));
            let key = (symbol.is_local().then(|| from.clone()), plain(name).to_string());
            symbols.insert(key, Known { address: at.wrapping_add(bias), size: symbol.size(), kind, weak: symbol.is_weak(), open });
        }
        let mut imports: Vec<String> = file.symbols().chain(file.dynamic_symbols()).filter(|s| s.is_undefined()).filter_map(|s| Some(plain(s.name().ok()?).to_string())).filter(|n| !n.is_empty()).collect();
        imports.sort();
        imports.dedup();
        Ok(Image { symbols, imports })
    }
}

pub fn is_source(path: &Path) -> bool {
    path.extension().is_some_and(|e| ["c", "cc", "cpp", "cxx", "h", "hh", "hpp", "inc", "rs"].iter().any(|x| e == *x))
}

/// An app's source files, to see how an edit moved their lines.
fn sources(dir: &Path) -> HashMap<PathBuf, String> {
    crate::cache::files(dir).into_iter()
        .filter(|p| is_source(p) && !p.starts_with(dir.join("build")))
        .filter_map(|p| Some((p.clone(), std::fs::read_to_string(p).ok()?))).collect()
}

pub struct Session {
    app: PathBuf,
    /// Copies of the object files the app runs, and the patches.
    dir: PathBuf,
    objects: Vec<PathBuf>,
    /// The file the app runs.
    program: PathBuf,
    linker: PathBuf,
    archives: Vec<PathBuf>,
    /// Cargo's library, for an app in Rust, and its content's hash.
    rust: Option<(PathBuf, u64)>,
    connection: Connection,
    symbols: HashMap<Name, Known>,
    /// Where each function's code is, oldest first: every copy must jump to the newest.
    copies: HashMap<Name, Vec<u64>>,
    imports: HashMap<String, (bool, u64)>,
    units: HashMap<PathBuf, Unit>,
    sources: HashMap<PathBuf, String>,
    next: u64,
    end: u64,
    round: u32,
}

const PAGE: u64 = 16384;

impl Session {
    pub fn start(tree: &Tree, app: &Path, program: &Path, tools: Tools, mut connection: Connection) -> Result<Session> {
        let inputs = tree.inputs(program)?;
        let dir = program.parent().context("no folder")?.join("hot");
        crate::cache::fresh(&dir)?;
        let hello = connection.call("hello", b"")?;
        let [start, next, end] = hello.split(' ').map(|a| u64::from_str_radix(a, 16)).collect::<Result<Vec<_>, _>>()?[..] else { bail!("an app of another version of kiln") };
        let image = Image::read(program, |file| {
            let main = file.symbols().find(|s| s.name() == Ok("kiln_main")).context("the app has no kiln_main")?;
            Ok(start.wrapping_sub(main.address()))
        })?;
        let copies = image.symbols.iter().filter(|(_, k)| k.open).map(|(n, k)| (n.clone(), vec![k.address])).collect();
        let objects: Vec<PathBuf> = inputs.iter().filter(|p| p.extension().is_some_and(|e| e == "o")).cloned().collect();
        let cargo = tree.dir.join("cargo");
        let rust = inputs.iter().find(|p| p.starts_with(&cargo)).map(|p| Ok::<_, std::io::Error>((p.clone(), unit::hash(&std::fs::read(p)?)))).transpose()?;
        let mut session = Session {
            app: app.to_path_buf(), dir, program: program.into(), linker: tools.linker, connection,
            archives: inputs.into_iter().filter(|p| p.extension().is_some_and(|e| e == "a")).chain(tools.archives).collect(),
            symbols: image.symbols, copies, imports: HashMap::new(), units: HashMap::new(), sources: sources(app),
            next, end, round: 0, objects, rust,
        };
        session.resolve(image.imports)?;
        for object in &session.objects {
            std::fs::copy(object, session.kept(object))?;
        }
        Ok(session)
    }

    /// Compiles the headers of the app's files, so that edits need not. In the background: the
    /// first edit may come before, and just takes longer.
    pub fn precompile(&self, tree: &Path) {
        let (dir, program) = (tree.to_path_buf(), self.program.clone());
        std::thread::spawn(move || {
            static ONE: std::sync::Mutex<()> = std::sync::Mutex::new(());
            let _one = ONE.lock();
            let target = program.strip_prefix(&dir).unwrap_or(&program).to_path_buf();
            let Ok(text) = ui::output(Command::new("ninja").arg("-C").arg(&dir).args(["-t", "commands"]).arg(target)) else { return };
            for line in text.lines().filter(|l| l.contains(" compile -- ")) {
                let _ = Command::new("sh").args(["-c", line]).current_dir(&dir).env("KILN_PRECOMPILE", "1").output();
            }
        });
    }

    fn kept(&self, object: &Path) -> PathBuf {
        self.dir.join(format!("{:016x}.o", unit::hash(object)))
    }

    /// Asks the app where the libraries it uses have these.
    fn resolve(&mut self, names: Vec<String>) -> Result<()> {
        let answer = self.connection.call("resolve", names.join("\n").as_bytes())?;
        for (name, line) in names.into_iter().zip(answer.lines()) {
            if let Some((kind, address)) = line.split_once(' ') {
                self.imports.insert(name, (kind == "f", u64::from_str_radix(address, 16)?));
            }
        }
        Ok(())
    }

    /// Compiles what changed and puts it in the running app.
    pub fn reload(&mut self, tree: &Tree) -> Result<Outcome> {
        if let Some((library, before)) = &self.rust {
            tree.build(&[&library.strip_prefix(&tree.dir).unwrap_or(library).display().to_string()])?;
            if unit::hash(&std::fs::read(library)?) != *before {
                return Ok(Outcome::Restart("the Rust code changed".into()));
            }
        }
        let objects: Vec<String> = self.objects.iter().map(|o| o.strip_prefix(&tree.dir).unwrap_or(o).display().to_string()).collect();
        tree.build(&objects.iter().map(String::as_str).collect::<Vec<_>>())?;
        let now: Vec<PathBuf> = tree.inputs(&self.program)?.into_iter().filter(|p| p.extension().is_some_and(|e| e == "o")).collect();
        if now != self.objects {
            // A file joined or left the app; a new one's code is all new.
            if self.objects.iter().any(|o| !now.contains(o)) {
                return Ok(Outcome::Restart("a source file was removed".into()));
            }
            let added: Vec<String> = now.iter().filter(|o| !self.objects.contains(o)).map(|o| o.strip_prefix(&tree.dir).unwrap_or(o).display().to_string()).collect();
            tree.build(&added.iter().map(String::as_str).collect::<Vec<_>>())?;
        }
        let mut changed = Vec::new();
        for object in &now {
            if std::fs::read(object)? != std::fs::read(self.kept(object)).unwrap_or_default() {
                changed.push(object.clone());
            }
        }
        if changed.is_empty() {
            return Ok(Outcome::Same);
        }
        let sources = sources(&self.app);
        let moved = self.moved(&sources);

        let app = self.app.canonicalize()?;
        let mut units = Vec::new();
        let mut lasting = Vec::new();
        let mut initializers: Vec<Name> = Vec::new();
        for object in &changed {
            let new = Unit::read(object, &app)?;
            if self.objects.contains(object) {
                if !self.units.contains_key(object) {
                    self.units.insert(object.clone(), Unit::read(&self.kept(object), &app)?);
                }
                let line = |file: &str, line| moved.get(Path::new(file)).map_or(Some(line), |m| lines::line(m, line));
                match self.units[object].compare(&new, line) {
                    Ok(edit) => {
                        let source = Self::source_name(&std::fs::read(object)?)?;
                        lasting.extend(edit.lambdas.into_iter().map(|(old, new)| Lasting { source: source.clone(), old, new }));
                        initializers.extend(edit.initializers.into_iter().map(|i| (Some(source.clone()), i)));
                    }
                    Err(why) => return Ok(Outcome::Restart(why)),
                }
            } else if new.thread_locals {
                return Ok(Outcome::Restart("the new file has thread_local variables".into()));
            } else {
                let source = Self::source_name(&std::fs::read(object)?)?;
                initializers.extend(new.added().initializers.into_iter().map(|i| (Some(source.clone()), i)));
            }
            units.push((object.clone(), new));
        }
        let patch = match self.link(&changed, &lasting, &initializers, &moved)? {
            Ok(patch) => patch,
            Err(why) => return Ok(Outcome::Restart(why)),
        };
        self.connection.call("patch", &patch)?;
        for (object, new) in units {
            std::fs::copy(&object, self.kept(&object))?;
            self.units.insert(object, new);
        }
        self.objects = now;
        self.sources = sources;
        Ok(Outcome::Reloaded { files: changed.len() })
    }

    fn moved(&self, sources: &HashMap<PathBuf, String>) -> HashMap<PathBuf, Vec<Moved>> {
        self.sources.iter().filter_map(|(path, old)| {
            let m = lines::moved(old, sources.get(path).map_or("", String::as_str));
            // Rust's file names start at the package.
            let name = if path.extension().is_some_and(|e| e == "rs") { path.strip_prefix(&self.app).unwrap_or(path) } else { path };
            (!m.is_empty()).then(|| (name.to_path_buf(), m))
        }).collect()
    }

    /// Before the app starts again: it keeps its state for then.
    pub fn save(&mut self) -> Result<()> {
        let moved = self.moved(&sources(&self.app));
        self.connection.call("save", &moves(&moved)).map(drop)
    }

    /// Gives a device's app its new library, for its next start.
    pub fn library(&mut self, name: &str, file: &Path) -> Result<()> {
        let mut argument = format!("{name}\n").into_bytes();
        argument.extend(std::fs::read(file)?);
        self.connection.call("library", &argument).map(drop)
    }

    /// The file an object's own symbols are listed under.
    fn source_name(data: &[u8]) -> Result<String> {
        let file = object::File::parse(data)?;
        Ok(file.symbols().find(|s| s.kind() == SymbolKind::File).and_then(|s| s.name().ok()).unwrap_or_default().to_string())
    }

    fn link(&mut self, changed: &[PathBuf], lasting: &[Lasting], initializers: &[Name], moved: &HashMap<PathBuf, Vec<Moved>>) -> Result<Result<Vec<u8>, String>> {
        self.round += 1;
        let mut inputs = Vec::new();
        let mut functions: Vec<Function> = Vec::new(); // what the changed files define
        let mut undefined = HashSet::new();
        let mut architecture = object::Architecture::X86_64;
        for (i, object) in changed.iter().enumerate() {
            let mut data = std::fs::read(object)?;
            let source = Self::source_name(&data)?;
            {
                let file = object::File::parse(&*data)?;
                architecture = file.architecture();
                for s in file.symbols() {
                    let Ok(name) = s.name() else { continue };
                    if s.is_undefined() {
                        undefined.insert(name.to_string());
                    } else if s.kind() == SymbolKind::Text {
                        functions.push(Function { source: source.clone(), local: s.is_local(), name: name.into() });
                    }
                }
            }
            unit::attach(&mut data, |name, size| {
                if of_lambda(name) {
                    return None;
                }
                let known = self.symbols.get(&(Some(source.clone()), name.to_string())).or_else(|| self.symbols.get(&(None, name.to_string())))?;
                (known.kind == SymbolKind::Data && known.size == size).then_some(known.address)
            })?;
            let path = self.dir.join(format!("changed{i}.o"));
            std::fs::write(&path, data)?;
            inputs.push(path);
        }
        // Whatever the app has not used so far may still be in the system's libraries.
        let unknown: Vec<String> = undefined.into_iter().filter(|n| !self.imports.contains_key(n) && !self.symbols.contains_key(&(None, n.clone()))).collect();
        if !unknown.is_empty() {
            self.resolve(unknown)?;
        }
        let first = self.dir.join("first.o");
        let known = self.dir.join("known.o");
        // Type names and kiln's own inline functions: the ones the app has, before any copy in the
        // changed files. A type is then the same type.
        self.write_symbols(&first, architecture, false, |name, k| k.weak && (k.kind == SymbolKind::Data && !name.starts_with("_ZTV") || k.kind == SymbolKind::Text && !k.open))?;
        let out = self.dir.join(format!("patch{}.elf", self.round));
        loop {
            self.write_symbols(&known, architecture, true, |_, _| true)?;
            let mut command = Command::new(&self.linker);
            command.args(["-static", "-no-pie", "--no-dynamic-linker", "--no-demangle", "-e", "0", "--eh-frame-hdr", "-z", "separate-loadable-segments"])
                .arg("-z").arg(format!("max-page-size={PAGE}")).arg(format!("--image-base={:#x}", self.next)).arg("-o").arg(&out)
                .arg(&first).args(&inputs).arg(&known).arg("--start-group").args(&self.archives).arg("--end-group");
            let Err(e) = ui::output(&mut command) else { break };
            // Parts of kiln the app had not used so far may need more of the system's libraries.
            let text = e.to_string();
            let missing: Vec<String> = text.lines().filter_map(|l| l.split_once("undefined symbol: ")).map(|(_, n)| n.trim().to_string()).collect();
            if missing.is_empty() {
                return Err(e);
            }
            self.resolve(missing.clone())?;
            if let Some(name) = missing.iter().find(|n| !self.imports.contains_key(*n)) {
                return Ok(Err(format!("the running app has no {name}")));
            }
        }
        let data = std::fs::read(&out)?;
        self.patch(&data, &out, &functions, lasting, initializers, moved)
    }

    /// An object file with the addresses of what the app has.
    fn write_symbols(&self, path: &Path, architecture: object::Architecture, imports: bool, wanted: impl Fn(&str, &Known) -> bool) -> Result<()> {
        let mut out = Writer::new(object::BinaryFormat::Elf, architecture, object::Endianness::Little);
        let add = |out: &mut Writer, name: &str, value: u64, section: SymbolSection, kind| {
            out.add_symbol(Symbol { name: name.as_bytes().to_vec(), value, size: 0, kind, scope: SymbolScope::Dynamic, weak: true, section, flags: SymbolFlags::None })
        };
        for ((file, name), known) in &self.symbols {
            if file.is_none() && !of_lambda(name) && wanted(name, known) {
                add(&mut out, name, known.address, SymbolSection::Absolute, SymbolKind::Data);
            }
        }
        if imports {
            // The system's libraries can be further away than a call reaches.
            let text = out.section_id(object::write::StandardSection::Text);
            for (name, (function, address)) in &self.imports {
                if self.symbols.contains_key(&(None, name.clone())) {
                    continue;
                }
                if *function {
                    let mut code = if architecture == object::Architecture::Aarch64 {
                        vec![0x50, 0x00, 0x00, 0x58, 0x00, 0x02, 0x1f, 0xd6] // ldr x16, #8; br x16
                    } else {
                        vec![0xff, 0x25, 0x02, 0x00, 0x00, 0x00, 0x90, 0x90] // jmp *2(%rip)
                    };
                    code.extend(address.to_le_bytes());
                    let at = out.append_section_data(text, &code, 16);
                    add(&mut out, name, at, SymbolSection::Section(text), SymbolKind::Text);
                } else {
                    add(&mut out, name, *address, SymbolSection::Absolute, SymbolKind::Data);
                }
            }
        }
        std::fs::write(path, out.write()?).map_err(Into::into)
    }

    /// What the app needs of a linked patch (Patch.cpp reads it).
    fn patch(&mut self, data: &[u8], path: &Path, functions: &[Function], lasting: &[Lasting], initializers: &[Name], moved: &HashMap<PathBuf, Vec<Moved>>) -> Result<Result<Vec<u8>, String>> {
        use object::read::elf::{FileHeader, ProgramHeader};
        let e = object::Endianness::Little;
        let header = object::elf::FileHeader64::<object::Endianness>::parse(data)?;
        let mut out = Vec::new();
        let mut segments = Vec::new();
        for p in header.program_headers(e, data)? {
            match p.p_type(e) {
                object::elf::PT_LOAD if p.p_memsz(e) > 0 => segments.push(p),
                object::elf::PT_TLS => return Ok(Err("the new code has thread_local variables".into())),
                _ => {}
            }
        }
        let end = segments.iter().map(|p| p.p_vaddr(e) + p.p_memsz(e)).max().unwrap_or(self.next).next_multiple_of(PAGE);
        if end > self.end {
            return Ok(Err("the running app has no room for more changes".into()));
        }
        out.extend((segments.len() as u32).to_le_bytes());
        for p in segments {
            let bytes = p.data(e, data).ok().context("a damaged patch")?;
            out.extend(p.p_vaddr(e).to_le_bytes());
            out.extend(p.p_memsz(e).to_le_bytes());
            out.extend(p.p_flags(e).0.to_le_bytes());
            out.extend((bytes.len() as u32).to_le_bytes());
            out.extend(bytes);
        }
        let file = object::File::parse(data)?;
        let frames = file.section_by_name(".eh_frame").map_or((0, 0), |s| (s.address(), s.size()));
        out.extend(frames.0.to_le_bytes());
        out.extend(frames.1.to_le_bytes());
        let image = Image::read(path, |_| Ok(0))?;
        // Parts of kiln the app had not used so far, then the new variables in the app's files.
        let mut starts: Vec<u64> = match file.section_by_name(".init_array") {
            Some(s) => s.data()?.as_chunks::<8>().0.iter().map(|c| u64::from_le_bytes(*c)).filter(|a| *a != 0).collect(),
            None => Vec::new(),
        };
        starts.extend(initializers.iter().filter_map(|i| Some(image.symbols.get(i)?.address)));
        out.extend((starts.len() as u32).to_le_bytes());
        starts.iter().for_each(|s| out.extend(s.to_le_bytes()));

        let mut jumps: Vec<(u64, u64)> = Vec::new();
        let inside = |k: &&Known| k.address >= self.next && k.address < end;
        let renamed: HashMap<(&str, &str), &str> = lasting.iter().map(|l| ((l.source.as_str(), l.new.as_str()), l.old.as_str())).collect();
        // Each function's copies, under its new name. Other lambdas have none to redirect: what
        // made them runs again and makes new ones.
        let mut copies: Vec<(Name, Vec<u64>)> = Vec::new();
        for f in functions {
            let old = if of_lambda(&f.name) { renamed.get(&(f.source.as_str(), f.name.as_str())).map(|old| f.key(old)) } else { Some(f.key(&f.name)) };
            let Some(new) = image.symbols.get(&f.key(&f.name)).filter(inside) else { continue };
            let mut all = old.and_then(|old| self.copies.get(&old)).cloned().unwrap_or_default();
            jumps.extend(all.iter().map(|at| (*at, new.address)));
            if new.open {
                all.push(new.address);
            }
            copies.push((f.key(&f.name), all));
        }
        jumps.sort();
        jumps.dedup();
        out.extend((jumps.len() as u32).to_le_bytes());
        for (at, to) in &jumps {
            out.extend(at.to_le_bytes());
            out.extend(to.to_le_bytes());
        }
        out.extend(moves(moved));

        // The next patch sees this one's code as the app's.
        self.copies.extend(copies);
        self.symbols.extend(image.symbols.iter().filter(|(_, k)| inside(k)).map(|(n, k)| (n.clone(), k.clone())));
        self.next = end;
        Ok(Ok(out))
    }
}

/// How the source's lines moved, as the app reads it.
fn moves(moved: &HashMap<PathBuf, Vec<Moved>>) -> Vec<u8> {
    let mut out = (moved.len() as u32).to_le_bytes().to_vec();
    for (path, lines) in moved {
        let path = path.display().to_string();
        out.extend((path.len() as u32).to_le_bytes());
        out.extend(path.as_bytes());
        out.extend((lines.len() as u32).to_le_bytes());
        for m in lines {
            [m.old, m.new, m.same, m.rest].iter().for_each(|v| out.extend(v.to_le_bytes()));
            out.extend(m.delta.to_le_bytes());
        }
    }
    out
}

/// What patches are linked with.
pub struct Tools {
    linker: PathBuf,
    /// The C++ library, where the app has a copy of its own, and the compiler's: the functions
    /// its code calls for atomics and wide numbers, which an app does not export.
    archives: Vec<PathBuf>,
}

fn compiler_library(compiler: &mut Command) -> Result<PathBuf> {
    Ok(ui::output(compiler.arg("-print-libgcc-file-name"))?.trim().into())
}

impl Tools {
    pub fn find(target: Target) -> Result<Tools> {
        match target {
            Target::Android { abi, .. } => {
                let android = Android::find()?;
                let triple = match abi {
                    Abi::Arm64 => "aarch64-linux-android",
                    Abi::X86_64 => "x86_64-linux-android",
                };
                let libraries = android.ndk.join("toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib").join(triple);
                let mut archives = vec![libraries.join("libc++_static.a"), libraries.join("libc++abi.a")];
                archives.push(compiler_library(Command::new(android.llvm("clang++")).arg(format!("--target={triple}")))?);
                Ok(Tools { linker: android.llvm("ld.lld"), archives })
            }
            Target::Desktop => {
                let found = std::env::var_os("PATH").and_then(|p| std::env::split_paths(&p).map(|d| d.join("ld.lld")).find(|p| p.exists()));
                Ok(Tools { linker: found.context("it needs LLVM's linker, ld.lld")?, archives: vec![compiler_library(&mut Command::new("clang++"))?] })
            }
        }
    }
}
