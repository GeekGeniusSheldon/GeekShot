//! Helpers for the repo-wide rules in `tests/` (tests/README.md): the checkout's root and its tracked files.
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::LazyLock;

/// Resolve the checkout once per test process. File lists and contents can still change.
pub fn root() -> &'static Path {
    static ROOT: LazyLock<PathBuf> = LazyLock::new(resolve_root);
    &ROOT
}

fn resolve_root() -> PathBuf {
    let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..").canonicalize().expect("the checkout");
    // (Windows' canonical form is a verbatim path, `\\?\C:\...`, which a compiler's -I does not read: the drive's path)
    match root.to_str().and_then(|s| s.strip_prefix(r"\\?\")) {
        Some(drive) if drive.as_bytes().get(1) == Some(&b':') => PathBuf::from(drive),
        _ => root,
    }
}

/// Every file git tracks (and new files not ignored), as paths from the root with `/`.
pub fn tracked() -> Vec<String> {
    let out = Command::new("git")
        .args(["ls-files", "-z", "--cached", "--others", "--exclude-standard"])
        .current_dir(root())
        .output()
        .expect("git ls-files");
    assert!(out.status.success(), "git ls-files failed ({}): {}", out.status, String::from_utf8_lossy(&out.stderr));
    let mut files: Vec<String> = String::from_utf8_lossy(&out.stdout)
        .split('\0')
        .filter(|f| !f.is_empty() && root().join(f).is_file())
        .map(str::to_owned)
        .collect();
    files.sort();
    files.dedup();
    assert!(!files.is_empty(), "git ls-files listed no file: every rule would pass on nothing");
    files
}

/// A file of the checkout as text (panics naming it when it can't be read).
pub fn read(rel: &str) -> String {
    std::fs::read_to_string(root().join(rel)).unwrap_or_else(|e| panic!("{rel}: {e}"))
}

/// Failures collected over a whole rule, reported together.
#[derive(Default)]
pub struct Failures(Vec<String>);

impl Failures {
    pub fn add(&mut self, s: impl Into<String>) {
        self.0.push(s.into());
    }
    pub fn check(&mut self, ok: bool, s: impl FnOnce() -> String) {
        if !ok {
            self.0.push(s());
        }
    }
    pub fn assert_none(self, what: &str) {
        assert!(self.0.is_empty(), "{what}:\n  {}", self.0.join("\n  "));
    }
}

/// The files under `top` (a folder from the root, or one file) whose name ends with one of `exts`, as paths from the
/// root with `/`, sorted; folders named in `skip` (and hidden ones) are not entered. Walks the disk, not git's list.
pub fn walk(top: &str, exts: &[&str], skip: &[&str]) -> Vec<String> {
    let mut out = Vec::new();
    let start = root().join(top);
    if start.is_file() {
        return vec![top.to_owned()];
    }
    let mut todo = vec![start];
    while let Some(dir) = todo.pop() {
        let Ok(entries) = std::fs::read_dir(&dir) else { continue };
        for e in entries.flatten() {
            let name = e.file_name().to_string_lossy().into_owned();
            let path = e.path();
            if path.is_dir() {
                if !skip.contains(&name.as_str()) && !name.starts_with('.') {
                    todo.push(path);
                }
            } else if exts.is_empty() || exts.iter().any(|x| name.ends_with(x)) {
                out.push(rel(&path));
            }
        }
    }
    out.sort();
    out
}

/// A path under the root as a path from the root with `/`.
pub fn rel(path: &Path) -> String {
    path.strip_prefix(root()).unwrap_or(path).to_string_lossy().replace('\\', "/")
}

/// A file of the checkout as text, bad UTF-8 replaced (for sources read whole).
pub fn read_lossy(rel: &str) -> String {
    String::from_utf8_lossy(&std::fs::read(root().join(rel)).unwrap_or_else(|e| panic!("{rel}: {e}"))).into_owned()
}

/// The 1-based line of byte offset `at` in `text`.
pub fn line_of(text: &str, at: usize) -> usize {
    text[..at].matches('\n').count() + 1
}
