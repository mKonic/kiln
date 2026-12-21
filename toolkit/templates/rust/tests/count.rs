#[test]
fn counts_by_ten() {
    assert_eq!({{crate}}::next(3, false), 4);
    assert_eq!({{crate}}::next(3, true), 13);
}
