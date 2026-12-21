//! The constants of [`kiln::icons`], from include/kiln/kiln_icons.h.
use std::fmt::Write;

fn main() {
    let header = concat!(env!("CARGO_MANIFEST_DIR"), "/../../../include/kiln/kiln_icons.h");
    println!("cargo:rerun-if-changed={header}");
    let mut out = String::new();
    for line in std::fs::read_to_string(header).expect(header).lines() {
        let Some((name, value)) = line.strip_prefix("#define KILN_ICON_").and_then(|l| l.split_once(' ')) else { continue };
        let ident = |n: &str| if n.starts_with(|c: char| c.is_ascii_digit()) { format!("_{n}") } else { n.to_owned() };
        match value.strip_prefix("KILN_ICON_") {
            Some(same) => writeln!(out, "pub const {}: Icon = {};", ident(name), ident(same)),
            None => writeln!(out, "pub const {}: Icon = Icon::new(concat!({value}, \"\\0\"));", ident(name)),
        }.unwrap();
    }
    std::fs::write(std::path::Path::new(&std::env::var("OUT_DIR").unwrap()).join("icons.rs"), out).unwrap();
}
