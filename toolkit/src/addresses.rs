//! Which source line an address in a running app belongs to, for the app's own files.
use std::borrow::Cow;
use std::collections::{BTreeMap, HashMap, HashSet};
use std::path::{Path, PathBuf};

use anyhow::{Context, Result};
use object::{Object, ObjectSection, ObjectSymbol};

type Reader<'a> = gimli::EndianSlice<'a, gimli::LittleEndian>;

#[derive(Clone, Copy)]
pub struct Line {
    file: usize,
    pub line: u32,
    pub column: u32,
}

pub struct Addresses {
    app: PathBuf,
    /// Where the app's program and hot reload's patches are.
    dir: PathBuf,
    read: HashSet<PathBuf>,
    files: Vec<PathBuf>,
    ids: HashMap<PathBuf, usize>,
    /// From each address up to the next. None: no line of the app's.
    lines: BTreeMap<u64, Option<Line>>,
}

impl Addresses {
    /// main is where the running app has kiln_main.
    pub fn read(app: &Path, program: &Path, main: u64) -> Result<Addresses> {
        let mut out = Addresses { app: app.canonicalize()?, dir: program.parent().context("no folder")?.into(), read: HashSet::new(), files: Vec::new(), ids: HashMap::new(), lines: BTreeMap::new() };
        out.add(program, Some(main))?;
        out.patches()?;
        Ok(out)
    }

    /// Reads what hot reload has put in the app since.
    pub fn patches(&mut self) -> Result<()> {
        for path in crate::cache::files(&self.dir.join("hot")) {
            if path.extension().is_some_and(|e| e == "elf") && !self.read.contains(&path) {
                self.add(&path, None)?;
                self.read.insert(path);
            }
        }
        Ok(())
    }

    fn add(&mut self, path: &Path, main: Option<u64>) -> Result<()> {
        let bytes = std::fs::read(path)?;
        let file = object::File::parse(&*bytes)?;
        let bias = match main {
            Some(at) => at.wrapping_sub(file.symbols().find(|s| s.name() == Ok("kiln_main")).context("the app has no kiln_main")?.address()),
            None => 0,
        };
        let load = |id: gimli::SectionId| -> Result<Cow<[u8]>> {
            Ok(match file.section_by_name(id.name()) {
                Some(s) => s.uncompressed_data()?,
                None => Cow::Borrowed(&[][..]),
            })
        };
        let sections = gimli::DwarfSections::load(load)?;
        let dwarf = sections.borrow(|s| Reader::new(s, gimli::LittleEndian));
        let mut units = dwarf.units();
        while let Some(header) = units.next()? {
            let unit = dwarf.unit(header)?;
            let text = |s: Option<Reader>| PathBuf::from(s.map(|s| s.to_string_lossy().into_owned()).unwrap_or_default());
            let dir = text(unit.comp_dir);
            if !dir.join(text(unit.name)).starts_with(&self.app) {
                continue;
            }
            let Some(program) = unit.line_program.clone() else { continue };
            let mut names: HashMap<u64, usize> = HashMap::new();
            let mut rows = program.rows();
            while let Some((header, row)) = rows.next_row()? {
                let at = row.address().wrapping_add(bias);
                if row.end_sequence() {
                    self.lines.entry(at).or_insert(None);
                    continue;
                }
                let index = row.file_index();
                let id = match names.get(&index) {
                    Some(id) => *id,
                    None => {
                        let mut path = dir.clone();
                        if let Some(entry) = header.file(index) {
                            if let Some(folder) = entry.directory(header) {
                                path.push(text(Some(dwarf.attr_string(&unit, folder)?)));
                            }
                            path.push(text(Some(dwarf.attr_string(&unit, entry.path_name())?)));
                        }
                        let id = *self.ids.entry(path.clone()).or_insert(self.files.len());
                        if id == self.files.len() {
                            self.files.push(path);
                        }
                        names.insert(index, id);
                        id
                    }
                };
                // Line 0: code the compiler added, part of what is around it.
                let Some(line) = row.line() else { continue };
                let column = match row.column() {
                    gimli::ColumnType::Column(c) => c.get() as u32,
                    gimli::ColumnType::LeftEdge => 0,
                };
                self.lines.insert(at, Some(Line { file: id, line: line.get() as u32, column }));
            }
        }
        Ok(())
    }

    /// The first of these return addresses that is in the app's own source.
    pub fn own(&self, calls: impl Iterator<Item = u64>) -> Option<(&Path, Line)> {
        calls.filter_map(|at| *self.lines.range(..at).next_back()?.1).map(|l| (&*self.files[l.file], l)).find(|(p, _)| p.starts_with(&self.app))
    }
}
