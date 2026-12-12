//! Every package of the tree's Cargo.locks is crates.io's, with a checksum, or a path in the tree: a git source is
//! refused, so no build needs git (a crate not published is copied into third_party/, docs/dev/standards.md).
use repo_checks::{Failures, read, tracked};

const CRATES_IO: &str = "registry+https://github.com/rust-lang/crates.io-index";

/// (name, source) of each package of a Cargo.lock's text that is neither crates.io's with a checksum nor a path.
fn refused(text: &str) -> Vec<(String, String)> {
    let mut out = Vec::new();
    for block in text.split("[[package]]").skip(1) {
        let field = |key: &str| {
            block.lines().find_map(|l| l.strip_prefix(key)?.strip_prefix(" = \"")?.strip_suffix('"').map(str::to_owned))
        };
        let Some(source) = field("source") else { continue };
        let checksum = field("checksum").unwrap_or_default();
        let hex64 = checksum.len() == 64 && checksum.bytes().all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b));
        if !(source == CRATES_IO && hex64) {
            out.push((field("name").unwrap_or_default(), source));
        }
    }
    out
}

#[test]
fn every_crate_is_crates_io_s_or_a_path() {
    let locks: Vec<String> =
        tracked().into_iter().filter(|f| f == "Cargo.lock" || f.ends_with("/Cargo.lock")).collect();
    assert!(locks.iter().any(|f| f == "Cargo.lock"), "the root Cargo.lock is not found");
    let mut f = Failures::default();
    for lock in &locks {
        for (name, source) in refused(&read(lock)) {
            f.add(format!("{lock}: {name} from {source}"));
        }
    }
    f.assert_none("use a crates.io release, or copy the crate into third_party/ with its PROVENANCE.md");
}

#[test]
fn what_is_refused() {
    let package = |source: &str, checksum: Option<&str>| {
        let mut s = "[[package]]\nname = \"a\"\nversion = \"1.0.0\"\n".to_owned();
        if !source.is_empty() {
            s += &format!("source = \"{source}\"\n");
        }
        if let Some(c) = checksum {
            s += &format!("checksum = \"{c}\"\n");
        }
        s
    };
    let commit = "f799f174b5db10f1fa9e136594e53de82d4f4f83";
    let ones = "1".repeat(64);
    for ok in [package(CRATES_IO, Some(&ones)), package("", None)] {
        assert_eq!(refused(&ok), vec![], "{ok}");
    }
    let rev = format!("git+https://github.com/x/y?rev={commit}#{commit}");
    let tag = format!("git+https://github.com/x/y?tag=v1#{commit}");
    for (source, checksum) in [
        (CRATES_IO, None),
        (CRATES_IO, Some("1".repeat(63))),
        ("registry+https://example.invalid/index", Some(ones.clone())),
        (rev.as_str(), None),
        (tag.as_str(), None),
    ] {
        assert_eq!(
            refused(&package(source, checksum.as_deref())),
            vec![("a".to_owned(), source.to_owned())],
            "{source}"
        );
    }
}
