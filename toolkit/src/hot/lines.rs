//! Where each line of a source file went in an edit. A composable's identity is its call site
//! (file, line, column), so what the app remembers follows its call to the call's new place.

/// A line of the old file. Columns count bytes from 1.
#[derive(Debug, Clone, PartialEq)]
pub struct Moved {
    pub old: u32,
    /// 0: the line is gone.
    pub new: u32,
    /// Columns up to here stay.
    pub same: u32,
    /// Columns from here on move by delta; those between are gone.
    pub rest: u32,
    pub delta: i32,
}

impl Moved {
    #[cfg(test)]
    fn column(&self, c: u32) -> Option<u32> {
        if c <= self.same { Some(c) } else if c >= self.rest { Some((c as i32 + self.delta) as u32) } else { None }
    }
}

/// Pairs of equal items (longest common subsequence).
fn common<T: PartialEq>(a: &[T], b: &[T]) -> Vec<(usize, usize)> {
    let head = a.iter().zip(b).take_while(|(x, y)| x == y).count();
    let tail = a[head..].iter().rev().zip(b[head..].iter().rev()).take_while(|(x, y)| x == y).count();
    let mut pairs: Vec<_> = (0..head).map(|i| (i, i)).collect();
    let (ma, mb) = (&a[head..a.len() - tail], &b[head..b.len() - tail]);
    // A rewrite this large has no useful correspondence, and the table would be huge.
    if !ma.is_empty() && !mb.is_empty() && ma.len() * mb.len() <= 25_000_000 {
        let w = mb.len() + 1;
        let mut table = vec![0u32; (ma.len() + 1) * w];
        for i in (0..ma.len()).rev() {
            for j in (0..mb.len()).rev() {
                table[i * w + j] = if ma[i] == mb[j] { table[(i + 1) * w + j + 1] + 1 } else { table[(i + 1) * w + j].max(table[i * w + j + 1]) };
            }
        }
        let (mut i, mut j) = (0, 0);
        while i < ma.len() && j < mb.len() {
            if ma[i] == mb[j] {
                pairs.push((head + i, head + j));
                (i, j) = (i + 1, j + 1);
            } else if table[(i + 1) * w + j] >= table[i * w + j + 1] {
                i += 1;
            } else {
                j += 1;
            }
        }
    }
    pairs.extend((0..tail).map(|i| (a.len() - tail + i, b.len() - tail + i)));
    pairs
}

/// The stretches between pairs, on both sides.
fn gaps(pairs: &[(usize, usize)], a: usize, b: usize) -> Vec<(std::ops::Range<usize>, std::ops::Range<usize>)> {
    let mut from = (0, 0);
    let mut out = Vec::new();
    for &(i, j) in pairs.iter().chain([&(a, b)]) {
        if i > from.0 || j > from.1 {
            out.push((from.0..i, from.1..j));
        }
        from = (i + 1, j + 1);
    }
    out
}

/// The old lines that moved, changed or went; the rest are where they were.
pub fn moved(old: &str, new: &str) -> Vec<Moved> {
    let (a, b): (Vec<&str>, Vec<&str>) = (old.lines().collect(), new.lines().collect());
    let mut to: Vec<Option<usize>> = vec![None; a.len()];
    let pairs = common(&a, &b);
    for (ra, rb) in gaps(&pairs, a.len(), b.len()) {
        // Lines that only changed their indentation, then the ones edited in place.
        let trim = |lines: &[&str]| lines.iter().map(|l| l.trim().to_string()).collect::<Vec<_>>();
        let inner: Vec<_> = common(&trim(&a[ra.clone()]), &trim(&b[rb.clone()])).into_iter().filter(|(i, _)| !a[ra.start + i].trim().is_empty()).collect();
        for &(i, j) in &inner {
            to[ra.start + i] = Some(rb.start + j);
        }
        for (ga, gb) in gaps(&inner, ra.len(), rb.len()) {
            if ga.len() == gb.len() {
                for (i, j) in ga.zip(gb) {
                    to[ra.start + i] = Some(rb.start + j);
                }
            }
        }
    }
    for (i, j) in pairs {
        to[i] = Some(j);
    }
    to.into_iter().enumerate().filter_map(|(i, j)| {
        let old = i as u32 + 1;
        let Some(j) = j else { return Some(Moved { old, new: 0, same: 0, rest: 0, delta: 0 }) };
        let (x, y) = (a[i].as_bytes(), b[j].as_bytes());
        if x == y {
            return (i != j).then_some(Moved { old, new: j as u32 + 1, same: u32::MAX, rest: u32::MAX, delta: 0 });
        }
        let same = x.iter().zip(y).take_while(|(p, q)| p == q).count();
        let tail = x[same..].iter().rev().zip(y[same..].iter().rev()).take_while(|(p, q)| p == q).count();
        Some(Moved { old, new: j as u32 + 1, same: same as u32, rest: (x.len() - tail) as u32 + 1, delta: y.len() as i32 - x.len() as i32 })
    }).collect()
}

/// Where a line of the old file is in the new one.
pub fn line(moved: &[Moved], old: u32) -> Option<u32> {
    match moved.binary_search_by_key(&old, |m| m.old) {
        Ok(i) => (moved[i].new != 0).then_some(moved[i].new),
        Err(_) => Some(old),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn follows_inserted_and_removed_lines() {
        let m = moved("a\nb\nc\nd\n", "a\nx\nb\nd\n");
        assert_eq!(line(&m, 1), Some(1));
        assert_eq!(line(&m, 2), Some(3));
        assert_eq!(line(&m, 3), None);
        assert_eq!(line(&m, 4), Some(4));
    }

    #[test]
    fn follows_calls_wrapped_in_another() {
        let m = moved("f {\n  Text(1);\n  Text(2);\n}\n", "f {\n  Column({}, [] {\n    Text(1);\n    Text(2);\n  });\n}\n");
        assert_eq!((line(&m, 2), line(&m, 3), line(&m, 4)), (Some(3), Some(4), Some(6)));
        assert_eq!(m.iter().find(|x| x.old == 2).unwrap().column(3), Some(5));
    }

    #[test]
    fn follows_columns_past_an_edit() {
        let m = moved("Text(\"one\"); Button(b);\n", "Text(\"three\"); Button(b);\n");
        assert_eq!(m[0].column(1), Some(1));
        assert_eq!(m[0].column(14), Some(16));
        assert!(moved("same\n", "same\n").is_empty());
    }
}
