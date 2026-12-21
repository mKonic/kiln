//! What an object file holds that hot reload must know: which functions changed, how the app's
//! types are laid out, and where its lambdas come from.
use std::borrow::Cow;
use std::collections::HashMap;
use std::collections::hash_map::DefaultHasher;
use std::hash::{Hash, Hasher};
use std::path::Path;

use anyhow::{Context, Result, bail};
use gimli::{AttributeValue, DwTag, Reader as _};
use object::{Object, ObjectSection, ObjectSymbol, RelocationTarget, SectionIndex, SymbolKind};

pub fn hash(value: &(impl Hash + ?Sized)) -> u64 {
    let mut h = DefaultHasher::new();
    value.hash(&mut h);
    h.finish()
}

/// Whether a mangled name is a lambda's or belongs to one. Their numbers follow their order in the
/// file, so the same name can mean another lambda after an edit.
pub fn of_lambda(name: &str) -> bool {
    name.contains("$_") || name.contains("Ul")
}

/// The name without lambda numbers: Counter()::$_3 and Counter()::$_4 compare equal.
fn unnumbered(name: &str) -> String {
    if !of_lambda(name) {
        return name.into();
    }
    let mut out = String::with_capacity(name.len());
    let mut rest = name;
    while let Some(i) = rest.find(['$', 'E']) {
        let (before, at) = rest.split_at(i);
        out.push_str(before);
        let (mark, after) = if at.starts_with("$_") { at.split_at(2) } else { at.split_at(1) };
        out.push_str(mark);
        let digits = after.bytes().take_while(u8::is_ascii_digit).count();
        let numbered = mark == "$_" || after[digits..].starts_with('_');
        rest = if numbered { &after[digits..] } else { after };
    }
    out + rest
}

/// Clang makes one of these for each global variable whose first value is computed.
fn is_initializer(name: &str) -> bool {
    name.starts_with("__cxx_global_var_init")
}

/// The last word of a mangled name: _ZN3appL6g_textE is g_text.
fn readable(name: &str) -> &str {
    let mut best = name;
    let mut rest = name;
    while let Some(i) = rest.find(|c: char| c.is_ascii_digit()) {
        rest = &rest[i..];
        let digits = rest.bytes().take_while(u8::is_ascii_digit).count();
        let length: usize = rest[..digits].parse().unwrap_or(0);
        rest = &rest[digits..];
        if let Some(word) = rest.get(..length).filter(|w| !w.is_empty()) {
            (best, rest) = (word, &rest[length..]);
        }
    }
    best
}

/// Lambdas nothing composes again: made by kiln_main or by a variable's initializer.
fn lasting_lambda(name: &str) -> bool {
    of_lambda(name) && (name.contains("Z9kiln_mainE") || !name[2.min(name.len())..].contains('Z') && !name.starts_with("_ZZ"))
}

#[derive(Debug, Clone, PartialEq)]
pub struct Lambda {
    pub file: String,
    pub line: u32,
    pub captures: u64,
}

struct Initializer {
    function: String,
    code: u64,
    /// The file's variables it names.
    variables: Vec<String>,
}

/// What an edit asks of the running app.
#[derive(Default)]
pub struct Edit {
    /// Lambdas made once, at the start, whose code changed: old name, new name.
    pub lambdas: Vec<(String, String)>,
    /// Functions that set new variables' first values.
    pub initializers: Vec<String>,
}

#[derive(Default)]
pub struct Unit {
    /// Function name -> what its code is, apart from where it and what it refers to are.
    pub functions: HashMap<String, u64>,
    pub lambdas: HashMap<String, Lambda>,
    /// The app's types: qualified name -> size and members.
    pub layouts: HashMap<String, u64>,
    pub vtables: HashMap<String, u64>,
    /// The file's variables -> their first values, where those are constant.
    variables: HashMap<String, u64>,
    /// What computes variables' first values.
    initializers: Vec<Initializer>,
    pub thread_locals: bool,
}

impl Unit {
    pub fn read(path: &Path, app: &Path) -> Result<Unit> {
        let data = std::fs::read(path).with_context(|| format!("no {}", path.display()))?;
        let file = object::File::parse(&*data)?;
        let mut unit = Unit::default();
        for symbol in file.symbols() {
            let (Ok(name), Some(section)) = (symbol.name(), symbol.section_index()) else { continue };
            match symbol.kind() {
                SymbolKind::Text => {
                    let (code, variables) = code_hash(&file, section)?;
                    if is_initializer(name) {
                        unit.initializers.push(Initializer { function: name.into(), code, variables });
                    }
                    unit.functions.insert(name.into(), code);
                }
                SymbolKind::Data if is_variable(&file.section_by_index(section)?) && !name.starts_with("_ZGV") => {
                    unit.variables.insert(name.into(), code_hash(&file, section)?.0);
                }
                SymbolKind::Tls => unit.thread_locals = true,
                SymbolKind::Data if name.starts_with("_ZTV") && !of_lambda(name) => {
                    unit.vtables.insert(name.into(), symbol.size());
                }
                _ => {}
            }
        }
        unit.read_types(&file, &app.display().to_string())?;
        Ok(unit)
    }

    /// What to do in a file the app did not have: set all its variables.
    pub fn added(&self) -> Edit {
        Edit { lambdas: Vec::new(), initializers: self.initializers.iter().map(|i| i.function.clone()).collect() }
    }

    /// Compares an edit with what runs. An error is why the app must start again.
    pub fn compare(&self, new: &Unit, line: impl Fn(&str, u32) -> Option<u32>) -> Result<Edit, String> {
        if new.thread_locals {
            return Err("the file has thread_local variables".into());
        }
        for (name, layout) in &self.layouts {
            if new.layouts.get(name).is_some_and(|l| l != layout) {
                return Err(format!("the members of {name} changed"));
            }
        }
        if self.vtables.iter().any(|(name, size)| new.vtables.get(name).is_some_and(|s| s != size)) {
            return Err("a class's virtual functions changed".into());
        }
        let fixed = |unit: &Unit, wanted: &dyn Fn(&str) -> bool| {
            let mut all: Vec<_> = unit.functions.iter().filter(|(n, _)| wanted(n) && !of_lambda(n)).map(|(_, h)| *h).collect();
            all.sort();
            all
        };
        let first_value = |name: &str| format!("the first value of {} changed", readable(name));
        // A lambda's own variables have no lasting name.
        if let Some((name, _)) = self.variables.iter().find(|(n, value)| !of_lambda(n) && new.variables.get(*n).is_some_and(|v| v != *value)) {
            return Err(first_value(name));
        }
        // Each variable the app has keeps its value; what set it must still be what would.
        for old in &self.initializers {
            if !new.initializers.iter().any(|i| i.code == old.code) && old.variables.iter().any(|v| new.variables.contains_key(v)) {
                return Err(first_value(old.variables.first().map_or("a global", String::as_str)));
            }
        }
        let mut initializers = Vec::new();
        for i in new.initializers.iter().filter(|i| !self.initializers.iter().any(|old| old.code == i.code)) {
            if i.variables.iter().any(|v| !self.variables.contains_key(v)) {
                initializers.push(i.function.clone());
            } else {
                return Err(first_value(i.variables.first().map_or("a global", String::as_str)));
            }
        }
        if fixed(self, &|n| n == "kiln_main") != fixed(new, &|n| n == "kiln_main") {
            return Err("kiln_main changed".into());
        }
        let mut pairs = Vec::new();
        for (name, code) in self.functions.iter().filter(|(n, _)| lasting_lambda(n)) {
            let Some(lambda) = self.lambdas.get(name) else { continue }; // a wrapper around one
            let place = line(&lambda.file, lambda.line);
            let mut same = new.lambdas.iter().filter(|(n, l)| place == Some(l.line) && l.file == lambda.file && l.captures == lambda.captures && new.functions.contains_key(*n));
            match (same.next(), same.next()) {
                (Some((found, _)), None) => pairs.push((name.clone(), found.clone())),
                // Not told apart, or gone. That matters only if it was edited.
                _ if new.functions.iter().any(|(n, h)| lasting_lambda(n) && h == code) => {}
                _ => return Err("a function that only runs at the start changed".into()),
            }
        }
        Ok(Edit { lambdas: pairs, initializers })
    }
}

fn is_variable(section: &object::Section) -> bool {
    let object::SectionFlags::Elf { sh_flags, .. } = section.flags() else { return false };
    sh_flags.0 & object::elf::SHF_WRITE.0 != 0 && !section.name().is_ok_and(|n| n.starts_with(".data.rel.ro") || n.starts_with(".init_array") || n.starts_with(".fini_array"))
}

/// A function's code and what it refers to: names for what has one, contents for strings and
/// constants. Source locations differ after every edit above, so those are left out.
/// Also returns the variables it names.
fn code_hash(file: &object::File, index: SectionIndex) -> Result<(u64, Vec<String>)> {
    let section = file.section_by_index(index)?;
    let mut variables = Vec::new();
    let mut h = DefaultHasher::new();
    section.data()?.hash(&mut h);
    let arm = file.architecture() == object::Architecture::Aarch64;
    for (offset, relocation) in section.relocations() {
        (offset, format!("{:?}", relocation.flags())).hash(&mut h);
        let RelocationTarget::Symbol(target) = relocation.target() else { continue };
        let symbol = file.symbol_by_index(target)?;
        let home = symbol.section_index().and_then(|i| file.section_by_index(i).ok());
        let place = home.as_ref().and_then(|s| s.name().ok()).unwrap_or_default();
        let name = symbol.name().unwrap_or_default();
        if let Some(home) = home.as_ref().filter(|_| place.starts_with(".rodata")) {
            // x86-64 counts from the end of the 4 bytes it fills in.
            let at = symbol.address() as i64 + relocation.addend() + if arm || relocation.size() == 64 { 0 } else { 4 };
            let data = home.data()?;
            let data = data.get(at.max(0) as usize..).unwrap_or(data);
            if place.contains(".str") {
                data.split(|b| *b == 0).next().hash(&mut h);
            } else {
                // Small constants share a section, .rodata.cst8 for those of 8 bytes; others have their own.
                let shared = place.rsplit_once(".cst").and_then(|(_, n)| n.parse().ok());
                let size = shared.unwrap_or(if symbol.size() > 0 { symbol.size() as usize } else { data.len() });
                data[..data.len().min(size)].hash(&mut h);
            }
        } else if !place.starts_with(".data.rel.ro") {
            if let Some(home) = home.as_ref().filter(|h| is_variable(h)) {
                // One variable to a section: a reference to the section is one to it.
                let found = file.symbols().find(|s| s.section_index() == Some(home.index()) && s.kind() == SymbolKind::Data);
                if let Some(v) = found.and_then(|s| s.name().ok()).filter(|n| !n.starts_with("_ZGV")) {
                    variables.push(v.to_string());
                }
            }
            if name.is_empty() || symbol.kind() == SymbolKind::Section { unnumbered(place).hash(&mut h) } else { unnumbered(name).hash(&mut h) }
        }
    }
    Ok((h.finish(), variables))
}

// --- DWARF --------------------------------------------------------------------------------

#[derive(Clone, Copy, Debug)]
struct Relocations<'a>(&'a HashMap<usize, u64>);
impl gimli::Relocate for Relocations<'_> {
    fn relocate_address(&self, offset: usize, value: u64) -> gimli::Result<u64> {
        Ok(self.0.get(&offset).copied().unwrap_or(value))
    }
    fn relocate_offset(&self, offset: usize, value: usize) -> gimli::Result<usize> {
        Ok(self.0.get(&offset).map_or(value, |v| *v as usize))
    }
}
type Reader<'a> = gimli::RelocateReader<gimli::EndianSlice<'a, gimli::LittleEndian>, Relocations<'a>>;
type Unit_<'a> = gimli::Unit<Reader<'a>>;
type Entry<'b, 'a> = gimli::DebuggingInformationEntry<'b, 'b, Reader<'a>>;

/// A struct being read: its members come as its children.
struct Open {
    depth: isize,
    name: Option<String>,
    app_type: bool,
    file: String,
    line: u32,
    members: Vec<String>,
    lambdas: Vec<String>,
}

impl Unit {
    fn read_types(&mut self, file: &object::File, app: &str) -> Result<()> {
        type Section<'a> = (Cow<'a, [u8]>, HashMap<usize, u64>);
        let sections: HashMap<String, Section> = file.sections().filter_map(|s| {
            let name = s.name().ok().filter(|n| n.starts_with(".debug_"))?.to_string();
            let mut map = HashMap::new();
            for (offset, r) in s.relocations() {
                if let RelocationTarget::Symbol(i) = r.target() {
                    let base = file.symbol_by_index(i).map(|s| s.address()).unwrap_or(0);
                    map.insert(offset as usize, base.wrapping_add_signed(r.addend()));
                }
            }
            Some((name, (s.uncompressed_data().ok()?, map)))
        }).collect();
        let empty = HashMap::new();
        let dwarf = gimli::Dwarf::load(|id| -> gimli::Result<Reader> {
            let (data, map) = sections.get(id.name()).map_or((&[][..], &empty), |(d, m)| (&**d, m));
            Ok(gimli::RelocateReader::new(gimli::EndianSlice::new(data, gimli::LittleEndian), Relocations(map)))
        })?;
        let mut units = dwarf.units();
        while let Some(header) = units.next()? {
            let unit = dwarf.unit(header)?;
            self.read_unit(&dwarf, &unit, app)?;
        }
        Ok(())
    }

    fn read_unit(&mut self, dwarf: &gimli::Dwarf<Reader>, unit: &Unit_, app: &str) -> Result<()> {
        let files = file_names(dwarf, unit)?;
        let text = |value: Option<AttributeValue<Reader>>| -> Option<String> { Some(dwarf.attr_string(unit, value?).ok()?.to_string_lossy().ok()?.into_owned()) };
        let number = |value: Option<AttributeValue<Reader>>| value.and_then(|v| v.udata_value());
        let mut names: Vec<(isize, String)> = Vec::new();
        let mut open: Vec<Open> = Vec::new();
        let mut depth = 0;
        let mut entries = unit.entries();
        while let Some((delta, entry)) = entries.next_dfs()? {
            depth += delta;
            while open.last().is_some_and(|o| o.depth >= depth) {
                let done = open.pop().unwrap();
                self.finish(done);
            }
            while names.last().is_some_and(|n| n.0 >= depth) {
                names.pop();
            }
            match entry.tag() {
                gimli::DW_TAG_structure_type | gimli::DW_TAG_class_type | gimli::DW_TAG_union_type => {
                    let place = number(entry.attr_value(gimli::DW_AT_decl_file)?).and_then(|i| files.get(i as usize)).cloned().unwrap_or_default();
                    let name = text(entry.attr_value(gimli::DW_AT_name)?).filter(|n| !n.starts_with('<'));
                    let mine = place.starts_with(app);
                    if mine && entry.attr_value(gimli::DW_AT_declaration)?.is_none() {
                        let full = name.as_ref().map(|n| names.iter().map(|(_, n)| n.as_str()).chain([n.as_str()]).collect::<Vec<_>>().join("::"));
                        open.push(Open { depth, name: full, app_type: true, file: place, line: number(entry.attr_value(gimli::DW_AT_decl_line)?).unwrap_or(0) as u32,
                            members: vec![format!("{:?}", number(entry.attr_value(gimli::DW_AT_byte_size)?))], lambdas: Vec::new() });
                    }
                    names.push((depth, name.unwrap_or_else(|| "?".into())));
                }
                gimli::DW_TAG_namespace | gimli::DW_TAG_subprogram => {
                    if entry.tag() == gimli::DW_TAG_subprogram && let Some(top) = open.last_mut().filter(|o| o.depth == depth - 1)
                        && let Some(linkage) = text(entry.attr_value(gimli::DW_AT_linkage_name)?) {
                        top.lambdas.push(linkage);
                    }
                    names.push((depth, text(entry.attr_value(gimli::DW_AT_name)?).unwrap_or_default()));
                }
                gimli::DW_TAG_member | gimli::DW_TAG_inheritance => {
                    if let Some(top) = open.last_mut().filter(|o| o.depth == depth - 1 && o.app_type)
                        && let Some(at) = number(entry.attr_value(gimli::DW_AT_data_member_location)?).or(entry.attr_value(gimli::DW_AT_external)?.is_none().then_some(0)) {
                        let kind = type_name(dwarf, unit, entry, 0)?;
                        top.members.push(format!("{}@{at}:{kind}", text(entry.attr_value(gimli::DW_AT_name)?).unwrap_or_default()));
                    }
                }
                _ => {}
            }
        }
        while let Some(done) = open.pop() {
            self.finish(done);
        }
        Ok(())
    }

    fn finish(&mut self, done: Open) {
        let members = hash(&done.members);
        match done.name {
            Some(name) => drop(self.layouts.insert(name, members)),
            None => self.lambdas.extend(done.lambdas.into_iter().map(|l| (l, Lambda { file: done.file.clone(), line: done.line, captures: members }))),
        }
    }
}

/// The unit's source files, absolute, by their DWARF number.
fn file_names(dwarf: &gimli::Dwarf<Reader>, unit: &Unit_) -> Result<Vec<String>> {
    let Some(program) = &unit.line_program else { return Ok(Vec::new()) };
    let header = program.header();
    let text = |v| -> Result<String> { Ok(dwarf.attr_string(unit, v)?.to_string_lossy()?.into_owned()) };
    let home = unit.comp_dir.as_ref().map(|d| d.to_string_lossy().map(|s| s.into_owned())).transpose()?.unwrap_or_default();
    let mut out = Vec::new();
    if header.version() < 5 {
        out.push(String::new()); // numbered from 1
    }
    for f in header.file_names() {
        let mut path = Path::new(&home).to_path_buf();
        if let Some(d) = f.directory(header) {
            path.push(text(d)?);
        }
        path.push(text(f.path_name())?);
        out.push(path.display().to_string());
    }
    Ok(out)
}

fn type_name(dwarf: &gimli::Dwarf<Reader>, unit: &Unit_, entry: &Entry, level: usize) -> Result<String> {
    let Some(AttributeValue::UnitRef(at)) = entry.attr_value(gimli::DW_AT_type)? else { return Ok("void".into()) };
    let of = unit.entry(at)?;
    if let Some(name) = of.attr_value(gimli::DW_AT_name)? {
        return Ok(dwarf.attr_string(unit, name)?.to_string_lossy()?.into_owned());
    }
    let tag: DwTag = of.tag();
    let wraps = matches!(tag, gimli::DW_TAG_pointer_type | gimli::DW_TAG_reference_type | gimli::DW_TAG_rvalue_reference_type | gimli::DW_TAG_const_type | gimli::DW_TAG_volatile_type | gimli::DW_TAG_array_type);
    if wraps && level < 6 {
        return Ok(format!("{tag} {}", type_name(dwarf, unit, &of, level + 1)?));
    }
    Ok(format!("{tag} {:?}", of.attr_value(gimli::DW_AT_byte_size)?.and_then(|v| v.udata_value())))
}

/// Takes the running app's variables out of an object file: the sections that hold them become
/// their addresses. `find` gives a variable's address by name and size. Its initializers do not
/// run by themselves.
pub fn attach(data: &mut [u8], find: impl Fn(&str, u64) -> Option<u64>) -> Result<()> {
    let mut at: HashMap<usize, u64> = HashMap::new();
    let (table, count, headers) = {
        let file = object::File::parse(&*data)?;
        for symbol in file.symbols().filter(|s| s.kind() == SymbolKind::Data) {
            let Some(index) = symbol.section_index() else { continue };
            let section = file.section_by_index(index)?;
            let Some(address) = symbol.name().ok().filter(|_| is_variable(&section)).and_then(|n| find(n, symbol.size())) else { continue };
            let base = address - symbol.address();
            if at.insert(index.0, base).is_some_and(|b| b != base) {
                bail!("variables share a section (-fdata-sections is missing)");
            }
        }
        let table = file.section_by_name(".symtab").and_then(|s| s.file_range()).context("no symbols")?;
        let inits: Vec<usize> = file.sections().filter(|s| s.name().is_ok_and(|n| n.starts_with(".init_array"))).map(|s| s.index().0).collect();
        (table.0 as usize, table.1 as usize / 24, inits)
    };
    let sections = u64::from_le_bytes(data[0x28..0x30].try_into()?) as usize;
    for index in headers {
        let header = sections + 64 * index;
        data[header + 4..header + 8].copy_from_slice(&1u32.to_le_bytes()); // plain data,
        data[header + 8..header + 16].fill(0); // not loaded
    }
    for entry in (0..count).map(|i| table + 24 * i) {
        let index = u16::from_le_bytes(data[entry + 6..entry + 8].try_into()?);
        let Some(base) = at.get(&(index as usize)) else { continue };
        let value = u64::from_le_bytes(data[entry + 8..entry + 16].try_into()?);
        data[entry + 4] &= 0xf0; // no type: a section's symbol cannot be absolute
        data[entry + 6..entry + 8].copy_from_slice(&0xfff1u16.to_le_bytes());
        data[entry + 8..entry + 16].copy_from_slice(&(base + value).to_le_bytes());
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn compares_lambda_names_without_their_numbers() {
        assert_eq!(unnumbered("_ZZ7CountervENK3$_0clEv"), unnumbered("_ZZ7CountervENK3$_12clEv"));
        assert_eq!(unnumbered("_ZZ7CountervENKUlvE_clEv"), unnumbered("_ZZ7CountervENKUlvE3_clEv"));
        assert_ne!(unnumbered("_ZZ7CountervENKUlvE_clEv"), unnumbered("_ZZ5OthervENKUlvE_clEv"));
        assert_eq!(unnumbered("_Z7Counterv"), "_Z7Counterv");
    }

    #[test]
    fn reads_names() {
        assert_eq!(readable("_ZL6g_text"), "g_text");
        assert_eq!(readable("_ZN3app6g_textE"), "g_text");
        assert_eq!(readable("_ZZ7CountervE4runs"), "runs");
        assert_eq!(readable("counter"), "counter");
    }

    #[test]
    fn knows_lambdas_that_last() {
        assert!(lasting_lambda("_ZZ9kiln_mainENK3$_0clEv"));
        assert!(lasting_lambda("_ZNK3$_1clEv"));
        assert!(!lasting_lambda("_ZZ7CountervENK3$_0clEv"));
        assert!(!lasting_lambda("_Z7Counterv"));
    }
}
