#[test]
fn counts_by_ten() {
    assert_eq!({{crate}}::next(3, false), 4);
    assert_eq!({{crate}}::next(3, true), 13);
}

// A test shows a screen, finds what is on it and acts on it.
#[test]
fn counts_presses() {
    kiln::test::run(|t| {
        t.show({{crate}}::counter);
        t.text("Pressed 0 times").assert_exists();
        t.text("Add").click();
        t.text("Pressed 1 times").assert_exists();
    });
}
