//! The Windows builder's version resource: what Windows shows in the file's properties. A release's build names itself
//! with `LONGSHOT_VERSION`; without it the resource has the product and the publisher, no version.

use build_core::res;

fn main() {
    println!("cargo:rerun-if-changed=build.rs");
    println!("cargo:rerun-if-env-changed=LONGSHOT_VERSION");
    let var = |name: &str| std::env::var(name).unwrap_or_default();
    // (a `.res` is what lld and link.exe take; GNU ld takes none, so a developer's GNU link gets no resource)
    let links_res = var("CARGO_CFG_TARGET_ABI") == "llvm" || var("CARGO_CFG_TARGET_ENV") == "msvc";
    if var("CARGO_CFG_TARGET_OS") != "windows" || !links_res {
        return;
    }
    let release = var("LONGSHOT_VERSION");
    let release = release.trim();
    let mut strings = vec![
        ("CompanyName", "MagicBean"),
        ("FileDescription", "Longshot Builder"),
        ("InternalName", "longshot-builder"),
        ("LegalCopyright", "Free software under GPL-3.0-or-later"),
        ("OriginalFilename", "longshot-builder.exe"),
        ("ProductName", "Longshot"),
    ];
    if !release.is_empty() {
        strings.extend([("FileVersion", release), ("ProductVersion", release)]);
    }
    let out = std::path::PathBuf::from(var("OUT_DIR")).join("longshot_builder.res");
    std::fs::write(&out, [res::start(0), res::version_entry(&strings)].concat()).expect("write the version resource");
    println!("cargo:rustc-link-arg-bins={}", out.display());
}
