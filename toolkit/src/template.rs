//! {{name}} placeholders in the files under templates/.
pub const QUERIES: &str = include_str!("../templates/queries.xml");
pub const COMPONENTS: &str = include_str!("../templates/components.xml");

/// Fills the placeholders in, once: a value may contain anything.
pub fn fill(text: &str, values: &[(&str, &str)]) -> String {
    let mut out = String::with_capacity(text.len());
    let mut rest = text;
    while let Some(at) = rest.find("{{") {
        let Some(end) = rest[at..].find("}}") else { break };
        out.push_str(&rest[..at]);
        let key = &rest[at + 2..at + end];
        match values.iter().find(|(k, _)| *k == key) {
            Some((_, v)) => out.push_str(v),
            None => panic!("no value for {{{{{key}}}}}"),
        }
        rest = &rest[at + end + 2..];
    }
    out.push_str(rest);
    out
}

pub fn xml(text: &str) -> String {
    text.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;").replace('"', "&quot;")
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn values_are_not_filled_again() {
        assert_eq!(fill("a {{x}} {{y}}", &[("x", "{{y}}"), ("y", "2")]), "a {{y}} 2");
        assert_eq!(xml("Q&A <\"x\">"), "Q&amp;A &lt;&quot;x&quot;&gt;");
    }
}
