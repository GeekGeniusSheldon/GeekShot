//! LONGSHOT_TRACY on Windows: every library the Tracy client's `#pragma comment(lib, ...)` asks for is on the
//! executable's link (build-compile's WINDOWS_HOST_LIBS, which windows_exe_link takes, or the Tracy build's own):
//! llvm-mingw's clang reads no such pragma, and a library left out is an undefined symbol at the link (GetUserNameExA
//! without secur32).
use repo_checks::{read, tracked};
use std::collections::BTreeSet;

#[test]
fn the_libraries_tracy_asks_for_are_linked() {
    let pragma = regex::Regex::new(r#"(?i)#\s*pragma\s+comment\s*\(\s*lib\s*,\s*"([\w.]+?)(?:\.lib)?"\s*\)"#).unwrap();
    let mut asked = BTreeSet::new();
    for f in tracked().iter().filter(|f| f.starts_with("third_party/tracy/public/")) {
        if [".c", ".cpp", ".h", ".hpp"].iter().any(|e| f.ends_with(e)) {
            let text = String::from_utf8_lossy(&std::fs::read(repo_checks::root().join(f)).unwrap()).into_owned();
            asked.extend(pragma.captures_iter(&text).map(|c| c[1].to_lowercase()));
        }
    }
    assert!(!asked.is_empty(), "no #pragma comment(lib, ...) in third_party/tracy/public: moved?");
    let src = read("builder/crates/build-compile/src/lib.rs");
    let start = src.find("const WINDOWS_HOST_LIBS: [&str; ").expect("the Windows host's libraries (WINDOWS_HOST_LIBS)");
    let windows = &src[start..start + src[start..].find("];").unwrap()];
    // (and the Windows link takes them: windows_exe_link, which the game's link and the preparation's driver's run)
    let link = &src[src.find("fn windows_exe_link(").expect("the Windows executable's link")..];
    assert!(
        link[..link.find("\n}\n").unwrap()].contains("WINDOWS_HOST_LIBS"),
        "the Windows link without its libraries"
    );
    let implib = src.find("\"/implib:").expect("the Tracy part of the link (its import library)");
    let tracy = &src[src[..implib].rfind("if s.tracy {").unwrap()..implib];
    let lib = regex::Regex::new(r#""-l([\w.]+)""#).unwrap();
    let linked: BTreeSet<String> =
        lib.captures_iter(windows).chain(lib.captures_iter(tracy)).map(|c| c[1].to_lowercase()).collect();
    let missing: Vec<&String> = asked.iter().filter(|l| !linked.contains(*l)).collect();
    assert!(missing.is_empty(), "not on the Windows link of the executable: {missing:?}");
}
